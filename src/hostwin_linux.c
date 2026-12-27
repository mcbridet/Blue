#include "hostwin_host.h"

#include <stdio.h>

#ifndef __APPLE__

#ifdef __linux__
#include <dlfcn.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { SDL_SYSWM_X11 = 2, SDL_SYSWM_WAYLAND = 6 };

struct sdl_wm_info {
	struct { uint8_t major, minor, patch; } version;
	int subsystem;
	union {
		struct {
			void *display;
			unsigned long window;
		} x11;
		uint8_t pad[128];
	} info;
};

/* Minimal Xlib ABI structs (LP64 / ILP32 standard Xlib layout) */
typedef unsigned long x_window_t;
typedef unsigned long x_atom_t;

struct x_window_attrs {
	int x, y, width, height, border_width, depth;
	void *visual;
	x_window_t root;
	int c_class, bit_gravity, win_gravity, backing_store;
	unsigned long backing_planes, backing_pixel;
	int save_under;
	unsigned long colormap;
	int map_installed, map_state;
	long all_event_masks, your_event_mask, do_not_propagate_mask;
	int override_redirect;
	void *screen;
};

struct x_client_msg {
	int type;
	unsigned long serial;
	int send_event;
	void *display;
	x_window_t window;
	x_atom_t message_type;
	int format;
	union {
		char b[20];
		short s[10];
		long l[5];
	} data;
	char pad[64];
};

struct motif_hints {
	unsigned long flags;
	unsigned long functions;
	unsigned long decorations;
	long input_mode;
	unsigned long status;
};

enum {
	X_IS_VIEWABLE = 2,
	X_PROP_MODE_REPLACE = 0,
	X_CLIENT_MESSAGE = 33,
	X_SUBSTRUCTURE_REDIRECT = 1 << 20,
	X_SUBSTRUCTURE_NOTIFY = 1 << 19,
	MWM_HINTS_DECORATIONS = 1 << 1,
};

#define OP_QUEUE_CAP 64
#define POLL_INTERVAL_MS 100
#define MAX_STRIPPED 64

struct queued_op {
	enum hostwin_op_kind kind;
	uint64_t id;
	int x, y, w, h;
};

struct stripped_win {
	x_window_t win;
	bool had_prop;
	struct motif_hints orig;
};

static struct {
	pthread_mutex_t lock;
	pthread_cond_t cond;
	bool init, running, stop;
	pthread_t thread;

	void *lib_x11;
	x_window_t self_win;
	void *(*XOpenDisplay)(const char *);
	int (*XCloseDisplay)(void *);
	x_window_t (*XDefaultRootWindow)(void *);
	x_atom_t (*XInternAtom)(void *, const char *, int);
	int (*XGetWindowProperty)(void *, x_window_t, x_atom_t, long, long, int, x_atom_t,
				  x_atom_t *, int *, unsigned long *, unsigned long *, unsigned char **);
	int (*XChangeProperty)(void *, x_window_t, x_atom_t, x_atom_t, int, int, const unsigned char *, int);
	int (*XDeleteProperty)(void *, x_window_t, x_atom_t);
	int (*XFree)(void *);
	int (*XGetWindowAttributes)(void *, x_window_t, struct x_window_attrs *);
	int (*XTranslateCoordinates)(void *, x_window_t, x_window_t, int, int, int *, int *, x_window_t *);
	int (*XMoveResizeWindow)(void *, x_window_t, int, int, unsigned int, unsigned int);
	int (*XRaiseWindow)(void *, x_window_t);
	int (*XSendEvent)(void *, x_window_t, int, long, void *);
	int (*XFlush)(void *);
	void *(*XSetErrorHandler)(int (*)(void *, void *));

	void (*wake_fn)(void *);
	void *wake_arg;

	struct hostwin_info list[HOSTWIN_MAX];
	unsigned count;
	uint64_t gen;

	struct queued_op ops[OP_QUEUE_CAP];
	unsigned op_head, op_count;

