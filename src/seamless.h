/*
 * Seamless mode: visible region mask and hit-test rectangles from guest RAM.
 *
 * Rather than running an agent loop inside Mac OS to poll window bounds, the
 * machine thread walks the Layer Manager's global window tree (CurLayer,
 * 0x0A90), the Menu Bar height (MBarHeight, 0x0BAA) and the Menu Manager's
 * saved menu rectangles (MBSaveLoc, 0x0B5C) between guest instruction chunks,
 * producing a 1-bit-per-pixel opacity mask and a list of YX-banded rectangles
 * for the host window's click-through region.
 */
#ifndef BLUE_SEAMLESS_H
#define BLUE_SEAMLESS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mem.h"

#define SEAMLESS_MAX_RECTS 512

struct seamless_rect {
	int16_t x, y, w, h;
};

struct seamless {
	unsigned width, height, bpp;
	size_t row_words, rb;
	uint64_t *mask;                 /* current frame's 1-bit-per-pixel opacity mask */
	uint64_t *prev;                 /* previous frame's mask, to mark rows whose alpha changed */
	uint64_t *occ;                  /* scratch row buffer for reverse seamless occlusion */
	size_t mask_cap;                /* uint64_t words allocated in each */
	size_t occ_cap;                 /* uint64_t words allocated in `occ` */
	bool has_valid;                 /* `mask` holds a validated walk */
	bool was_masked;                /* previous frame used the mask (false: all rows need alpha applied) */

	/* live drag/popup diff while the guest mouse button is held */
	uint8_t *drag_ref;
	size_t drag_cap;
	bool drag_down, drag_valid;
	unsigned drag_linger;           /* frames after button-up before dropping the diff */

	unsigned windows;               /* visible non-Desktop windows in the last valid walk */
	struct seamless_rect rects[SEAMLESS_MAX_RECTS];
	unsigned nrects;
	uint64_t generation;            /* increments whenever `rects` changes */
};

void seamless_init(struct seamless *s);
void seamless_free(struct seamless *s);

/* Reset state when leaving seamless mode (keeps allocations). */
void seamless_reset(struct seamless *s);

/* Mac OS's current menu bar height in pixels (LM_MBAR_HEIGHT, 0x0BAA), or 0 if hidden/unreadable. */
int seamless_mbar_height(struct mem *m);

/*
 * Updates the opacity mask and YX-banded rectangle list for a `width` x `height`
 * guest screen (`fb` holds `height` rows of `rb` bytes at `bpp` bits/pixel).
 * Marks any row in `row_changed` whose opacity mask changed since the last frame.
 */
void seamless_update(struct seamless *s, struct mem *m, const uint8_t *fb, uint8_t *row_changed, bool all_changed,
		     unsigned width, unsigned height, unsigned bpp, size_t rb, bool host_focused, bool mouse_down,
		     bool show_desktop);

/*
 * Reverse seamless mode: opaque everywhere (Classic Mac OS desktop, menu bar,
 * real Mac OS windows, Platinum title bars and grow boxes) except transparent
 * cutout holes inside the unoccluded content region of each window in
 * `proxy_wins[0..nproxy-1]`.
 */
void seamless_update_reverse(struct seamless *s, struct mem *m, const uint8_t *fb, uint8_t *row_changed,
			     bool all_changed, unsigned width, unsigned height, unsigned bpp, size_t rb,
			     bool mouse_down, const uint32_t *proxy_wins, unsigned nproxy);

/* Applies a 1-bit-per-pixel mask row (`row_words` words) to `width` ARGB8888 pixels, zeroing masked-out pixels to 0. */
void seamless_apply_row(uint32_t *argb, const uint64_t *mask_row, unsigned width);

#endif
