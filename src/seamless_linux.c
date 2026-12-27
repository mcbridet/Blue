#include "seamless_host.h"

#ifndef __APPLE__

#ifdef __linux__
#include <dlfcn.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* SDL_SysWMinfo ABI (SDL 2.0.0+ and sdl2-compat) */
enum { SDL_SYSWM_X11 = 2, SDL_SYSWM_WAYLAND = 6 };

struct sdl_wm_info {
	struct { uint8_t major, minor, patch; } version;
	int subsystem;
	union {
		struct {
			void *display;
			unsigned long window;
		} x11;
		struct {
			void *display;
			void *surface;
		} wl;
		uint8_t pad[128];
	} info;
};

/* X11 Nonrectangular Window Shape Extension (XShape 1.1+) */
typedef struct {
	short x, y;
	unsigned short width, height;
} x11_rect;

enum {
	X_SHAPE_SET = 0,
	X_SHAPE_BOUNDING = 0,
	X_SHAPE_INPUT = 2,
	X_UNSORTED = 0,
};

/* Wayland core protocol opcodes (wayland.xml v1) */
enum {
	WL_DISPLAY_GET_REGISTRY = 1,
	WL_REGISTRY_BIND = 0,
	WL_COMPOSITOR_CREATE_REGION = 1,
	WL_REGION_DESTROY = 0,
	WL_REGION_ADD = 1,
	WL_SURFACE_SET_OPAQUE_REGION = 4,
	WL_SURFACE_SET_INPUT_REGION = 5,
};

struct wl_registry_listener {
	void (*global)(void *data, void *registry, uint32_t name, const char *interface, uint32_t version);
	void (*global_remove)(void *data, void *registry, uint32_t name);
};

enum backend_kind { BACKEND_UNPROBED = 0, BACKEND_NONE, BACKEND_X11, BACKEND_WAYLAND };

#define MAX_HOST_RECTS (SEAMLESS_MAX_RECTS + 4)

static struct {
	enum backend_kind kind;
	bool enabled;
	void *sdl_window;

	/* X11 */
	void *lib_x11, *lib_xext;
	void *x_display;
	unsigned long x_window;
	int (*XShapeQueryExtension)(void *, int *, int *);
	int (*XShapeQueryVersion)(void *, int *, int *);
	void (*XShapeCombineRectangles)(void *, unsigned long, int, int, int, const x11_rect *, int, int, int);
	void (*XShapeCombineMask)(void *, unsigned long, int, int, int, unsigned long, int);
	int (*XFlush)(void *);
	unsigned long (*XDefaultRootWindow)(void *);
	unsigned long (*XInternAtom)(void *, const char *, int);
	int (*XSendEvent)(void *, unsigned long, int, long, void *);

	/* Wayland */
	void *lib_wl;
	void *wl_display, *wl_surface, *wl_compositor;
	void (*wl_proxy_marshal)(void *, uint32_t, ...);
	void *(*wl_proxy_marshal_constructor)(void *, uint32_t, const void *, ...);
	void *(*wl_proxy_marshal_constructor_versioned)(void *, uint32_t, const void *, uint32_t, ...);
	int (*wl_proxy_add_listener)(void *, void (**)(void), void *);
	void (*wl_proxy_destroy)(void *);
	int (*wl_display_roundtrip)(void *);
	const void *wl_registry_interface;
	const void *wl_compositor_interface;
	const void *wl_region_interface;

	/* Deduplication of last applied rectangles */
	bool have_input, have_bound;
	unsigned n_last_input, n_last_bound;
	x11_rect last_input[MAX_HOST_RECTS];
	x11_rect last_bound[MAX_HOST_RECTS];
} host;

static bool get_wm_info(void *sdl_lib, void *sdl_window, struct sdl_wm_info *wm)
{
	if (!sdl_lib || !sdl_window)
		return false;
	void (*GetVersion)(void *) = NULL;
	int (*GetWindowWMInfo)(void *, struct sdl_wm_info *) = NULL;
	*(void **)&GetVersion = dlsym(sdl_lib, "SDL_GetVersion");
	*(void **)&GetWindowWMInfo = dlsym(sdl_lib, "SDL_GetWindowWMInfo");
	if (!GetVersion || !GetWindowWMInfo)
		return false;
	memset(wm, 0, sizeof *wm);
	GetVersion(&wm->version);
	return GetWindowWMInfo(sdl_window, wm) != 0;
}

