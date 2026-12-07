#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "seamless_host.h"

static struct {
	bool enabled;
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

static NSWindow *sdl_window(void)
{
	if (!NSApp)
		return nil;
	for (NSWindow *w in NSApp.windows)
		if ([NSStringFromClass([w class]) hasPrefix:@"SDL"])
			return w;
	for (NSWindow *w in NSApp.windows)
		if (w.contentView && ![w isKindOfClass:[NSPanel class]])
			return w;
	return nil;
}

static void set_view_transparent(NSView *view, BOOL transparent)
{
	if (!view)
		return;
	if (view.layer) {
		view.layer.opaque = !transparent;
		if (transparent)
			view.layer.backgroundColor = CGColorGetConstantColor(kCGColorClear);
	}
	for (NSView *sub in view.subviews)
		set_view_transparent(sub, transparent);
}

static void configure_window(NSWindow *w, BOOL transparent)
{
	if (!w)
		return;
	w.opaque = !transparent;
	w.backgroundColor = transparent ? [NSColor clearColor] : [NSColor blackColor];
	w.hasShadow = !transparent;
	set_view_transparent(w.contentView, transparent);
	if (w.contentView.superview)
		set_view_transparent(w.contentView.superview, transparent);
	if (!transparent)
		w.ignoresMouseEvents = NO;
	else
		[w invalidateShadow];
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
	NSWindow *w = sdl_window();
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
	(void)sdl_lib;
	(void)sdl_window;
	return [NSThread isMainThread] && NSApp != nil;
}

bool seamless_host_is_wayland(void *sdl_lib, void *sdl_window)
{
	(void)sdl_lib;
	(void)sdl_window;
	return false;
}

bool seamless_host_enable(void *sdl_lib, void *sdl_win, bool on, void (*wake_fn)(void *), void *wake_arg)
{
	(void)sdl_lib;
	(void)sdl_win;
	if (![NSThread isMainThread] || !NSApp)
		return false;
	NSWindow *w = sdl_window();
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
		mac.pointer_inside = true;
		mac.dragging_inside = mac.dragging_outside = false;
		configure_window(w, NO);
		return true;
	}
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
		configure_window(sdl_window(), YES);
		update_mouse();
	}
}

void seamless_host_refresh(void *sdl_lib, void *sdl_win)
{
	(void)sdl_lib;
	(void)sdl_win;
	if ([NSThread isMainThread] && mac.enabled) {
		configure_window(sdl_window(), YES);
		update_mouse();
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