	struct stripped_win stripped[MAX_STRIPPED];
	unsigned nstripped;
} xh;

static int ignore_x_error(void *dpy, void *ev)
{
	(void)dpy;
	(void)ev;
	return 0;
}

static void ensure_init(void)
{
	if (xh.init)
		return;
	pthread_mutex_init(&xh.lock, NULL);
	pthread_cond_init(&xh.cond, NULL);
	xh.init = true;
}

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

static bool load_x11(void)
{
	if (xh.lib_x11)
		return xh.XOpenDisplay != NULL;
	xh.lib_x11 = dlopen("libX11.so.6", RTLD_LAZY | RTLD_LOCAL);
	if (!xh.lib_x11)
		return false;
	*(void **)&xh.XOpenDisplay = dlsym(xh.lib_x11, "XOpenDisplay");
	*(void **)&xh.XCloseDisplay = dlsym(xh.lib_x11, "XCloseDisplay");
	*(void **)&xh.XDefaultRootWindow = dlsym(xh.lib_x11, "XDefaultRootWindow");
	*(void **)&xh.XInternAtom = dlsym(xh.lib_x11, "XInternAtom");
	*(void **)&xh.XGetWindowProperty = dlsym(xh.lib_x11, "XGetWindowProperty");
	*(void **)&xh.XChangeProperty = dlsym(xh.lib_x11, "XChangeProperty");
	*(void **)&xh.XDeleteProperty = dlsym(xh.lib_x11, "XDeleteProperty");
	*(void **)&xh.XFree = dlsym(xh.lib_x11, "XFree");
	*(void **)&xh.XGetWindowAttributes = dlsym(xh.lib_x11, "XGetWindowAttributes");
	*(void **)&xh.XTranslateCoordinates = dlsym(xh.lib_x11, "XTranslateCoordinates");
	*(void **)&xh.XMoveResizeWindow = dlsym(xh.lib_x11, "XMoveResizeWindow");
	*(void **)&xh.XRaiseWindow = dlsym(xh.lib_x11, "XRaiseWindow");
	*(void **)&xh.XSendEvent = dlsym(xh.lib_x11, "XSendEvent");
	*(void **)&xh.XFlush = dlsym(xh.lib_x11, "XFlush");
	*(void **)&xh.XSetErrorHandler = dlsym(xh.lib_x11, "XSetErrorHandler");
	if (!xh.XOpenDisplay || !xh.XCloseDisplay || !xh.XDefaultRootWindow || !xh.XInternAtom ||
	    !xh.XGetWindowProperty || !xh.XChangeProperty || !xh.XDeleteProperty || !xh.XFree ||
	    !xh.XGetWindowAttributes || !xh.XTranslateCoordinates || !xh.XMoveResizeWindow ||
	    !xh.XRaiseWindow || !xh.XSendEvent || !xh.XFlush || !xh.XSetErrorHandler) {
		dlclose(xh.lib_x11);
		xh.lib_x11 = NULL;
		xh.XOpenDisplay = NULL;
		return false;
	}
	return true;
}

static bool has_atom_in_prop(void *dpy, x_window_t w, x_atom_t prop, x_atom_t needle)
{
	x_atom_t type = 0;
	int fmt = 0;
	unsigned long n = 0, after = 0;
	unsigned char *data = NULL;
	if (xh.XGetWindowProperty(dpy, w, prop, 0, 32, 0, 0, &type, &fmt, &n, &after, &data) != 0 || !data)
		return false;
	bool found = false;
	if (fmt == 32) {
		const unsigned long *atoms = (const unsigned long *)data;
		for (unsigned long i = 0; i < n; i++)
			if (atoms[i] == needle)
				found = true;
	}
	xh.XFree(data);
	return found;
}

