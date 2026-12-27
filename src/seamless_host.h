/*
 * Host windowing support for seamless mode: transparent window backdrop and
 * per-rectangle click-through hit-testing on macOS (seamless_mac.m: NSWindow +
 * CAMetalLayer + NSEvent mouse monitors) and Linux (seamless_linux.c: X11
 * XShape extension and Wayland wl_surface input/opaque regions, loaded via
 * dlopen so the binary links only glibc). All functions run on the window's
 * thread.
 */
#ifndef BLUE_SEAMLESS_HOST_H
#define BLUE_SEAMLESS_HOST_H

#include <stdbool.h>

#include "seamless.h"
#include "ui.h"

/* Whether `sdl_window` supports transparent click-through seamless mode. */
bool seamless_host_available(void *sdl_lib, void *sdl_window);

/* True when `sdl_window` is a Wayland surface (uses maximize instead of SetWindowPosition). */
bool seamless_host_is_wayland(void *sdl_lib, void *sdl_window);

/*
 * Turns transparent click-through mode on or off for `sdl_window`. `wake_fn`
 * is called on the window's thread when pointer hit-test state changes so the
 * window redraws its cursor cleanly.
 */
bool seamless_host_enable(void *sdl_lib, void *sdl_window, bool on, void (*wake_fn)(void *), void *wake_arg);

/*
 * Updates the opaque interactive regions: guest `rects` (`nrects` in `sw` x `sh`
 * screen pixels, drawn at view `(vx, vy, vw, vh)` in renderer pixels at `density`
 * pixels per window unit), plus `ui_box` and `cursor_box` (if non-NULL, in
 * window units; `cursor_box` is visual-only, never clickable). When `accept_all`
 * is true, the whole window (`ww` x `wh` units) is opaque and clickable.
 */
void seamless_host_set_rects(void *sdl_lib, void *sdl_window, int ww, int wh,
			     const struct seamless_rect *rects, unsigned nrects, int vx, int vy, int vw, int vh,
			     unsigned sw, unsigned sh, double density, const struct ui_rect *ui_box,
			     const struct ui_rect *cursor_box, bool accept_all);

/* Re-applies window transparency / opaque region after a window resize. */
void seamless_host_refresh(void *sdl_lib, void *sdl_window);

/* Keeps Blue's window above normal host windows (for reverse seamless mode). */
void seamless_host_set_above(void *sdl_lib, void *sdl_window, bool above);

/* Whether the host pointer is over an opaque interactive region (on macOS; X11/Wayland use ENTER/LEAVE). */
bool seamless_host_pointer_inside(void);

/* Releases any loaded X11 / Wayland handles when closing the window. */
void seamless_host_shutdown(void);

#endif
