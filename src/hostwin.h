/*
 * Reverse seamless mode guest proxy ("Blue Host Windows"): a foreground
 * PowerPC PEF application ('APPL', creator 'syHW') that creates native Mac OS
 * Platinum windows for each tracked host window, handles Classic Mac OS window
 * dragging, resizing, zooming, closing and z-order, and synchronizes geometry
 * and focus with the host backend (hostwin_host.h).
 */
#ifndef BLUE_HOSTWIN_H
#define BLUE_HOSTWIN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hostwin_host.h"
#include "ndrv.h"

#define HOSTWIN_FRAGMENT_MAX 8192u

/* Mapping between host screen coordinates and guest screen pixels */
struct hostwin_geom {
	bool valid;
	int win_x, win_y;               /* Blue's window origin in host units */
	int vx, vy, vw, vh;             /* guest screen viewport in renderer pixels */
	unsigned sw, sh;                /* guest screen dimensions in pixels */
	double density;                 /* renderer pixels per host unit */
};

struct hostwin_slot {
	bool used;
	uint64_t host_id;
	uint32_t win;                   /* guest WindowPtr */
	int gx, gy, gw, gh;             /* guest content rect */
	char title[HOSTWIN_TITLE_MAX];  /* last title set on the guest window */
	uint64_t grace_until_ns;        /* ignore host-side bounds updates until this monotonic time */
};

struct hostwin {
	struct ndrv_layout layout;
	bool running;
	bool quit;
	unsigned long launches, quits;

	uint32_t our_psn[2];
	uint32_t menu_apple, menu_file, menu_window;
	unsigned win_menu_clear, win_menu_idx;
	uint32_t win_menu_map[HOSTWIN_MAX];     /* menu item index -> guest WindowPtr */
	unsigned win_menu_count;

	struct hostwin_slot slots[HOSTWIN_MAX];
	uint64_t last_focused_host;     /* last host_id we already raised in Mac OS */

	/* Active event/sync working state */
	int cur_slot;
	uint32_t cur_win;
	uint32_t cur_point;
	int16_t cur_part;
	int cur_x, cur_y, cur_w, cur_h;
	bool cur_push_bounds;
	unsigned sync_idx;

	/* Latest host window list and display geometry, updated from the machine thread */
	struct hostwin_geom geom;
	struct hostwin_info host_list[HOSTWIN_MAX];
	unsigned host_count;
	uint64_t host_gen;

	/* Optional callback for host ops (defaults to hostwin_host_op; tests may override) */
	void (*op_fn)(void *ctx, enum hostwin_op_kind kind, uint64_t id, int x, int y, int w, int h);
	void *op_ctx;
};

void hostwin_init(struct hostwin *hw);

/* Builds the "Blue Host Windows" PEF application fragment; returns its size or 0. */
size_t hostwin_build(uint8_t *out, size_t size, struct ndrv_layout *layout);

/* Updates the latest host window list and display geometry for reconciliation. */
void hostwin_set_host(struct hostwin *hw, const struct hostwin_geom *geom, const struct hostwin_info *list,
		      unsigned count, uint64_t gen);

/* Collects the guest WindowPtrs of all active proxy windows (up to `max`); returns count. */
unsigned hostwin_proxy_windows(const struct hostwin *hw, uint32_t *out, unsigned max);

/* Coordinate conversion helpers (exposed for unit tests). */
void hostwin_host_to_guest(const struct hostwin_geom *g, int hx, int hy, int hw, int hh,
			   int *gx, int *gy, int *gw, int *gh);
void hostwin_guest_to_host(const struct hostwin_geom *g, int gx, int gy, int gw, int gh,
			   int *hx, int *hy, int *hw, int *hh);
bool hostwin_clamp_guest(int *gx, int *gy, int *gw, int *gh, unsigned sw, unsigned sh, int mbar);

/* UTF-8 to MacRoman Pascal string conversion (exposed for unit tests). */
size_t hostwin_utf8_to_macroman_pstr(const char *utf8, uint8_t *pstr, size_t max_chars);

/* Handles one host call from the "Blue Host Windows" guest application. */
void hostwin_call(struct hostwin *hw, struct ndrv_call *c);

#endif