static void read_title(void *dpy, x_window_t w, x_atom_t net_wm_name, x_atom_t utf8, x_atom_t wm_name,
		       char *dst, size_t len)
{
	dst[0] = '\0';
	x_atom_t type = 0;
	int fmt = 0;
	unsigned long n = 0, after = 0;
	unsigned char *data = NULL;
	if (xh.XGetWindowProperty(dpy, w, net_wm_name, 0, 64, 0, utf8, &type, &fmt, &n, &after, &data) == 0 &&
	    data && n > 0) {
		size_t copy = n < len - 1 ? n : len - 1;
		memcpy(dst, data, copy);
		dst[copy] = '\0';
		xh.XFree(data);
		return;
	}
	if (data)
		xh.XFree(data);
	if (xh.XGetWindowProperty(dpy, w, wm_name, 0, 64, 0, 0, &type, &fmt, &n, &after, &data) == 0 &&
	    data && n > 0) {
		size_t copy = n < len - 1 ? n : len - 1;
		memcpy(dst, data, copy);
		dst[copy] = '\0';
	}
	if (data)
		xh.XFree(data);
}

static void strip_decorations(void *dpy, x_window_t w, x_atom_t motif_atom)
{
	for (unsigned k = 0; k < xh.nstripped; k++)
		if (xh.stripped[k].win == w)
			return;
	if (xh.nstripped >= MAX_STRIPPED)
		return;
	struct stripped_win sw = { .win = w };
	x_atom_t type = 0;
	int fmt = 0;
	unsigned long n = 0, after = 0;
	unsigned char *data = NULL;
	if (xh.XGetWindowProperty(dpy, w, motif_atom, 0, 5, 0, 0, &type, &fmt, &n, &after, &data) == 0 &&
	    data && fmt == 32 && n >= 5) {
		memcpy(&sw.orig, data, sizeof sw.orig);
		sw.had_prop = true;
	}
	if (data)
		xh.XFree(data);
	xh.stripped[xh.nstripped++] = sw;
	struct motif_hints hints = sw.had_prop ? sw.orig : (struct motif_hints){ 0 };
	hints.flags |= MWM_HINTS_DECORATIONS;
	hints.decorations = 0;
	xh.XChangeProperty(dpy, w, motif_atom, motif_atom, 32, X_PROP_MODE_REPLACE,
			   (const unsigned char *)&hints, 5);
}

static void restore_all_decorations(void *dpy, x_atom_t motif_atom)
{
	for (unsigned k = 0; k < xh.nstripped; k++) {
		const struct stripped_win *sw = &xh.stripped[k];
		if (sw->had_prop)
			xh.XChangeProperty(dpy, sw->win, motif_atom, motif_atom, 32, X_PROP_MODE_REPLACE,
					   (const unsigned char *)&sw->orig, 5);
		else
			xh.XDeleteProperty(dpy, sw->win, motif_atom);
	}
	xh.nstripped = 0;
	xh.XFlush(dpy);
}

