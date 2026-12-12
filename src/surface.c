#include "surface.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "be.h"
#include "region.h"

bool surface_init(struct surface *s, int width, int height, struct gpu *gpu)
{
	return surface_init_aux(s, width, height, gpu, 0);
}

bool surface_init_aux(struct surface *s, int width, int height, struct gpu *gpu, unsigned aux)
{
	memset(s, 0, sizeof *s);
	if (width <= 0 || height <= 0 || width > 4096 || height > 4096 || aux > RASTER_AUX)
		return false;
	size_t n = (size_t)width * (size_t)height;
	s->target.width = width;
	s->target.height = height;
	s->target.color = calloc(n, 4);
	s->target.depth = calloc(n, sizeof(float));
	s->target.stencil = calloc(n, 1);
	for (unsigned k = 0; k < aux; k++)
		s->target.aux[k] = calloc(n, 4);
	s->naux = aux;
	bool ok = s->target.color && s->target.depth && s->target.stencil;
	for (unsigned k = 0; k < aux; k++)
		ok = ok && s->target.aux[k];
	if (!ok) {
		surface_free(s);
		return false;
	}
	if (gpu) {
		s->gpu_target = gpu_target_new_aux(gpu, width, height, aux);
		s->gpu = s->gpu_target ? gpu : NULL;
	}
	return true;
}

void surface_wait(struct surface *s)
{
	raster_wait();
	if (s->gpu)
		gpu_wait(s->gpu);
}

void surface_lose_gpu(struct surface *s)
{
	if (s->gpu_target)
		gpu_target_free(s->gpu, s->gpu_target);
	s->reading = false;
	s->gpu = NULL;
	s->gpu_target = NULL;
}

void surface_free(struct surface *s)
{
	surface_wait(s);
	surface_lose_gpu(s);
	free(s->target.color);
	free(s->target.depth);
	free(s->target.stencil);
	for (unsigned k = 0; k < RASTER_AUX; k++)
		free(s->target.aux[k]);
	for (int k = 0; k < 2; k++) {
		free(s->batch[k].cmds);
		free(s->batch[k].states);
	}
	memset(s, 0, sizeof *s);
}

static _Atomic uint64_t waited_ns, read_ns;

static uint64_t now_ns(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}

void surface_times(uint64_t *wait, uint64_t *read)
{
	*wait = atomic_load(&waited_ns);
	*read = atomic_load(&read_ns);
}

/* A batch drawn in the background, by the surface's backend (which may first finish the one before) */
static void draw_batch(struct surface *s, const struct surface_batch *b)
{
	if (!b->ncmds)
		return;
	if (s->gpu)
		gpu_start(s->gpu, s->gpu_target, b->states, b->cmds, b->ncmds);
	else
		raster_start(&s->target, b->states, b->cmds, b->ncmds);
}

/* The state for the next command: the last one recorded, unless it differs */
static bool push_state(struct surface_batch *b, const struct raster_state *st, unsigned *index)
{
	if (!b->nstates || memcmp(&b->states[b->nstates - 1], st, sizeof *st)) {
		if (b->nstates == b->states_cap) {
			unsigned cap = b->states_cap ? 2 * b->states_cap : 64;
			struct raster_state *n = realloc(b->states, cap * sizeof *n);
			if (!n)
				return false;
			b->states = n;
			b->states_cap = cap;
		}
		b->states[b->nstates++] = *st;
	}
	*index = b->nstates - 1;
	return true;
}

/* Whether the GPU can leave the colors' bits as they are: whole channels (glColorMask's), not an index's some */
static bool gpu_masks(uint32_t keep)
{
	for (int shift = 0; shift < 32; shift += 8) {
		uint32_t bits = keep >> shift & 255;
		if (bits != 0 && bits != 255)
			return false;
	}
	return true;
}

