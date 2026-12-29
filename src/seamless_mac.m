#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>
#import <objc/runtime.h>
#include <dlfcn.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "seamless_host.h"

static struct {
	__weak NSWindow *window;        /* SDL owns the guest's window */
	bool enabled;
	bool above;
	bool accept_all;
	bool pointer_inside;
	bool dragging_inside, dragging_outside;
	struct seamless_rect *rects;
	unsigned nrects, cap;
	int vx, vy, vw, vh;
	unsigned sw, sh;
	double density;
	bool has_ui;
	struct ui_rect ui;
	id local_monitor, global_monitor;
	void (*wake_fn)(void *);
	void *wake_arg;
} mac;

static Class swizzled_view_cls = Nil;
static void (*orig_update_layer)(id, SEL) = NULL;
static void (*orig_draw_rect)(id, SEL, NSRect) = NULL;

/*
 * The closed launcher can still be first in NSApp.windows. Ask SDL which
 * window owns the renderer, so the transparent layers and mouse monitors
 * follow the same window even after a restart. SDL_SysWMinfo's Cocoa ABI
 * is shared by SDL2 and sdl2-compat (as on Linux, loaded at run time).
 */
static NSWindow *cocoa_window(void *lib, void *window)
{
	if (!lib || !window)
		return nil;
	enum { SDL_SYSWM_COCOA = 4 };
	struct wm_info {
		uint8_t version[3];
		int subsystem;
		union { void *window; uint8_t pad[64]; } info;
	} wm = { 0 };
	void (*get_version)(void *) = dlsym(lib, "SDL_GetVersion");
	int (*get_info)(void *, struct wm_info *) = dlsym(lib, "SDL_GetWindowWMInfo");
	if (!get_version || !get_info)
		return nil;
	get_version(wm.version);
	if (!get_info(window, &wm) || wm.subsystem != SDL_SYSWM_COCOA)
		return nil;
	return (__bridge NSWindow *)wm.info.window;
}

/*
 * SDL3's SDL3View (and SDL2's SDLView) paints an opaque black background in
 * updateLayer / drawRect: whenever AppKit redraws the view (focus change, move,
 * resize, activation), hiding transparent pixels in the Metal layer above it.
 * Intercept those methods on the SDL content view class while seamless is on.
 */
static void seamless_update_layer(id self, SEL cmd)
{
	NSView *v = (NSView *)self;
	if (mac.enabled && v.window && v.window == mac.window) {
		if (v.layer) {
			v.layer.opaque = NO;
			v.layer.backgroundColor = CGColorGetConstantColor(kCGColorClear);
		}
		return;
	}
	if (orig_update_layer)
		orig_update_layer(self, cmd);
}

static void seamless_draw_rect(id self, SEL cmd, NSRect dirty)
{
	NSView *v = (NSView *)self;
	if (mac.enabled && v.window && v.window == mac.window) {
		[[NSColor clearColor] setFill];
		NSRectFill(dirty);
		return;
	}
	if (orig_draw_rect)
		orig_draw_rect(self, cmd, dirty);
}

static void hook_content_view(NSView *v)
{
	if (!v)
		return;
	Class cls = [v class];
	if (cls == swizzled_view_cls)
		return;
	Class sup = class_getSuperclass(cls);
	Method m_upd = class_getInstanceMethod(cls, @selector(updateLayer));
	if (m_upd && m_upd != class_getInstanceMethod(sup, @selector(updateLayer))) {
		orig_update_layer = (void (*)(id, SEL))method_getImplementation(m_upd);
		method_setImplementation(m_upd, (IMP)seamless_update_layer);
	}
	Method m_draw = class_getInstanceMethod(cls, @selector(drawRect:));
	if (m_draw && m_draw != class_getInstanceMethod(sup, @selector(drawRect:))) {
		orig_draw_rect = (void (*)(id, SEL, NSRect))method_getImplementation(m_draw);
		method_setImplementation(m_draw, (IMP)seamless_draw_rect);
	}
	swizzled_view_cls = cls;
}

static void set_layer_transparent(CALayer *layer, BOOL transparent)
{
	if (!layer)
		return;
	layer.opaque = !transparent;
	if (transparent)
		layer.backgroundColor = CGColorGetConstantColor(kCGColorClear);
	for (CALayer *sub in layer.sublayers)
		set_layer_transparent(sub, transparent);
}

static void set_view_transparent(NSView *view, BOOL transparent)
{
	if (!view)
		return;
	set_layer_transparent(view.layer, transparent);
	for (NSView *sub in view.subviews)
		set_view_transparent(sub, transparent);
}