static void registry_global(void *data, void *registry, uint32_t name, const char *interface, uint32_t version)
{
	(void)data;
	(void)version;
	if (!host.wl_compositor && strcmp(interface, "wl_compositor") == 0)
		host.wl_compositor = host.wl_proxy_marshal_constructor_versioned(
			registry, WL_REGISTRY_BIND, host.wl_compositor_interface, 1u,
			name, "wl_compositor", 1u, (void *)NULL);
}

static void registry_global_remove(void *data, void *registry, uint32_t name)
{
	(void)data;
	(void)registry;
	(void)name;
}

static const struct wl_registry_listener registry_listener = {
	registry_global,
	registry_global_remove,
};

static bool probe_x11(const struct sdl_wm_info *wm)
{
	if (!wm->info.x11.display || !wm->info.x11.window)
		return false;
	if (!host.lib_x11)
		host.lib_x11 = dlopen("libX11.so.6", RTLD_LAZY | RTLD_LOCAL);
	if (!host.lib_xext)
		host.lib_xext = dlopen("libXext.so.6", RTLD_LAZY | RTLD_LOCAL);
	if (!host.lib_x11 || !host.lib_xext)
		return false;
	*(void **)&host.XShapeQueryExtension = dlsym(host.lib_xext, "XShapeQueryExtension");
	*(void **)&host.XShapeQueryVersion = dlsym(host.lib_xext, "XShapeQueryVersion");
	*(void **)&host.XShapeCombineRectangles = dlsym(host.lib_xext, "XShapeCombineRectangles");
	*(void **)&host.XShapeCombineMask = dlsym(host.lib_xext, "XShapeCombineMask");
	*(void **)&host.XFlush = dlsym(host.lib_x11, "XFlush");
	*(void **)&host.XDefaultRootWindow = dlsym(host.lib_x11, "XDefaultRootWindow");
	*(void **)&host.XInternAtom = dlsym(host.lib_x11, "XInternAtom");
	*(void **)&host.XSendEvent = dlsym(host.lib_x11, "XSendEvent");
	if (!host.XShapeQueryExtension || !host.XShapeQueryVersion ||
	    !host.XShapeCombineRectangles || !host.XShapeCombineMask || !host.XFlush)
		return false;
	int ev = 0, err = 0, maj = 0, min = 0;
	if (!host.XShapeQueryExtension(wm->info.x11.display, &ev, &err) ||
	    !host.XShapeQueryVersion(wm->info.x11.display, &maj, &min) ||
	    (maj < 1 || (maj == 1 && min < 1)))
		return false;
	host.x_display = wm->info.x11.display;
	host.x_window = wm->info.x11.window;
	return true;
}

static bool probe_wayland(const struct sdl_wm_info *wm)
{
	if (!wm->info.wl.display || !wm->info.wl.surface)
		return false;
	if (!host.lib_wl)
		host.lib_wl = dlopen("libwayland-client.so.0", RTLD_LAZY | RTLD_LOCAL);
	if (!host.lib_wl)
		return false;
	*(void **)&host.wl_proxy_marshal = dlsym(host.lib_wl, "wl_proxy_marshal");
	*(void **)&host.wl_proxy_marshal_constructor = dlsym(host.lib_wl, "wl_proxy_marshal_constructor");
	*(void **)&host.wl_proxy_marshal_constructor_versioned =
		dlsym(host.lib_wl, "wl_proxy_marshal_constructor_versioned");
	*(void **)&host.wl_proxy_add_listener = dlsym(host.lib_wl, "wl_proxy_add_listener");
	*(void **)&host.wl_proxy_destroy = dlsym(host.lib_wl, "wl_proxy_destroy");
	*(void **)&host.wl_display_roundtrip = dlsym(host.lib_wl, "wl_display_roundtrip");
	host.wl_registry_interface = dlsym(host.lib_wl, "wl_registry_interface");
	host.wl_compositor_interface = dlsym(host.lib_wl, "wl_compositor_interface");
	host.wl_region_interface = dlsym(host.lib_wl, "wl_region_interface");
	if (!host.wl_proxy_marshal || !host.wl_proxy_marshal_constructor ||
	    !host.wl_proxy_marshal_constructor_versioned || !host.wl_proxy_add_listener ||
	    !host.wl_proxy_destroy || !host.wl_display_roundtrip ||
	    !host.wl_registry_interface || !host.wl_compositor_interface || !host.wl_region_interface)
		return false;
	if (!host.wl_compositor || host.wl_display != wm->info.wl.display) {
		host.wl_compositor = NULL;
		void *reg = host.wl_proxy_marshal_constructor(wm->info.wl.display, WL_DISPLAY_GET_REGISTRY,
							      host.wl_registry_interface, (void *)NULL);
		if (!reg)
			return false;
		void (**impl)(void) = NULL;
		const void *p = &registry_listener;
		memcpy(&impl, &p, sizeof impl);
		host.wl_proxy_add_listener(reg, impl, NULL);
		host.wl_display_roundtrip(wm->info.wl.display);
		host.wl_proxy_destroy(reg);
		if (!host.wl_compositor)
			return false;
	}
	host.wl_display = wm->info.wl.display;
	host.wl_surface = wm->info.wl.surface;
	return true;
}