static void *worker_main(void *arg)
{
	(void)arg;
	void *dpy = xh.XOpenDisplay(NULL);
	if (!dpy)
		return NULL;
	xh.XSetErrorHandler(ignore_x_error);
	x_window_t root = xh.XDefaultRootWindow(dpy);
	x_atom_t a_stack = xh.XInternAtom(dpy, "_NET_CLIENT_LIST_STACKING", 0);
	x_atom_t a_active = xh.XInternAtom(dpy, "_NET_ACTIVE_WINDOW", 0);
	x_atom_t a_name = xh.XInternAtom(dpy, "_NET_WM_NAME", 0);
	x_atom_t a_utf8 = xh.XInternAtom(dpy, "UTF8_STRING", 0);
	x_atom_t a_wm_name = xh.XInternAtom(dpy, "WM_NAME", 0);
	x_atom_t a_state = xh.XInternAtom(dpy, "_NET_WM_STATE", 0);
	x_atom_t a_hidden = xh.XInternAtom(dpy, "_NET_WM_STATE_HIDDEN", 0);
	x_atom_t a_type = xh.XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", 0);
	x_atom_t a_dock = xh.XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DOCK", 0);
	x_atom_t a_desktop = xh.XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DESKTOP", 0);
	x_atom_t a_splash = xh.XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_SPLASH", 0);
	x_atom_t a_notif = xh.XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_NOTIFICATION", 0);
	x_atom_t a_close = xh.XInternAtom(dpy, "_NET_CLOSE_WINDOW", 0);
	x_atom_t a_motif = xh.XInternAtom(dpy, "_MOTIF_WM_HINTS", 0);

	for (;;) {
		struct queued_op batch[OP_QUEUE_CAP];
		unsigned nops = 0;
		pthread_mutex_lock(&xh.lock);
		if (xh.stop) {
			pthread_mutex_unlock(&xh.lock);
			break;
		}
		while (xh.op_count > 0 && nops < OP_QUEUE_CAP) {
			batch[nops++] = xh.ops[xh.op_head];
			xh.op_head = (xh.op_head + 1) % OP_QUEUE_CAP;
			xh.op_count--;
		}
		pthread_mutex_unlock(&xh.lock);

		for (unsigned k = 0; k < nops; k++) {
			x_window_t w = (x_window_t)batch[k].id;
			if (batch[k].kind == HOSTWIN_OP_SET_BOUNDS) {
				xh.XMoveResizeWindow(dpy, w, batch[k].x, batch[k].y,
						     (unsigned)(batch[k].w > 1 ? batch[k].w : 1),
						     (unsigned)(batch[k].h > 1 ? batch[k].h : 1));
			} else if (batch[k].kind == HOSTWIN_OP_RAISE) {
				xh.XRaiseWindow(dpy, w);
			} else if (batch[k].kind == HOSTWIN_OP_CLOSE) {
				struct x_client_msg msg;
				memset(&msg, 0, sizeof msg);
				msg.type = X_CLIENT_MESSAGE;
				msg.window = w;
				msg.message_type = a_close;
				msg.format = 32;
				msg.data.l[1] = 2;
				xh.XSendEvent(dpy, root, 0, X_SUBSTRUCTURE_REDIRECT | X_SUBSTRUCTURE_NOTIFY, &msg);
			}
		}
		if (nops)
			xh.XFlush(dpy);

		x_window_t active_win = 0;
		x_atom_t type = 0;
		int fmt = 0;
		unsigned long n = 0, after = 0;
		unsigned char *data = NULL;
		if (xh.XGetWindowProperty(dpy, root, a_active, 0, 1, 0, 0, &type, &fmt, &n, &after, &data) == 0 &&
		    data && fmt == 32 && n >= 1)
			active_win = *(const unsigned long *)data;
		if (data) {
			xh.XFree(data);
			data = NULL;
		}

		struct hostwin_info list[HOSTWIN_MAX];
		unsigned count = 0;
		if (xh.XGetWindowProperty(dpy, root, a_stack, 0, 256, 0, 0, &type, &fmt, &n, &after, &data) == 0 &&
		    data && fmt == 32) {
			const unsigned long *wins = (const unsigned long *)data;
			for (long i = (long)n - 1; i >= 0 && count < HOSTWIN_MAX; i--) {
				x_window_t w = wins[i];
				if (!w || w == xh.self_win)
					continue;
				struct x_window_attrs a;
				if (!xh.XGetWindowAttributes(dpy, w, &a) || a.map_state != X_IS_VIEWABLE ||
				    a.override_redirect || a.width < 48 || a.height < 48)
					continue;
				if (has_atom_in_prop(dpy, w, a_state, a_hidden) ||
				    has_atom_in_prop(dpy, w, a_type, a_dock) ||
				    has_atom_in_prop(dpy, w, a_type, a_desktop) ||
				    has_atom_in_prop(dpy, w, a_type, a_splash) ||
				    has_atom_in_prop(dpy, w, a_type, a_notif))
					continue;
				int gx = 0, gy = 0;
				x_window_t child = 0;
				xh.XTranslateCoordinates(dpy, w, root, 0, 0, &gx, &gy, &child);
				strip_decorations(dpy, w, a_motif);
				struct hostwin_info *info = &list[count++];
				memset(info, 0, sizeof *info);
				info->id = (uint64_t)w;
				info->x = gx;
				info->y = gy;
				info->w = a.width;
				info->h = a.height;
				read_title(dpy, w, a_name, a_utf8, a_wm_name, info->title, sizeof info->title);
				if (!info->title[0])
					snprintf(info->title, sizeof info->title, "Host Window");
				info->focused = active_win && active_win != xh.self_win && w == active_win;
			}
			xh.XFree(data);
		}
		xh.XFlush(dpy);

		bool changed = false;
		void (*wake_fn)(void *) = NULL;
		void *wake_arg = NULL;
		pthread_mutex_lock(&xh.lock);
		if (count != xh.count || (count > 0 && memcmp(list, xh.list, count * sizeof *list) != 0)) {
			if (count)
				memcpy(xh.list, list, count * sizeof *list);
			xh.count = count;
			xh.gen++;
			changed = true;
			wake_fn = xh.wake_fn;
			wake_arg = xh.wake_arg;
		}
		pthread_mutex_unlock(&xh.lock);
		if (changed && wake_fn)
			wake_fn(wake_arg);

		struct timespec ts;
		clock_gettime(CLOCK_REALTIME, &ts);
		ts.tv_nsec += POLL_INTERVAL_MS * 1000000L;
		if (ts.tv_nsec >= 1000000000L) {
			ts.tv_sec += 1;
			ts.tv_nsec -= 1000000000L;
		}
		pthread_mutex_lock(&xh.lock);
		if (!xh.stop && xh.op_count == 0)
			pthread_cond_timedwait(&xh.cond, &xh.lock, &ts);
		pthread_mutex_unlock(&xh.lock);
	}

	restore_all_decorations(dpy, a_motif);
	xh.XCloseDisplay(dpy);
	return NULL;
}

