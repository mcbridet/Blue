#include "seamless.h"

#include <stdlib.h>
#include <string.h>

#include "be.h"
#include "region.h"

/* Low-memory globals (Mac OS 8.5 to 9.2.2) */
#define LM_CUR_LAYER 0x0A90u            /* LayerPeek: current Layer Manager layer */
#define LM_MB_SAVE_LOC 0x0B5Cu          /* Handle (MBDFHeader): saved rects of open menus */
#define LM_MBAR_HEIGHT 0x0BAAu          /* short: menu bar height in pixels */

/* WindowRecord and LayerRecord offsets */
#define W_VISIBLE 110u
#define W_STRUC 114u
#define W_CONT 118u
#define W_DEFPROC 126u
#define W_DATA 130u                     /* parent LayerPeek in a LayerRecord */
#define W_NEXT 144u
#define W_SIZE 156u
#define L_SUBWINDOWS 164u
#define L_SIZE 168u
#define GROW_BOX_SIZE 15

#define MAX_WINDOWS 128
#define MAX_LAYER_DEPTH 16
#define MAX_NODES 256
#define DRAG_LINGER_FRAMES 3

void seamless_init(struct seamless *s)
{
	memset(s, 0, sizeof *s);
	s->generation = 1;
}

void seamless_free(struct seamless *s)
{
	free(s->mask);
	free(s->prev);
	free(s->occ);
	free(s->drag_ref);
	memset(s, 0, sizeof *s);
}

void seamless_reset(struct seamless *s)
{
	s->has_valid = false;
	s->was_masked = false;
	s->drag_down = false;
	s->drag_valid = false;
	s->drag_linger = 0;
	s->nrects = 0;
	s->generation++;
}

int seamless_mbar_height(struct mem *m)
{
	if (!mem_ok(m, LM_MBAR_HEIGHT, 2, MEM_R))
		return 0;
	int h = (int16_t)mem_r16(m, LM_MBAR_HEIGHT);
	return h > 0 && h <= 64 ? h : 0;
}

/* Sets bits [x0, x1) (clipped to [0, width)) in `row` */
static void set_span(uint64_t *row, int x0, int x1, int width)
{
	if (x0 < 0)
		x0 = 0;
	if (x1 > width)
		x1 = width;
	if (x0 >= x1)
		return;
	unsigned w0 = (unsigned)x0 >> 6, w1 = (unsigned)(x1 - 1) >> 6;
	uint64_t m0 = ~0ull << (x0 & 63);
	uint64_t m1 = ~0ull >> (63 - ((x1 - 1) & 63));
	if (w0 == w1) {
		row[w0] |= m0 & m1;
		return;
	}
	row[w0] |= m0;
	for (unsigned w = w0 + 1; w < w1; w++)
		row[w] = ~0ull;
	row[w1] |= m1;
}

/*
 * Walks the Layer Manager hierarchy from CurLayer (0x0A90) up to the root
 * layer and collects the strucRgn handles of all visible non-Desktop windows.
 * Returns false if guest memory looks mid-mutation.
 */
static bool collect_windows(struct mem *m, struct region *rgns, unsigned *out_count)
{
	*out_count = 0;
	if (!mem_ok(m, LM_CUR_LAYER, 4, MEM_R))
		return false;
	uint32_t root = mem_r32(m, LM_CUR_LAYER);
	if (root < 0x1000u || !mem_ok(m, root, L_SIZE, MEM_R))
		return false;
	uint32_t layer_def = mem_r32(m, root + W_DEFPROC);
	if (!layer_def)
		return false;
	for (unsigned hop = 0; hop < MAX_LAYER_DEPTH; hop++) {
		uint32_t parent = mem_r32(m, root + W_DATA);
		if (!parent)
			break;
		if (hop + 1 == MAX_LAYER_DEPTH || parent < 0x1000u || !mem_ok(m, parent, L_SIZE, MEM_R) ||
		    mem_r32(m, parent + W_DEFPROC) != layer_def)
			return false;
		root = parent;
	}

	uint32_t stack[MAX_LAYER_DEPTH * 2];
	unsigned sp = 0, visited = 0, nrgn = 0;
	stack[sp++] = root;
	while (sp > 0) {
		uint32_t node = stack[--sp];
		if (!node)
			continue;
		if (++visited > MAX_NODES || node < 0x1000u || !mem_ok(m, node, W_SIZE, MEM_R))
			return false;
		uint32_t next = mem_r32(m, node + W_NEXT);
		if (next && sp < sizeof stack / sizeof stack[0])
			stack[sp++] = next;
		if (mem_r32(m, node + W_DEFPROC) == layer_def) {
			if (!mem_ok(m, node, L_SIZE, MEM_R))
				return false;
			if (mem_r8(m, node + W_VISIBLE)) {
				uint32_t sub = mem_r32(m, node + L_SUBWINDOWS);
				if (sub && sp < sizeof stack / sizeof stack[0])
					stack[sp++] = sub;
			}
			continue;
		}
		if (!mem_r8(m, node + W_VISIBLE))
			continue;
		struct region rg;
		if (!region_open(&rg, m, mem_r32(m, node + W_STRUC)))
			return false;
		/* Finder's Desktop backdrop window has an empty strucRgn (0,0)-(0,0) */
		if (rg.left < rg.right && rg.top < rg.bottom && nrgn < MAX_WINDOWS)
			rgns[nrgn++] = rg;
	}
	*out_count = nrgn;
	return true;
}