struct raster_cmd *surface_cmd(struct surface *s, const struct raster_state *state, uint8_t kind)
{
	if (s->gpu && !gpu_masks(state->color_keep) && surface_finish(s) && surface_read_depth(s)) {
		/* (drawn so far, and its buffers read back: on from here in software, which can) */
		for (unsigned k = 0; k < s->naux && s->gpu; k++)
			surface_read_aux(s, k);
		surface_lose_gpu(s);
	}
	struct surface_batch *b = &s->batch[s->rec];
	if (state->buffer && state->buffer <= RASTER_AUX)
		s->aux_new |= 1u << (state->buffer - 1);
	if (b->ncmds >= SURFACE_BATCH) {
		uint64_t t0 = now_ns();
		draw_batch(s, b);
		atomic_fetch_add(&waited_ns, now_ns() - t0);
		s->rec ^= 1;
		b = &s->batch[s->rec];
		b->ncmds = 0;           /* (drawing this one was waited for before the other started) */
		b->nstates = 0;
	}
	unsigned index;
	if (!push_state(b, state, &index))
		return NULL;
	if (b->ncmds == b->cmds_cap) {
		unsigned cap = b->cmds_cap ? 2 * b->cmds_cap : SURFACE_BATCH;
		struct raster_cmd *c = realloc(b->cmds, cap * sizeof *c);
		if (!c)
			return NULL;
		b->cmds = c;
		b->cmds_cap = cap;
	}
	struct raster_cmd *c = &b->cmds[b->ncmds++];
	memset(c, 0, sizeof *c);
	c->kind = kind;
	c->state = index;
	return c;
}

bool surface_pending(const struct surface *s)
{
	return s->batch[s->rec].ncmds != 0;
}

bool surface_busy(const struct surface *s)
{
	return s->batch[0].ncmds || s->batch[1].ncmds;
}

void surface_finish_start(struct surface *s)
{
	if (!s->gpu)
		return;                 /* (drawn in software when it ends) */
	uint64_t t0 = now_ns();
	const struct surface_batch *b = &s->batch[s->rec];
	s->reading = gpu_draw_read_start(s->gpu, s->gpu_target, b->states, b->cmds, b->ncmds, s->target.color);
	atomic_fetch_add(&waited_ns, now_ns() - t0);
}

bool surface_finish_end(struct surface *s)
{
	uint64_t t0 = now_ns();
	bool read = true;
	if (s->gpu) {
		read = s->reading && gpu_read_end(s->gpu);
		s->reading = false;
		atomic_fetch_add(&read_ns, now_ns() - t0);
	} else {
		draw_batch(s, &s->batch[s->rec]);
		surface_wait(s);
		atomic_fetch_add(&waited_ns, now_ns() - t0);
	}
	for (int k = 0; k < 2; k++) {
		s->batch[k].ncmds = 0;
		s->batch[k].nstates = 0;
	}
	if (read)
		return true;
	surface_lose_gpu(s);
	return false;
}

bool surface_read_aux(struct surface *s, unsigned k)
{
	if (k >= s->naux || !(s->aux_new >> k & 1))
		return true;
	s->aux_new &= ~(1u << k);
	if (!s->gpu || gpu_read_aux(s->gpu, s->gpu_target, k, s->target.aux[k]))
		return true;
	surface_lose_gpu(s);
	return false;
}

bool surface_finish(struct surface *s)
{
	surface_finish_start(s);
	return surface_finish_end(s);
}

bool surface_read_depth(struct surface *s)
{
	if (!s->gpu || gpu_read_depth(s->gpu, s->gpu_target, s->target.depth, s->target.stencil))
		return true;
	surface_lose_gpu(s);
	return false;
}

/* ---- guest memory --------------------------------------------------------------- */

/* Whether [addr, addr + len) can be read or (with translated code there dropped) written: page by page */
static bool guest_ok(struct mem *m, uint32_t addr, uint32_t len, bool write)
{
	if (!len)
		return true;
	if (addr + len - 1 < addr)
		return false;
	while (len) {
		uint32_t n = MEM_PAGE_SIZE - (addr & (MEM_PAGE_SIZE - 1));
		n = n < len ? n : len;
		if (write ? !mem_ok_w(m, addr, n) : !mem_ok(m, addr, n, MEM_R))
			return false;
		addr += n;
		len -= n;
	}
	return true;
}

/* ---- presenting ------------------------------------------------------------------- */

static void put_pixels(uint8_t *p, const uint32_t *src, int n, unsigned bits, bool alpha)
{
	for (int k = 0; k < n; k++) {
		uint32_t c = src[k];
		if (bits == 16)
			put_be16(p + 2 * k, (uint16_t)((c >> 9 & 0x7C00) | (c >> 6 & 0x03E0) | (c >> 3 & 0x001F)));
		else
			put_be32(p + 4 * k, alpha ? c : c & 0x00FFFFFFu);
	}
}

/*
 * A component v's 5 bits dithered by threshold b (0 to 15: its place in the
 * 4 x 4 matrix): v * 31 / 255 + (2b + 1) / 32, rounded down (at most 31)
 */
