#include <stdlib.h>
#include <string.h>

#include "../src/be.h"
#include "../src/mem.h"
#include "../src/seamless.h"
#include "test.h"

#ifdef __APPLE__
void test_seamless_mac(void);
#endif

#define LM_CUR_LAYER 0x0A90u
#define LM_MB_SAVE_LOC 0x0B5Cu
#define LM_MBAR_HEIGHT 0x0BAAu

#define LAYER_DEF 0x0000506Cu
#define DOC_DEF 0x0000440Cu

/* Writes a rectangular QuickDraw Region (handle at `h`, data at `p`) */
static void make_rect_rgn(struct mem *m, uint32_t h, uint32_t p, int16_t top, int16_t left, int16_t bottom,
			  int16_t right)
{
	mem_w32(m, h, p);
	mem_w16(m, p, 10);
	mem_w16(m, p + 2, (uint16_t)top);
	mem_w16(m, p + 4, (uint16_t)left);
	mem_w16(m, p + 6, (uint16_t)bottom);
	mem_w16(m, p + 8, (uint16_t)right);
}

static void make_layer(struct mem *m, uint32_t at, uint8_t vis, uint32_t parent, uint32_t next, uint32_t sub)
{
	memset(mem_ptr(m, at), 0, 168);
	mem_w8(m, at + 110, vis);
	mem_w32(m, at + 126, LAYER_DEF);
	mem_w32(m, at + 130, parent);
	mem_w32(m, at + 144, next);
	mem_w32(m, at + 164, sub);
}

static void make_window(struct mem *m, uint32_t at, uint8_t vis, uint32_t struc_h, uint32_t next)
{
	memset(mem_ptr(m, at), 0, 156);
	mem_w8(m, at + 110, vis);
	mem_w32(m, at + 114, struc_h);
	mem_w32(m, at + 126, DOC_DEF);
	mem_w32(m, at + 144, next);
}

static bool bit_at(const struct seamless *s, unsigned x, unsigned y)
{
	return (s->mask[(size_t)y * s->row_words + (x >> 6)] >> (x & 63)) & 1;
}