/* Open pull-down, sticky, hierarchical and pop-up menu rectangles in MBSaveLoc (0x0B5C) */
static unsigned collect_menus(struct mem *m, int rects[][4], unsigned max)
{
	if (!mem_ok(m, LM_MB_SAVE_LOC, 4, MEM_R))
		return 0;
	uint32_t h = mem_r32(m, LM_MB_SAVE_LOC);
	if (!h || !mem_ok(m, h, 4, MEM_R))
		return 0;
	uint32_t p = mem_r32(m, h);
	if (!p || !mem_ok(m, p, 28, MEM_R))
		return 0;
	int16_t last = (int16_t)mem_r16(m, p);
	if (last <= 0 || (last % 28) != 0 || last > 28 * 8 || !mem_ok(m, p, 28u + (uint32_t)last, MEM_R))
		return 0;
	unsigned n = 0;
	for (int16_t off = 28; off <= last && n < max; off += 28) {
		uint32_t e = p + (uint32_t)off;
		if (!mem_r32(m, e + 8))         /* mbBitsSave == nil: menu already closed */
			continue;
		int t = (int16_t)mem_r16(m, e), l = (int16_t)mem_r16(m, e + 2);
		int b = (int16_t)mem_r16(m, e + 4), r = (int16_t)mem_r16(m, e + 6);
		if (l < r && t < b) {
			rects[n][0] = l;
			rects[n][1] = t;
			rects[n][2] = r + 2;    /* include MDEF drop shadow */
			rects[n][3] = b + 2;
			n++;
		}
	}
	return n;
}

/* Marks pixels on row `y` where `fb` differs from `ref` (XOR drag outlines, TrackDrag icons, contextual menus) */
static void diff_drag_row(uint64_t *mask_row, const uint8_t *fb, const uint8_t *ref, unsigned width, unsigned bpp,
			  size_t rb)
{
	if (memcmp(fb, ref, rb) == 0)
		return;
	switch (bpp) {
	case 32:
		for (unsigned x = 0; x < width; x++)
			if ((be32(fb + 4 * x) ^ be32(ref + 4 * x)) & 0x00FFFFFFu)
				mask_row[x >> 6] |= 1ull << (x & 63);
		break;
	case 16:
		for (unsigned x = 0; x < width; x++)
			if ((be16(fb + 2 * x) ^ be16(ref + 2 * x)) & 0x7FFFu)
				mask_row[x >> 6] |= 1ull << (x & 63);
		break;
	case 8:
		for (unsigned x = 0; x < width; x++)
			if (fb[x] != ref[x])
				mask_row[x >> 6] |= 1ull << (x & 63);
		break;
	default:
		for (size_t k = 0; k < rb; k++) {
			if (fb[k] == ref[k])
				continue;
			unsigned x0 = (unsigned)(k * 8 / bpp), x1 = (unsigned)((k + 1) * 8 / bpp);
			set_span(mask_row, (int)x0, (int)(x1 < width ? x1 : width), (int)width);
		}
		break;
	}
}