static enum backend_kind probe(void *sdl_lib, void *sdl_window)
{
	if (!sdl_lib || !sdl_window)
		return BACKEND_NONE;
	if (host.kind != BACKEND_UNPROBED && host.sdl_window == sdl_window) {
		struct sdl_wm_info wm;
		if (host.kind == BACKEND_WAYLAND && get_wm_info(sdl_lib, sdl_window, &wm) &&
		    wm.subsystem == SDL_SYSWM_WAYLAND && wm.info.wl.surface)
			host.wl_surface = wm.info.wl.surface;
		return host.kind;
	}
	host.sdl_window = sdl_window;
	struct sdl_wm_info wm;
	if (!get_wm_info(sdl_lib, sdl_window, &wm)) {
		host.kind = BACKEND_NONE;
		return host.kind;
	}
	if (wm.subsystem == SDL_SYSWM_X11 && probe_x11(&wm))
		host.kind = BACKEND_X11;
	else if (wm.subsystem == SDL_SYSWM_WAYLAND && probe_wayland(&wm))
		host.kind = BACKEND_WAYLAND;
	else
		host.kind = BACKEND_NONE;
	return host.kind;
}

static bool add_clipped_rect(x11_rect *out, unsigned *count, int x0, int y0, int x1, int y1, int ww, int wh)
{
	if (x0 < 0)
		x0 = 0;
	if (y0 < 0)
		y0 = 0;
	if (x1 > ww)
		x1 = ww;
	if (y1 > wh)
		y1 = wh;
	if (x0 >= x1 || y0 >= y1 || *count >= MAX_HOST_RECTS)
		return false;
	out[(*count)++] = (x11_rect){
		.x = (short)x0,
		.y = (short)y0,
		.width = (unsigned short)(x1 - x0),
		.height = (unsigned short)(y1 - y0),
	};
	return true;
}

static void wl_destroy_region(void *region)
{
	if (!region)
		return;
	host.wl_proxy_marshal(region, WL_REGION_DESTROY);
	host.wl_proxy_destroy(region);
}

bool seamless_host_available(void *sdl_lib, void *sdl_window)
{
	return probe(sdl_lib, sdl_window) != BACKEND_NONE;
}

bool seamless_host_is_wayland(void *sdl_lib, void *sdl_window)
{
	return probe(sdl_lib, sdl_window) == BACKEND_WAYLAND;
}

bool seamless_host_enable(void *sdl_lib, void *sdl_window, bool on, void (*wake_fn)(void *), void *wake_arg)
{
	(void)wake_fn;
	(void)wake_arg;
	enum backend_kind k = probe(sdl_lib, sdl_window);
	if (k == BACKEND_NONE)
		return false;
	host.have_input = host.have_bound = false;
	if (!on) {
		host.enabled = false;
		if (k == BACKEND_X11) {
			host.XShapeCombineMask(host.x_display, host.x_window, X_SHAPE_BOUNDING, 0, 0, 0UL, X_SHAPE_SET);
			host.XShapeCombineMask(host.x_display, host.x_window, X_SHAPE_INPUT, 0, 0, 0UL, X_SHAPE_SET);
			host.XFlush(host.x_display);
		} else if (k == BACKEND_WAYLAND && host.wl_surface) {
			/* NULL input region restores full-window input; opaque region restored on next refresh */
			host.wl_proxy_marshal(host.wl_surface, WL_SURFACE_SET_INPUT_REGION, (void *)NULL);
			void *opaque = host.wl_proxy_marshal_constructor(host.wl_compositor, WL_COMPOSITOR_CREATE_REGION,
									 host.wl_region_interface, (void *)NULL);
			if (opaque) {
				host.wl_proxy_marshal(opaque, WL_REGION_ADD, (int32_t)0, (int32_t)0,
						      (int32_t)16384, (int32_t)16384);
				host.wl_proxy_marshal(host.wl_surface, WL_SURFACE_SET_OPAQUE_REGION, opaque);
				wl_destroy_region(opaque);
			}
		}
		return true;
	}
	host.enabled = true;
	if (k == BACKEND_WAYLAND && host.wl_surface)
		host.wl_proxy_marshal(host.wl_surface, WL_SURFACE_SET_OPAQUE_REGION, (void *)NULL);
	return true;
}

