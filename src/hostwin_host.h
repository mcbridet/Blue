/*
 * Host window enumeration and management for reverse seamless mode:
 * discovers other normal windows on the host desktop (excluding Blue) and
 * applies move/resize/raise/close operations requested by Mac OS's Platinum
 * proxy windows.
 *
 * macOS (hostwin_mac.m): CoreGraphics CGWindowListCopyWindowInfo +
 * ApplicationServices Accessibility (AXUIElement) on a background worker thread.
 * Linux (hostwin_linux.c): X11 EWMH (_NET_CLIENT_LIST_STACKING, _NET_WM_NAME,
 * XMoveResizeWindow, XRaiseWindow, _NET_CLOSE_WINDOW, _MOTIF_WM_HINTS) via
 * dlopen("libX11.so.6") on a background worker thread.
 */
#ifndef BLUE_HOSTWIN_HOST_H
#define BLUE_HOSTWIN_HOST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HOSTWIN_MAX 32
#define HOSTWIN_TITLE_MAX 128

struct hostwin_info {
	uint64_t id;                    /* CGWindowID (macOS) or X11 Window */
	int x, y, w, h;                 /* global host screen units (points on macOS, pixels on X11) */
	char title[HOSTWIN_TITLE_MAX];  /* UTF-8 title */
	bool focused;                   /* frontmost window of the active non-Blue host app */
};

enum hostwin_op_kind {
	HOSTWIN_OP_SET_BOUNDS,
	HOSTWIN_OP_RAISE,
	HOSTWIN_OP_CLOSE,
};

/* Whether reverse seamless mode can enumerate/manage host windows on this display backend. */
bool hostwin_host_available(void *sdl_lib, void *sdl_window, char *why_not, size_t why_len);

/* Starts or stops host window tracking. `wake_fn` is called when the window list changes. */
bool hostwin_host_enable(void *sdl_lib, void *sdl_window, bool on, void (*wake_fn)(void *), void *wake_arg,
			 char *why_not, size_t why_len);

/* Whether host permissions allow moving/resizing/closing other apps' windows (Accessibility on macOS). */
bool hostwin_host_trusted(void);

/* Prompts for host permission and opens Accessibility settings on macOS if not yet granted. Returns current trust. */
bool hostwin_host_request_permission(void);

/* Copies up to `max` tracked host windows in front-to-back order; sets `*gen` to the snapshot generation. */
unsigned hostwin_host_snapshot(struct hostwin_info *out, unsigned max, uint64_t *gen);

/* Queues a move/resize, raise or close operation for host window `id`. */
void hostwin_host_op(enum hostwin_op_kind kind, uint64_t id, int x, int y, int w, int h);

/* Stops the worker thread and releases host resources. */
void hostwin_host_shutdown(void);

#endif