/* Converts the 1-bit mask into YX-banded rectangles, merging identical consecutive rows */
static unsigned build_rects(const uint64_t *mask, unsigned width, unsigned height, size_t row_words,
			    struct seamless_rect out[SEAMLESS_MAX_RECTS])
{
	unsigned n = 0, band_from = 0;
	for (unsigned y = 0; y < height; y++) {
		const uint64_t *row = mask + (size_t)y * row_words;
		if (y > 0 && memcmp(row, row - row_words, row_words * sizeof *row) == 0) {
			for (unsigned k = band_from; k < n; k++)
				out[k].h++;
			continue;
		}
		band_from = n;
		int row_runs[2 * REGION_MAX_SPANS];
		unsigned nruns = 0;
		int min_x = -1, max_x = 0;
		unsigned x = 0;
		while (x < width) {
			uint64_t w = row[x >> 6] >> (x & 63);
			if (!w) {
				x = ((x >> 6) + 1) << 6;
				continue;
			}
			x += (unsigned)__builtin_ctzll(w);
			if (x >= width)
				break;
			unsigned x0 = x;
			while (x < width) {
				uint64_t zeros = ~row[x >> 6] >> (x & 63);
				if (!zeros) {
					x = ((x >> 6) + 1) << 6;
					continue;
				}
				x += (unsigned)__builtin_ctzll(zeros);
				break;
			}
			if (x > width)
				x = width;
			if (min_x < 0)
				min_x = (int)x0;
			max_x = (int)x;
			if (nruns < REGION_MAX_SPANS) {
				row_runs[2 * nruns] = (int)x0;
				row_runs[2 * nruns + 1] = (int)x;
				nruns++;
			}
		}
		if (min_x < 0)
			continue;
		if (nruns < REGION_MAX_SPANS && n + nruns <= SEAMLESS_MAX_RECTS) {
			for (unsigned k = 0; k < nruns; k++)
				out[n++] = (struct seamless_rect){ (int16_t)row_runs[2 * k], (int16_t)y,
								   (int16_t)(row_runs[2 * k + 1] - row_runs[2 * k]), 1 };
		} else if (n < SEAMLESS_MAX_RECTS) {
			out[n++] = (struct seamless_rect){ (int16_t)min_x, (int16_t)y, (int16_t)(max_x - min_x), 1 };
		} else {
			/* Cap reached: expand the last rectangle's bounding box so no opaque pixel is lost */
			struct seamless_rect *last = &out[n - 1];
			int r0 = last->x < min_x ? last->x : min_x;
			int r1 = last->x + last->w > max_x ? last->x + last->w : max_x;
			last->x = (int16_t)r0;
			last->w = (int16_t)(r1 - r0);
			last->h = (int16_t)((int)y + 1 - last->y);
		}
	}
	return n;
}