void seamless_host_set_rects(void *sdl_lib, void *sdl_window, int ww, int wh,
			     const struct seamless_rect *rects, unsigned nrects, int vx, int vy, int vw, int vh,
			     unsigned sw, unsigned sh, double density, const struct ui_rect *ui_box,
			     const struct ui_rect *cursor_box, bool accept_all)
{
	if (!host.enabled || ww <= 0 || wh <= 0)
		return;
	enum backend_kind k = probe(sdl_lib, sdl_window);
	if (k == BACKEND_NONE)
		return;

	x11_rect input[MAX_HOST_RECTS];
	unsigned n_input = 0;
	double inv_d = density > 0 ? 1.0 / density : 1.0;

	if (accept_all) {
		add_clipped_rect(input, &n_input, 0, 0, ww, wh, ww, wh);
	} else {
		if (vw > 0 && vh > 0 && sw > 0 && sh > 0) {
			for (unsigned i = 0; i < nrects && n_input < SEAMLESS_MAX_RECTS; i++) {
				const struct seamless_rect *r = &rects[i];
				int x0 = (int)floor((vx + (double)r->x * vw / sw) * inv_d);
				int y0 = (int)floor((vy + (double)r->y * vh / sh) * inv_d);
				int x1 = (int)ceil((vx + (double)(r->x + r->w) * vw / sw) * inv_d);
				int y1 = (int)ceil((vy + (double)(r->y + r->h) * vh / sh) * inv_d);
				add_clipped_rect(input, &n_input, x0, y0, x1, y1, ww, wh);
			}
		}
		if (ui_box)
			add_clipped_rect(input, &n_input, ui_box->x, ui_box->y,
					 ui_box->x + ui_box->w, ui_box->y + ui_box->h, ww, wh);
	}

	bool same_input = host.have_input && n_input == host.n_last_input &&
			  (n_input == 0 || memcmp(input, host.last_input, n_input * sizeof *input) == 0);
	if (!same_input) {
		if (n_input)
			memcpy(host.last_input, input, n_input * sizeof *input);
		host.n_last_input = n_input;
		host.have_input = true;
	}

	if (k == BACKEND_X11) {
		x11_rect bound[MAX_HOST_RECTS];
		unsigned n_bound = n_input;
		if (n_input)
			memcpy(bound, input, n_input * sizeof *input);
		if (!accept_all && cursor_box)
			add_clipped_rect(bound, &n_bound, cursor_box->x, cursor_box->y,
					 cursor_box->x + cursor_box->w, cursor_box->y + cursor_box->h, ww, wh);
		bool same_bound = host.have_bound && n_bound == host.n_last_bound &&
				  (n_bound == 0 || memcmp(bound, host.last_bound, n_bound * sizeof *bound) == 0);
		if (!same_bound) {
			if (n_bound)
				memcpy(host.last_bound, bound, n_bound * sizeof *bound);
			host.n_last_bound = n_bound;
			host.have_bound = true;
		}
		if (!same_input || !same_bound) {
			static const x11_rect empty = { 0, 0, 0, 0 };
			if (!same_input)
				host.XShapeCombineRectangles(host.x_display, host.x_window, X_SHAPE_INPUT, 0, 0,
							     n_input ? input : &empty, (int)n_input,
							     X_SHAPE_SET, X_UNSORTED);
			if (!same_bound)
				host.XShapeCombineRectangles(host.x_display, host.x_window, X_SHAPE_BOUNDING, 0, 0,
							     n_bound ? bound : &empty, (int)n_bound,
							     X_SHAPE_SET, X_UNSORTED);
			host.XFlush(host.x_display);
		}
	} else if (k == BACKEND_WAYLAND && host.wl_surface && !same_input) {
		host.wl_proxy_marshal(host.wl_surface, WL_SURFACE_SET_OPAQUE_REGION, (void *)NULL);
		if (accept_all) {
			host.wl_proxy_marshal(host.wl_surface, WL_SURFACE_SET_INPUT_REGION, (void *)NULL);
		} else {
			void *reg = host.wl_proxy_marshal_constructor(host.wl_compositor, WL_COMPOSITOR_CREATE_REGION,
								      host.wl_region_interface, (void *)NULL);
			if (reg) {
				for (unsigned i = 0; i < n_input; i++)
					host.wl_proxy_marshal(reg, WL_REGION_ADD,
							      (int32_t)input[i].x, (int32_t)input[i].y,
							      (int32_t)input[i].width, (int32_t)input[i].height);
				host.wl_proxy_marshal(host.wl_surface, WL_SURFACE_SET_INPUT_REGION, reg);
				wl_destroy_region(reg);
			}
		}
	}
}