#define DITHER(b, v) (uint8_t)(((v) * 31 * 32 + (2 * (b) + 1) * 255) / (255 * 32))
#define DITHER4(b, v) DITHER(b, v), DITHER(b, (v) + 1), DITHER(b, (v) + 2), DITHER(b, (v) + 3)
#define DITHER16(b, v) DITHER4(b, v), DITHER4(b, (v) + 4), DITHER4(b, (v) + 8), DITHER4(b, (v) + 12)
#define DITHER64(b, v) DITHER16(b, v), DITHER16(b, (v) + 16), DITHER16(b, (v) + 32), DITHER16(b, (v) + 48)
#define DITHER256(b) { DITHER64(b, 0), DITHER64(b, 64), DITHER64(b, 128), DITHER64(b, 192) }
static const uint8_t dithered[16][256] = { DITHER256(0), DITHER256(1), DITHER256(2), DITHER256(3), DITHER256(4),
					   DITHER256(5), DITHER256(6), DITHER256(7), DITHER256(8), DITHER256(9),
					   DITHER256(10), DITHER256(11), DITHER256(12), DITHER256(13), DITHER256(14),
					   DITHER256(15) };

static inline void put_dithered_pixel(uint8_t *p, uint32_t c, const uint8_t *t)
{
	put_be16(p, (uint16_t)(t[c >> 16 & 255] << 10 | t[c >> 8 & 255] << 5 | t[c & 255]));
}

/* 16 bits a pixel, dithered (x, y: where the first pixel goes in the destination) */
static void put_dithered(uint8_t *p, const uint32_t *src, int n, int x, int y)
{
	static const uint8_t bayer[4][4] = { { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };
	const uint8_t *t[4];                    /* (the tables of the pixels from the first, 4 apart) */
	for (int j = 0; j < 4; j++)
		t[j] = dithered[bayer[(unsigned)y & 3][(unsigned)(x + j) & 3]];
	int k = 0;
	for (; k + 4 <= n; k += 4)
		for (int j = 0; j < 4; j++)
			put_dithered_pixel(p + 2 * (k + j), src[k + j], t[j]);
	for (; k < n; k++)
		put_dithered_pixel(p + 2 * k, src[k], t[k & 3]);
}

void surface_present(const struct surface *s, struct mem *m, const struct surface_dest *d, int l, int t, int r,
		     int b)
{
	/* within the surface, and the destination's writable part */
	l = l > 0 ? l : 0;
	t = t > 0 ? t : 0;
	r = r < s->target.width ? r : s->target.width;
	b = b < s->target.height ? b : s->target.height;
	l = l > d->left - d->x ? l : d->left - d->x;
	t = t > d->top - d->y ? t : d->top - d->y;
	r = r < d->right - d->x ? r : d->right - d->x;
	b = b < d->bottom - d->y ? b : d->bottom - d->y;
	if (l >= r || t >= b || (d->bits != 16 && d->bits != 32))
		return;
	struct region rg[2];
	unsigned nregions = 0;
	for (int k = 0; k < 2; k++)
		if (d->region[k] && region_open(&rg[nregions], m, d->region[k]))
			nregions++;
	const unsigned bpp = d->bits / 8;
	enum { MAX_SPANS = REGION_POINTS / 2 };
	for (int y = t; y < b; y++) {
		int spans[2 * MAX_SPANS] = { l, r }, row[2 * MAX_SPANS], both[2 * MAX_SPANS];
		unsigned n = 1;
		for (unsigned k = 0; k < nregions && n; k++) {
			unsigned nr = region_row(&rg[k], y + d->region_y, row, MAX_SPANS);
			for (unsigned i = 0; i < nr; i++) {
				row[2 * i] -= d->region_x;
				row[2 * i + 1] -= d->region_x;
			}
			n = region_intersect(spans, n, row, nr, both, MAX_SPANS);
			memcpy(spans, both, 2 * n * sizeof *spans);
		}
		for (unsigned i = 0; i < n; i++) {
			int x0 = spans[2 * i], x1 = spans[2 * i + 1];
			uint32_t addr = d->base + (uint32_t)(d->y + y) * d->row_bytes + (uint32_t)(d->x + x0) * bpp;
			uint32_t len = (uint32_t)(x1 - x0) * bpp;
			if (!guest_ok(m, addr, len, true))
				continue;
			const uint32_t *from = s->target.color + (size_t)y * (size_t)s->target.width + (size_t)x0;
			if (d->bits == 16 && d->dither)
				put_dithered(mem_ptr(m, addr), from, x1 - x0, d->x + x0, d->y + y);
			else
				put_pixels(mem_ptr(m, addr), from, x1 - x0, d->bits, d->alpha);
		}
	}
}