void seamless_update(struct seamless *s, struct mem *m, const uint8_t *fb, uint8_t *row_changed, bool all_changed,
		     unsigned width, unsigned height, unsigned bpp, size_t rb, bool host_focused, bool mouse_down,
		     bool show_desktop)
{
	if (!width || !height)
		return;
	size_t row_words = (width + 63u) >> 6, total_words = row_words * height;
	bool resized = width != s->width || height != s->height || bpp != s->bpp || rb != s->rb;
	if (total_words > s->mask_cap) {
		uint64_t *a = calloc(total_words, sizeof *a), *b = calloc(total_words, sizeof *b);
		if (!a || !b) {
			free(a);
			free(b);
			return;
		}
		free(s->mask);
		free(s->prev);
		s->mask = a;
		s->prev = b;
		s->mask_cap = total_words;
		resized = true;
	}
	if (resized) {
		s->width = width;
		s->height = height;
		s->bpp = bpp;
		s->row_words = row_words;
		s->rb = rb;
		s->has_valid = false;
		s->was_masked = false;
		s->drag_valid = false;
		s->drag_linger = 0;
	}

	/* Snapshot the clean screen at the start of a mouse-down, for XOR/TrackDrag outlines */
	size_t fb_bytes = rb * height;
	if (mouse_down && !s->drag_down && fb) {
		if (fb_bytes > s->drag_cap) {
			uint8_t *buf = malloc(fb_bytes);
			if (buf) {
				free(s->drag_ref);
				s->drag_ref = buf;
				s->drag_cap = fb_bytes;
			}
		}
		if (s->drag_cap >= fb_bytes) {
			memcpy(s->drag_ref, fb, fb_bytes);
			s->drag_valid = true;
		}
	}
	if (mouse_down)
		s->drag_linger = DRAG_LINGER_FRAMES;
	else if (s->drag_linger > 0)
		s->drag_linger--;
	else
		s->drag_valid = false;
	s->drag_down = mouse_down;

	/* Swap previous mask for row-dirty comparison */
	uint64_t *tmp = s->prev;
	s->prev = s->mask;
	s->mask = tmp;

	if (show_desktop) {
		memset(s->mask, 0, total_words * sizeof *s->mask);
		for (unsigned y = 0; y < height; y++)
			set_span(s->mask + (size_t)y * row_words, 0, (int)width, (int)width);
		s->has_valid = true;
	} else {
		struct region rgns[MAX_WINDOWS];
		unsigned nrgns = 0;
		if (collect_windows(m, rgns, &nrgns)) {
			s->windows = nrgns;
			memset(s->mask, 0, total_words * sizeof *s->mask);
			int mbar = host_focused ? seamless_mbar_height(m) : 0;
			int menus[8][4];
			unsigned nmenus = collect_menus(m, menus, 8);
			bool diff_drag = (mouse_down || s->drag_linger > 0) && s->drag_valid && fb;

			for (unsigned y = 0; y < height; y++) {
				uint64_t *row = s->mask + (size_t)y * row_words;
				if ((int)y < mbar) {
					set_span(row, 0, (int)width, (int)width);
					continue;
				}
				for (unsigned k = 0; k < nrgns; k++) {
					int spans[2 * REGION_MAX_SPANS];
					unsigned n = region_row(&rgns[k], (int)y, spans, REGION_MAX_SPANS);
					for (unsigned i = 0; i < n; i++)
						set_span(row, spans[2 * i], spans[2 * i + 1], (int)width);
				}
				for (unsigned k = 0; k < nmenus; k++)
					if ((int)y >= menus[k][1] && (int)y < menus[k][3])
						set_span(row, menus[k][0], menus[k][2], (int)width);
				if (diff_drag)
					diff_drag_row(row, fb + (size_t)y * rb, s->drag_ref + (size_t)y * rb, width,
						      bpp, rb);
			}
			s->has_valid = true;
		} else if (s->has_valid) {
			/* Mid-mutation in guest RAM: keep the previous frame's validated mask */
			memcpy(s->mask, s->prev, total_words * sizeof *s->mask);
		} else {
			memset(s->mask, 0, total_words * sizeof *s->mask);
		}
	}

	bool force = all_changed || !s->was_masked;
	for (unsigned y = 0; y < height; y++) {
		if (force || memcmp(s->mask + (size_t)y * row_words, s->prev + (size_t)y * row_words,
				    row_words * sizeof *s->mask) != 0)
			row_changed[y] = 1;
	}
	s->was_masked = true;

	struct seamless_rect rects[SEAMLESS_MAX_RECTS];
	unsigned nrects = build_rects(s->mask, width, height, row_words, rects);
	if (nrects != s->nrects || memcmp(rects, s->rects, nrects * sizeof *rects) != 0) {
		memcpy(s->rects, rects, nrects * sizeof *rects);
		s->nrects = nrects;
		s->generation++;
	}
}

/* Clears bits [x0, x1) in `row` wherever `occ` is 0 (clipped to [0, width)) */
static void clear_span_unoccluded(uint64_t *row, const uint64_t *occ, int x0, int x1, int width)
{
	if (x0 < 0)
		x0 = 0;
	if (x1 > width)
		x1 = width;
	if (x0 >= x1)
		return;
	unsigned w0 = (unsigned)x0 >> 6, w1 = (unsigned)(x1 - 1) >> 6;
	uint64_t m0 = ~0ull << (x0 & 63);
	uint64_t m1 = ~0ull >> (63 - ((x1 - 1) & 63));
	if (w0 == w1) {
		row[w0] &= ~((m0 & m1) & ~occ[w0]);
		return;
	}
	row[w0] &= ~(m0 & ~occ[w0]);
	for (unsigned w = w0 + 1; w < w1; w++)
		row[w] &= occ[w];
	row[w1] &= ~(m1 & ~occ[w1]);
}

struct rev_win {
	struct region struc;
	struct region cont;
	bool has_cont;
};

static bool is_proxy_window(uint32_t node, const uint32_t *proxy_wins, unsigned nproxy)
{
	for (unsigned k = 0; k < nproxy; k++)
		if (proxy_wins[k] == node)
			return true;
	return false;
}