bool hostwin_host_available(void *sdl_lib, void *sdl_window, char *why_not, size_t why_len)
{
	struct sdl_wm_info wm;
	if (!get_wm_info(sdl_lib, sdl_window, &wm)) {
		if (why_not && why_len)
			snprintf(why_not, why_len, "Reverse seamless mode isn't supported on this display backend");
		return false;
	}
	if (wm.subsystem == SDL_SYSWM_WAYLAND) {
		if (why_not && why_len)
			snprintf(why_not, why_len,
				 "Reverse seamless mode needs X11 (Wayland does not let apps manage other windows)");
		return false;
	}
	if (wm.subsystem != SDL_SYSWM_X11 || !load_x11()) {
		if (why_not && why_len)
			snprintf(why_not, why_len, "Reverse seamless mode needs X11");
		return false;
	}
	if (why_not && why_len)
		why_not[0] = '\0';
	return true;
}

bool hostwin_host_enable(void *sdl_lib, void *sdl_window, bool on, void (*wake_fn)(void *), void *wake_arg,
			 char *why_not, size_t why_len)
{
	ensure_init();
	if (why_not && why_len)
		why_not[0] = '\0';
	if (!on) {
		pthread_mutex_lock(&xh.lock);
		if (xh.running) {
			xh.stop = true;
			pthread_cond_signal(&xh.cond);
			pthread_mutex_unlock(&xh.lock);
			pthread_join(xh.thread, NULL);
			pthread_mutex_lock(&xh.lock);
			xh.running = false;
			xh.stop = false;
		}
		xh.count = 0;
		xh.op_head = xh.op_count = 0;
		xh.gen++;
		xh.wake_fn = NULL;
		xh.wake_arg = NULL;
		pthread_mutex_unlock(&xh.lock);
		return true;
	}
	struct sdl_wm_info wm;
	if (!hostwin_host_available(sdl_lib, sdl_window, why_not, why_len) || !get_wm_info(sdl_lib, sdl_window, &wm))
		return false;
	pthread_mutex_lock(&xh.lock);
	xh.self_win = wm.info.x11.window;
	xh.wake_fn = wake_fn;
	xh.wake_arg = wake_arg;
	if (!xh.running) {
		xh.stop = false;
		if (pthread_create(&xh.thread, NULL, worker_main, NULL) == 0) {
			xh.running = true;
		} else {
			pthread_mutex_unlock(&xh.lock);
			return false;
		}
	}
	pthread_mutex_unlock(&xh.lock);
	return true;
}