void seamless_host_refresh(void *sdl_lib, void *sdl_window)
{
	if (!host.enabled)
		return;
	enum backend_kind k = probe(sdl_lib, sdl_window);
	host.have_input = host.have_bound = false;
	if (k == BACKEND_WAYLAND && host.wl_surface)
		host.wl_proxy_marshal(host.wl_surface, WL_SURFACE_SET_OPAQUE_REGION, (void *)NULL);
}

void seamless_host_set_above(void *sdl_lib, void *sdl_window, bool above)
{
	enum backend_kind k = probe(sdl_lib, sdl_window);
	if (k != BACKEND_X11 || !host.XDefaultRootWindow || !host.XInternAtom || !host.XSendEvent || !host.XFlush)
		return;
	unsigned long root = host.XDefaultRootWindow(host.x_display);
	unsigned long a_state = host.XInternAtom(host.x_display, "_NET_WM_STATE", 0);
	unsigned long a_above = host.XInternAtom(host.x_display, "_NET_WM_STATE_ABOVE", 0);
	struct {
		int type;
		unsigned long serial;
		int send_event;
		void *display;
		unsigned long window;
		unsigned long message_type;
		int format;
		union {
			char b[20];
			short s[10];
			long l[5];
		} data;
		char pad[64];
	} msg;
	memset(&msg, 0, sizeof msg);
	msg.type = 33;                  /* ClientMessage */
	msg.window = host.x_window;
	msg.message_type = a_state;
	msg.format = 32;
	msg.data.l[0] = above ? 1 : 0;  /* _NET_WM_STATE_ADD / _NET_WM_STATE_REMOVE */
	msg.data.l[1] = (long)a_above;
	msg.data.l[3] = 2;              /* source indication: pager/tool */
	host.XSendEvent(host.x_display, root, 0, (1L << 20) | (1L << 19), &msg);
	host.XFlush(host.x_display);
}

bool seamless_host_pointer_inside(void)
{
	return true;
}

void seamless_host_shutdown(void)
{
	if (host.wl_compositor && host.wl_proxy_destroy)
		host.wl_proxy_destroy(host.wl_compositor);
	if (host.lib_wl)
		dlclose(host.lib_wl);
	if (host.lib_xext)
		dlclose(host.lib_xext);
	if (host.lib_x11)
		dlclose(host.lib_x11);
	memset(&host, 0, sizeof host);
}

#else

bool seamless_host_available(void *sdl_lib, void *sdl_window)
{
	(void)sdl_lib;
	(void)sdl_window;
	return false;
}

bool seamless_host_is_wayland(void *sdl_lib, void *sdl_window)
{
	(void)sdl_lib;
	(void)sdl_window;
	return false;
}

bool seamless_host_enable(void *sdl_lib, void *sdl_window, bool on, void (*wake_fn)(void *), void *wake_arg)
{
	(void)sdl_lib;
	(void)sdl_window;
	(void)on;
	(void)wake_fn;
	(void)wake_arg;
	return false;
}

void seamless_host_set_rects(void *sdl_lib, void *sdl_window, int ww, int wh,
			     const struct seamless_rect *rects, unsigned nrects, int vx, int vy, int vw, int vh,
			     unsigned sw, unsigned sh, double density, const struct ui_rect *ui_box,
			     const struct ui_rect *cursor_box, bool accept_all)
{
	(void)sdl_lib;
	(void)sdl_window;
	(void)ww;
	(void)wh;
	(void)rects;
	(void)nrects;
	(void)vx;
	(void)vy;
	(void)vw;
	(void)vh;
	(void)sw;
	(void)sh;
	(void)density;
	(void)ui_box;
	(void)cursor_box;
	(void)accept_all;
}

void seamless_host_refresh(void *sdl_lib, void *sdl_window)
{
	(void)sdl_lib;
	(void)sdl_window;
}

void seamless_host_set_above(void *sdl_lib, void *sdl_window, bool above)
{
	(void)sdl_lib;
	(void)sdl_window;
	(void)above;
}

bool seamless_host_pointer_inside(void)
{
	return true;
}

void seamless_host_shutdown(void)
{
}

#endif
#endif