/* Walks the Layer Manager front-to-back, collecting strucRgn for all windows and contRgn for proxy windows. */
static bool collect_windows_reverse(struct mem *m, const uint32_t *proxy_wins, unsigned nproxy,
				    struct rev_win *out, unsigned *out_count)
{
	*out_count = 0;
	if (!mem_ok(m, LM_CUR_LAYER, 4, MEM_R))
		return false;
	uint32_t root = mem_r32(m, LM_CUR_LAYER);
	if (root < 0x1000u || !mem_ok(m, root, L_SIZE, MEM_R))
		return false;
	uint32_t layer_def = mem_r32(m, root + W_DEFPROC);
	if (!layer_def)
		return false;
	for (unsigned hop = 0; hop < MAX_LAYER_DEPTH; hop++) {
		uint32_t parent = mem_r32(m, root + W_DATA);
		if (!parent)
			break;
		if (hop + 1 == MAX_LAYER_DEPTH || parent < 0x1000u || !mem_ok(m, parent, L_SIZE, MEM_R) ||
		    mem_r32(m, parent + W_DEFPROC) != layer_def)
			return false;
		root = parent;
	}

	uint32_t stack[MAX_LAYER_DEPTH * 2];
	unsigned sp = 0, visited = 0, nwin = 0;
	stack[sp++] = root;
	while (sp > 0) {
		uint32_t node = stack[--sp];
		if (!node)
			continue;
		if (++visited > MAX_NODES || node < 0x1000u || !mem_ok(m, node, W_SIZE, MEM_R))
			return false;
		uint32_t next = mem_r32(m, node + W_NEXT);
		if (next && sp < sizeof stack / sizeof stack[0])
			stack[sp++] = next;
		if (mem_r32(m, node + W_DEFPROC) == layer_def) {
			if (!mem_ok(m, node, L_SIZE, MEM_R))
				return false;
			if (mem_r8(m, node + W_VISIBLE)) {
				uint32_t sub = mem_r32(m, node + L_SUBWINDOWS);
				if (sub && sp < sizeof stack / sizeof stack[0])
					stack[sp++] = sub;
			}
			continue;
		}
		if (!mem_r8(m, node + W_VISIBLE))
			continue;
		struct region struc;
		if (!region_open(&struc, m, mem_r32(m, node + W_STRUC)))
			return false;
		if (struc.left >= struc.right || struc.top >= struc.bottom || nwin >= MAX_WINDOWS)
			continue;
		struct rev_win rw = { .struc = struc, .has_cont = false };
		if (is_proxy_window(node, proxy_wins, nproxy)) {
			struct region cont;
			if (!region_open(&cont, m, mem_r32(m, node + W_CONT)))
				return false;
			if (cont.left < cont.right && cont.top < cont.bottom) {
				rw.cont = cont;
				rw.has_cont = true;
			}
		}
		out[nwin++] = rw;
	}
	*out_count = nwin;
	return true;
}