bool hostwin_host_trusted(void)
{
	return true;
}

bool hostwin_host_request_permission(void)
{
	return true;
}

unsigned hostwin_host_snapshot(struct hostwin_info *out, unsigned max, uint64_t *gen)
{
	if (!xh.init) {
		if (gen)
			*gen = 0;
		return 0;
	}
	pthread_mutex_lock(&xh.lock);
	unsigned n = xh.count < max ? xh.count : max;
	if (n && out)
		memcpy(out, xh.list, n * sizeof *out);
	if (gen)
		*gen = xh.gen;
	pthread_mutex_unlock(&xh.lock);
	return n;
}

void hostwin_host_op(enum hostwin_op_kind kind, uint64_t id, int x, int y, int w, int h)
{
	if (!xh.init || !id)
		return;
	pthread_mutex_lock(&xh.lock);
	if (xh.running) {
		if (kind == HOSTWIN_OP_SET_BOUNDS && xh.op_count > 0) {
			unsigned last = (xh.op_head + xh.op_count - 1) % OP_QUEUE_CAP;
			if (xh.ops[last].kind == HOSTWIN_OP_SET_BOUNDS && xh.ops[last].id == id) {
				xh.ops[last].x = x;
				xh.ops[last].y = y;
				xh.ops[last].w = w;
				xh.ops[last].h = h;
				pthread_cond_signal(&xh.cond);
				pthread_mutex_unlock(&xh.lock);
				return;
			}
		}
		if (xh.op_count < OP_QUEUE_CAP) {
			unsigned idx = (xh.op_head + xh.op_count++) % OP_QUEUE_CAP;
			xh.ops[idx] = (struct queued_op){ kind, id, x, y, w, h };
			pthread_cond_signal(&xh.cond);
		}
	}
	pthread_mutex_unlock(&xh.lock);
}

void hostwin_host_shutdown(void)
{
	if (!xh.init)
		return;
	hostwin_host_enable(NULL, NULL, false, NULL, NULL, NULL, 0);
	if (xh.lib_x11) {
		dlclose(xh.lib_x11);
		xh.lib_x11 = NULL;
	}
}

#else

bool hostwin_host_available(void *sdl_lib, void *sdl_window, char *why_not, size_t why_len)
{
	(void)sdl_lib;
	(void)sdl_window;
	if (why_not && why_len)
		snprintf(why_not, why_len, "Reverse seamless mode isn't supported on this platform");
	return false;
}

bool hostwin_host_enable(void *sdl_lib, void *sdl_window, bool on, void (*wake_fn)(void *), void *wake_arg,
			 char *why_not, size_t why_len)
{
	(void)sdl_lib;
	(void)sdl_window;
	(void)on;
	(void)wake_fn;
	(void)wake_arg;
	if (why_not && why_len)
		why_not[0] = '\0';
	return false;
}

bool hostwin_host_trusted(void)
{
	return false;
}

bool hostwin_host_request_permission(void)
{
	return false;
}

unsigned hostwin_host_snapshot(struct hostwin_info *out, unsigned max, uint64_t *gen)
{
	(void)out;
	(void)max;
	if (gen)
		*gen = 0;
	return 0;
}

void hostwin_host_op(enum hostwin_op_kind kind, uint64_t id, int x, int y, int w, int h)
{
	(void)kind;
	(void)id;
	(void)x;
	(void)y;
	(void)w;
	(void)h;
}

void hostwin_host_shutdown(void)
{
}

#endif
#endif