/*
 * SDL's OpenGL renderer (what it may pick on Intel Macs) draws into an
 * NSOpenGLContext, whose surface is opaque, black where the frame is clear,
 * unless its surface opacity says otherwise.
 */
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
static void set_gl_transparent(NSWindow *w, BOOL transparent)
{
	NSOpenGLContext *ctx = [NSOpenGLContext currentContext];
	if (!ctx || !ctx.view || ctx.view.window != w)
		return;
	GLint opaque = transparent ? 0 : 1, now = -1;
	[ctx getValues:&now forParameter:NSOpenGLContextParameterSurfaceOpacity];
	if (now != opaque)
		[ctx setValues:&opaque forParameter:NSOpenGLContextParameterSurfaceOpacity];
}
#pragma clang diagnostic pop

static void configure_window(NSWindow *w, BOOL transparent)
{
	if (!w)
		return;
	if (transparent)
		hook_content_view(w.contentView);
	w.opaque = !transparent;
	w.backgroundColor = transparent ? [NSColor clearColor] : [NSColor blackColor];
	w.hasShadow = !transparent;
	w.level = (transparent && mac.above) ? NSFloatingWindowLevel : NSNormalWindowLevel;
	if (transparent && mac.above)
		w.hidesOnDeactivate = NO;
	[CATransaction begin];
	[CATransaction setDisableActions:YES];
	set_view_transparent(w.contentView, transparent);
	if (w.contentView.superview)
		set_view_transparent(w.contentView.superview, transparent);
	[CATransaction commit];
	set_gl_transparent(w, transparent);
	if (!transparent) {
		w.ignoresMouseEvents = NO;
		[w.contentView setNeedsDisplay:YES];
	} else {
		[w invalidateShadow];
	}
}

static bool hit_test(NSWindow *w)
{
	if (!w)
		return false;
	NSPoint mouse = [NSEvent mouseLocation];
	NSRect frame = w.frame;
	double ux = mouse.x - frame.origin.x;
	double uy = (frame.origin.y + frame.size.height) - mouse.y;
	if (ux < 0 || uy < 0 || ux >= frame.size.width || uy >= frame.size.height)
		return false;
	if (mac.accept_all)
		return true;
	if (mac.has_ui && ux >= mac.ui.x && ux < mac.ui.x + mac.ui.w && uy >= mac.ui.y && uy < mac.ui.y + mac.ui.h)
		return true;
	if (mac.vw <= 0 || mac.vh <= 0 || !mac.sw || !mac.sh)
		return false;
	double d = mac.density > 0 ? mac.density : 1.0;
	double px = ux * d, py = uy * d;
	int sx = (int)floor((px - mac.vx) * mac.sw / mac.vw);
	int sy = (int)floor((py - mac.vy) * mac.sh / mac.vh);
	if (sx < 0 || sy < 0 || (unsigned)sx >= mac.sw || (unsigned)sy >= mac.sh)
		return false;
	for (unsigned k = 0; k < mac.nrects; k++) {
		const struct seamless_rect *r = &mac.rects[k];
		if (r->y > sy)
			break;
		if (sy < r->y + r->h && sx >= r->x && sx < r->x + r->w)
			return true;
	}
	return false;
}

static void update_mouse(void)
{
	if (!mac.enabled)
		return;
	NSWindow *w = mac.window;
	if (!w)
		return;
	NSUInteger buttons = [NSEvent pressedMouseButtons];
	bool raw_hit = hit_test(w);
	if (buttons == 0) {
		mac.dragging_inside = false;
		mac.dragging_outside = false;
	} else if (!mac.dragging_inside && !mac.dragging_outside) {
		if (!w.ignoresMouseEvents && raw_hit)
			mac.dragging_inside = true;
		else
			mac.dragging_outside = true;
	}
	bool accept = mac.dragging_inside ? true : mac.dragging_outside ? false : raw_hit;
	BOOL ignore = !accept;
	if (w.ignoresMouseEvents != ignore)
		w.ignoresMouseEvents = ignore;
	if (accept != mac.pointer_inside) {
		mac.pointer_inside = accept;
		if (!accept)
			[[NSCursor arrowCursor] set];
		if (mac.wake_fn)
			mac.wake_fn(mac.wake_arg);
	}
}

bool seamless_host_available(void *sdl_lib, void *sdl_window)
{
	return [NSThread isMainThread] && cocoa_window(sdl_lib, sdl_window) != nil;
}

bool seamless_host_is_wayland(void *sdl_lib, void *sdl_window)
{
	(void)sdl_lib;
	(void)sdl_window;
	return false;
}