void seamless_update_reverse(struct seamless *s, struct mem *m, const uint8_t *fb, uint8_t *row_changed,
			     bool all_changed, unsigned width, unsigned height, unsigned bpp, size_t rb,
			     bool mouse_down, const uint32_t *proxy_wins, unsigned nproxy)
{
	if (!width || !height)
		return;
	size_t row_words = (width + 63u) >> 6, total_words = row_words * height;
	bool resized = width != s->width || height != s->height || bpp != s->bpp || rb != s->rb;
	if (total_words > s->mask_cap) {
		uint64_t *a = calloc(total_words, sizeof *a), *b = calloc(total_words, sizeof *b);
		if (!a || !b) {
			free(a);
			free(b);
			return;
		}
		free(s->mask);
		free(s->prev);
		s->mask = a;
		s->prev = b;
		s->mask_cap = total_words;
		resized = true;
	}
	if (row_words > s->occ_cap) {
		uint64_t *o = calloc(row_words, sizeof *o);
		if (!o)
			return;
		free(s->occ);
		s->occ = o;
		s->occ_cap = row_words;
	}
	if (resized) {
		s->width = width;
		s->height = height;
		s->bpp = bpp;
		s->row_words = row_words;
		s->rb = rb;
		s->has_valid = false;
		s->was_masked = false;
		s->drag_valid = false;
		s->drag_linger = 0;
	}

	size_t fb_bytes = rb * height;
	if (mouse_down && !s->drag_down && fb) {
		if (fb_bytes > s->drag_cap) {
			uint8_t *buf = malloc(fb_bytes);
			if (buf) {
				free(s->drag_ref);
				s->drag_ref = buf;
				s->drag_cap = fb_bytes;
			}
		}
		if (s->drag_cap >= fb_bytes) {
			memcpy(s->drag_ref, fb, fb_bytes);
			s->drag_valid = true;
		}
	}
	if (mouse_down)
		s->drag_linger = DRAG_LINGER_FRAMES;
	else if (s->drag_linger > 0)
		s->drag_linger--;
	else
		s->drag_valid = false;
	s->drag_down = mouse_down;

	uint64_t *tmp = s->prev;
	s->prev = s->mask;
	s->mask = tmp;

	struct rev_win wins[MAX_WINDOWS];
	unsigned nwins = 0;
	if (collect_windows_reverse(m, proxy_wins, nproxy, wins, &nwins)) {
		s->windows = nwins;
		memset(s->mask, 0, total_words * sizeof *s->mask);
		int mbar = seamless_mbar_height(m);
		int menus[8][4];
		unsigned nmenus = collect_menus(m, menus, 8);
		bool diff_drag = (mouse_down || s->drag_linger > 0) && s->drag_valid && fb;

		for (unsigned y = 0; y < height; y++) {
			uint64_t *row = s->mask + (size_t)y * row_words;
			set_span(row, 0, (int)width, (int)width);
			if ((int)y < mbar)
				continue;
			memset(s->occ, 0, row_words * sizeof *s->occ);
			for (unsigned k = 0; k < nmenus; k++)
				if ((int)y >= menus[k][1] && (int)y < menus[k][3])
					set_span(s->occ, menus[k][0], menus[k][2], (int)width);

			for (unsigned k = 0; k < nwins; k++) {
				if (wins[k].has_cont) {
					int spans[2 * REGION_MAX_SPANS];
					unsigned n = region_row(&wins[k].cont, (int)y, spans, REGION_MAX_SPANS);
					bool in_grow_y = (int)y >= wins[k].cont.bottom - GROW_BOX_SIZE;
					int grow_left = wins[k].cont.right - GROW_BOX_SIZE;
					for (unsigned i = 0; i < n; i++) {
						int x0 = spans[2 * i], x1 = spans[2 * i + 1];
						if (in_grow_y && x1 > grow_left)
							x1 = grow_left;
						clear_span_unoccluded(row, s->occ, x0, x1, (int)width);
					}
				}
				int spans[2 * REGION_MAX_SPANS];
				unsigned n = region_row(&wins[k].struc, (int)y, spans, REGION_MAX_SPANS);
				for (unsigned i = 0; i < n; i++)
					set_span(s->occ, spans[2 * i], spans[2 * i + 1], (int)width);
			}
			if (diff_drag)
				diff_drag_row(row, fb + (size_t)y * rb, s->drag_ref + (size_t)y * rb, width, bpp, rb);
		}
		s->has_valid = true;
	} else if (s->has_valid) {
		memcpy(s->mask, s->prev, total_words * sizeof *s->mask);
	} else {
		memset(s->mask, 0, total_words * sizeof *s->mask);
		for (unsigned y = 0; y < height; y++)
			set_span(s->mask + (size_t)y * row_words, 0, (int)width, (int)width);
	}

	bool force = all_changed || !s->was_masked;
	for (unsigned y = 0; y < height; y++) {
		if (force || memcmp(s->mask + (size_t)y * row_words, s->prev + (size_t)y * row_words,
				    row_words * sizeof *s->mask) != 0)
			row_changed[y] = 1;
	}
	s->was_masked = true;

	struct seamless_rect rects[SEAMLESS_MAX_RECTS];
	unsigned nrects = build_rects(s->mask, width, height, row_words, rects);
	if (nrects != s->nrects || memcmp(rects, s->rects, nrects * sizeof *rects) != 0) {
		memcpy(s->rects, rects, nrects * sizeof *rects);
		s->nrects = nrects;
		s->generation++;
	}
}

void seamless_apply_row(uint32_t *argb, const uint64_t *mask_row, unsigned width)
{
	unsigned x = 0;
	for (; x + 64 <= width; x += 64) {
		uint64_t bits = mask_row[x >> 6];
		if (bits == ~0ull)
			continue;
		if (!bits) {
			memset(argb + x, 0, 64 * sizeof *argb);
			continue;
		}
		for (unsigned k = 0; k < 64; k++)
			if (!(bits >> k & 1))
				argb[x + k] = 0;
	}
	if (x < width) {
		uint64_t bits = mask_row[x >> 6];
		for (unsigned k = 0; x + k < width; k++)
			if (!(bits >> k & 1))
				argb[x + k] = 0;
	}
}