void test_seamless(void)
{
#ifdef __APPLE__
	test_seamless_mac();
#endif
	struct mem mem;
	CHECK_EQ(mem_init(&mem), 0);
	mem_map(&mem, 0, 1u << 20, MEM_RW);

	/*
	 * Two process layers under a root layer:
	 *   root (0x2000) -> app_layer (0x2200) -> finder_layer (0x2400)
	 *     app_layer:    win1 (0x3000, [40,100)x[50,150)) -> hidden_win (0x3200, vis=0)
	 *     finder_layer: finder_win (0x3400, [200,320)x[80,200)) -> desktop (0x3600, empty strucRgn)
	 */
	make_rect_rgn(&mem, 0x4000, 0x4100, 50, 40, 150, 100);
	make_rect_rgn(&mem, 0x4004, 0x4120, 30, 10, 290, 390);
	make_rect_rgn(&mem, 0x4008, 0x4140, 80, 200, 200, 320);
	make_rect_rgn(&mem, 0x400C, 0x4160, 0, 0, 0, 0);        /* Desktop's empty strucRgn */

	make_window(&mem, 0x3200, 0, 0x4004, 0);
	make_window(&mem, 0x3000, 1, 0x4000, 0x3200);
	make_window(&mem, 0x3600, 1, 0x400C, 0);
	make_window(&mem, 0x3400, 1, 0x4008, 0x3600);

	make_layer(&mem, 0x2000, 1, 0, 0, 0x2200);
	make_layer(&mem, 0x2200, 1, 0x2000, 0x2400, 0x3000);
	make_layer(&mem, 0x2400, 1, 0x2000, 0, 0x3400);

	/* CurLayer points at the front app's layer (not the root) */
	mem_w32(&mem, LM_CUR_LAYER, 0x2200);
	mem_w16(&mem, LM_MBAR_HEIGHT, 20);

	const unsigned w = 400, h = 300;
	uint8_t *fb = calloc((size_t)w * h, 4);
	uint8_t *changed = calloc(h, 1);
	CHECK(fb && changed);

	struct seamless s;
	seamless_init(&s);

	/* Focused: Menu bar [0,20) + both visible windows; Desktop and hidden window excluded */
	seamless_update(&s, &mem, fb, changed, true, w, h, 32, w * 4, true, false, false);
	CHECK_EQ(s.windows, 2);
	CHECK(bit_at(&s, 10, 5));               /* menu bar */
	CHECK(!bit_at(&s, 10, 25));             /* empty desktop */
	CHECK(bit_at(&s, 60, 100));             /* app window */
	CHECK(bit_at(&s, 250, 120));            /* background Finder folder window */
	CHECK(!bit_at(&s, 350, 250));           /* Desktop backdrop excluded */

	/* Unfocused: Menu bar hides, and rows 0..19 are marked changed even with unchanged fb */
	memset(changed, 0, h);
	uint64_t gen_before = s.generation;
	seamless_update(&s, &mem, fb, changed, false, w, h, 32, w * 4, false, false, false);
	CHECK(!bit_at(&s, 10, 5));
	CHECK_EQ(changed[0], 1);
	CHECK_EQ(changed[19], 1);
	CHECK_EQ(changed[25], 0);
	CHECK(s.generation > gen_before);
	CHECK_EQ(s.nrects, 4);                  /* y=50..80 (1), y=80..150 (2), y=150..200 (1) */

	/* Open pull-down menu in MBSaveLoc */
	mem_w32(&mem, LM_MB_SAVE_LOC, 0x5000);
	mem_w32(&mem, 0x5000, 0x5100);
	mem_w16(&mem, 0x5100, 28);              /* 1 active menu */
	mem_w16(&mem, 0x5100 + 28, 20);         /* top */
	mem_w16(&mem, 0x5100 + 30, 38);         /* left */
	mem_w16(&mem, 0x5100 + 32, 180);        /* bottom */
	mem_w16(&mem, 0x5100 + 34, 160);        /* right */
	mem_w32(&mem, 0x5100 + 36, 0x6000);     /* mbBitsSave != nil */
	seamless_update(&s, &mem, fb, changed, false, w, h, 32, w * 4, true, false, false);
	CHECK(bit_at(&s, 120, 170));            /* inside pulled-down menu */
	mem_w32(&mem, 0x5100 + 36, 0);          /* menu closed (mbBitsSave == nil) */
	seamless_update(&s, &mem, fb, changed, false, w, h, 32, w * 4, true, false, false);
	CHECK(!bit_at(&s, 120, 170));

	/* Live XOR drag outline outside windows while mouse_down is true */
	seamless_update(&s, &mem, fb, changed, false, w, h, 32, w * 4, true, true, false);
	CHECK(!bit_at(&s, 150, 240));
	put_be32(fb + (240 * w + 150) * 4, 0x00808080u);        /* DragGrayRgn XOR pixel */
	seamless_update(&s, &mem, fb, changed, false, w, h, 32, w * 4, true, true, false);
	CHECK(bit_at(&s, 150, 240));
	put_be32(fb + (240 * w + 150) * 4, 0x00000000u);        /* DragGrayRgn XORed back */
	seamless_update(&s, &mem, fb, changed, false, w, h, 32, w * 4, true, true, false);
	CHECK(!bit_at(&s, 150, 240));

	/* Transient invalid CurLayer mid-mutation falls back to the last valid mask */
	mem_w32(&mem, LM_CUR_LAYER, 0);
	seamless_update(&s, &mem, fb, changed, false, w, h, 32, w * 4, true, false, false);
	CHECK(bit_at(&s, 60, 100));
	CHECK(!bit_at(&s, 350, 250));

	/* Premultiplied alpha row application: masked-out pixels become 0x00000000 */
	uint32_t argb[400];
	for (unsigned x = 0; x < w; x++)
		argb[x] = 0xFF123456u;
	seamless_apply_row(argb, s.mask + (size_t)100 * s.row_words, w);
	CHECK_EQ(argb[10], 0x00000000u);
	CHECK_EQ(argb[60], 0xFF123456u);
	CHECK_EQ(argb[250], 0xFF123456u);

	/*
	 * Reverse seamless mode:
	 *   win1 (0x3000): real Mac OS window in front, strucRgn [40,100)x[50,150)
	 *   finder_win (0x3400): proxy window behind win1, strucRgn [70,320)x[60,220), contRgn [72,318)x[82,218)
	 */
	mem_w32(&mem, LM_CUR_LAYER, 0x2200);
	make_rect_rgn(&mem, 0x4008, 0x4140, 60, 70, 220, 320);  /* proxy strucRgn (with Platinum title bar 60..82) */
	make_rect_rgn(&mem, 0x4010, 0x4180, 82, 72, 218, 318);  /* proxy contRgn */
	mem_w32(&mem, 0x3400 + 118, 0x4010);                    /* contRgn on proxy window */
	uint32_t proxies[1] = { 0x3400 };
	seamless_reset(&s);
	memset(changed, 0, h);
	seamless_update_reverse(&s, &mem, fb, changed, true, w, h, 32, w * 4, false, proxies, 1);
	CHECK(bit_at(&s, 10, 5));               /* menu bar: opaque */
	CHECK(bit_at(&s, 10, 25));              /* Mac OS desktop: opaque */
	CHECK(bit_at(&s, 150, 70));             /* proxy's Platinum title bar: opaque */
	CHECK(bit_at(&s, 85, 100));             /* proxy content occluded by real OS 9 win1: opaque */
	CHECK(!bit_at(&s, 150, 120));           /* unoccluded proxy content: transparent cutout */
	CHECK(bit_at(&s, 310, 210));            /* bottom-right 15x15 Platinum grow box: opaque */
	CHECK(!bit_at(&s, 290, 210));           /* just left of grow box: transparent cutout */

	/* Pull-down menu over proxy cutout stays opaque */
	mem_w32(&mem, 0x5100 + 36, 0x6000);     /* reopen menu [38,160)x[20,180) */
	seamless_update_reverse(&s, &mem, fb, changed, false, w, h, 32, w * 4, false, proxies, 1);
	CHECK(bit_at(&s, 150, 120));            /* covered by open menu: opaque */
	CHECK(!bit_at(&s, 200, 120));           /* outside menu: still cutout */
	mem_w32(&mem, 0x5100 + 36, 0);

	/* Collapsed (WindowShade) proxy has empty contRgn -> completely opaque */
	make_rect_rgn(&mem, 0x4010, 0x4180, 0, 0, 0, 0);
	seamless_update_reverse(&s, &mem, fb, changed, false, w, h, 32, w * 4, false, proxies, 1);
	CHECK(bit_at(&s, 200, 120));

	seamless_free(&s);
	free(changed);
	free(fb);
	mem_free(&mem);
}