bool seamless_host_enable(void *sdl_lib, void *sdl_win, bool on, void (*wake_fn)(void *), void *wake_arg)
{
	if (![NSThread isMainThread] || !NSApp)
		return false;
	NSWindow *w = on ? cocoa_window(sdl_lib, sdl_win) : mac.window;
	if (on && !w)
		return false;
	mac.wake_fn = wake_fn;
	mac.wake_arg = wake_arg;
	if (!on) {
		if (mac.local_monitor) {
			[NSEvent removeMonitor:mac.local_monitor];
			mac.local_monitor = nil;
		}
		if (mac.global_monitor) {
			[NSEvent removeMonitor:mac.global_monitor];
			mac.global_monitor = nil;
		}
		mac.enabled = false;
		mac.above = false;
		mac.pointer_inside = true;
		mac.dragging_inside = mac.dragging_outside = false;
		configure_window(w, NO);
		mac.window = nil;
		return true;
	}
	mac.window = w;
	mac.enabled = true;
	mac.dragging_inside = mac.dragging_outside = false;
	configure_window(w, YES);
	NSEventMask mask = NSEventMaskMouseMoved | NSEventMaskLeftMouseDown | NSEventMaskLeftMouseUp |
			   NSEventMaskLeftMouseDragged | NSEventMaskRightMouseDown | NSEventMaskRightMouseUp |
			   NSEventMaskRightMouseDragged | NSEventMaskOtherMouseDown | NSEventMaskOtherMouseUp |
			   NSEventMaskOtherMouseDragged;
	if (!mac.global_monitor) {
		mac.global_monitor = [NSEvent addGlobalMonitorForEventsMatchingMask:mask handler:^(NSEvent *ev) {
			(void)ev;
			update_mouse();
		}];
	}
	if (!mac.local_monitor) {
		mac.local_monitor = [NSEvent addLocalMonitorForEventsMatchingMask:mask handler:^NSEvent *(NSEvent *ev) {
			update_mouse();
			return ev;
		}];
	}
	update_mouse();
	return true;
}

void seamless_host_set_rects(void *sdl_lib, void *sdl_win, int ww, int wh,
			     const struct seamless_rect *rects, unsigned nrects, int vx, int vy, int vw, int vh,
			     unsigned sw, unsigned sh, double density, const struct ui_rect *ui_box,
			     const struct ui_rect *cursor_box, bool accept_all)
{
	(void)sdl_lib;
	(void)sdl_win;
	(void)ww;
	(void)wh;
	(void)cursor_box;
	if (![NSThread isMainThread])
		return;
	if (nrects > mac.cap) {
		unsigned cap = nrects < 64 ? 64 : nrects * 2;
		struct seamless_rect *p = realloc(mac.rects, cap * sizeof *p);
		if (!p)
			return;
		mac.rects = p;
		mac.cap = cap;
	}
	if (nrects)
		memcpy(mac.rects, rects, nrects * sizeof *rects);
	mac.nrects = nrects;
	mac.vx = vx;
	mac.vy = vy;
	mac.vw = vw;
	mac.vh = vh;
	mac.sw = sw;
	mac.sh = sh;
	mac.density = density;
	mac.has_ui = ui_box != NULL;
	if (ui_box)
		mac.ui = *ui_box;
	mac.accept_all = accept_all;
	if (mac.enabled) {
		configure_window(mac.window, YES);
		update_mouse();
	}
}

void seamless_host_refresh(void *sdl_lib, void *sdl_win)
{
	(void)sdl_lib;
	(void)sdl_win;
	if ([NSThread isMainThread] && mac.enabled) {
		configure_window(mac.window, YES);
		update_mouse();
	}
}

void seamless_host_set_above(void *sdl_lib, void *sdl_win, bool above)
{
	(void)sdl_lib;
	(void)sdl_win;
	if (![NSThread isMainThread])
		return;
	mac.above = above;
	NSWindow *w = mac.window;
	if (w) {
		w.level = (mac.enabled && mac.above) ? NSFloatingWindowLevel : NSNormalWindowLevel;
		if (mac.enabled && mac.above)
			w.hidesOnDeactivate = NO;
	}
}

bool seamless_host_pointer_inside(void)
{
	return !mac.enabled || mac.pointer_inside;
}

void seamless_host_shutdown(void)
{
	if ([NSThread isMainThread])
		seamless_host_enable(NULL, NULL, false, NULL, NULL);
	free(mac.rects);
	mac.rects = NULL;
	mac.cap = mac.nrects = 0;
}
