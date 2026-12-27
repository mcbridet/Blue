#include <stdlib.h>
#include <string.h>

#include "../src/be.h"
#include "../src/hostwin.h"
#include "../src/mem.h"
#include "../src/ppc.h"
#include "../src/tools.h"
#include "test.h"

#define TOC 0x10000u
#define FRAME 0x20000u
#define TVECTORS 0x40000u
#define IMPORT(k) (TVECTORS + 8u * (k))

/* Import indices matching HW_IMPORTS in src/hostwin.c */
enum {
	I_InitGraf, I_InitFonts, I_InitWindows, I_InitMenus, I_TEInit, I_InitDialogs, I_InitCursor,
	I_NewMenu, I_AppendMenu, I_InsertMenu, I_DrawMenuBar, I_MenuSelect, I_HiliteMenu,
	I_CountMItems, I_DeleteMenuItem, I_SetMenuItemText,
	I_WaitNextEvent, I_FindWindow, I_SelectWindow, I_FrontWindow,
	I_DragWindow, I_GrowWindow, I_SizeWindow, I_MoveWindow,
	I_TrackGoAway, I_TrackBox, I_ZoomWindow,
	I_BeginUpdate, I_EndUpdate, I_SetPort, I_EraseRect, I_DrawGrowIcon, I_InvalRect,
	I_NewCWindow, I_DisposeWindow, I_SetWTitle,
	I_GetCurrentProcess, I_SetFrontProcess, I_SystemClick, I_COUNT
};

struct recorded_op {
	enum hostwin_op_kind kind;
	uint64_t id;
	int x, y, w, h;
};

struct op_log {
	struct recorded_op ops[16];
	unsigned count;
};

static void record_op(void *ctx, enum hostwin_op_kind kind, uint64_t id, int x, int y, int w, int h)
{
	struct op_log *log = ctx;
	if (log->count < 16)
		log->ops[log->count++] = (struct recorded_op){ kind, id, x, y, w, h };
}

static void step(struct hostwin *hw, struct mem *m, struct ndrv_call *c, uint32_t entry, uint32_t arg0)
{
	*c = (struct ndrv_call){ .mem = m, .entry = entry, .toc = TOC, .frame = FRAME, .arg = { arg0 } };
	hostwin_call(hw, c);
}

/* Writes a mock WindowRecord with a rectangular contRgn at `win` */
static void set_mock_window(struct mem *m, uint32_t win, uint32_t rgn_h, uint32_t rgn_p,
			    int16_t top, int16_t left, int16_t bottom, int16_t right)
{
	memset(mem_ptr(m, win), 0, 156);
	mem_w32(m, win + 118, rgn_h);
	mem_w32(m, rgn_h, rgn_p);
	mem_w16(m, rgn_p, 10);
	mem_w16(m, rgn_p + 2, (uint16_t)top);
	mem_w16(m, rgn_p + 4, (uint16_t)left);
	mem_w16(m, rgn_p + 6, (uint16_t)bottom);
	mem_w16(m, rgn_p + 8, (uint16_t)right);
}

static void test_fragment_and_helpers(void)
{
	struct hfs_file files[TOOLS_FILES];
	CHECK_EQ(tools_files(files), 0);
	const struct hfs_file *f = &files[TOOLS_HOSTWIN];
	CHECK(strcmp(f->name, "Blue Host Windows") == 0);
	CHECK_EQ(f->type, 0x4150504Cu);         /* 'APPL' */
	CHECK_EQ(f->creator, 0x73794857u);      /* 'syHW' */
	bool has_hc = false;
	for (uint32_t k = 0; k + 4 <= f->data_len; k += 4)
		has_hc |= be32(f->data + k) == PPC_HOSTCALL_INSN(HOSTCALL_TOOLS_HOSTWIN);
	CHECK(has_hc);

	/* Coordinate conversion at 2x Retina with non-zero origin */
	struct hostwin_geom g = {
		.valid = true, .win_x = 0, .win_y = 25,
		.vx = 0, .vy = 0, .vw = 2880, .vh = 1750,
		.sw = 1440, .sh = 875, .density = 2.0,
	};
	int gx, gy, gw, gh, hx, hy, hww, hwh;
	hostwin_host_to_guest(&g, 100, 125, 600, 400, &gx, &gy, &gw, &gh);
	CHECK_EQ(gx, 100);
	CHECK_EQ(gy, 100);
	CHECK_EQ(gw, 600);
	CHECK_EQ(gh, 400);
	hostwin_guest_to_host(&g, gx, gy, gw, gh, &hx, &hy, &hww, &hwh);
	CHECK_EQ(hx, 100);
	CHECK_EQ(hy, 125);
	CHECK_EQ(hww, 600);
	CHECK_EQ(hwh, 400);

	/* Clamping below menu bar + Platinum title bar */
	int cx = -10, cy = 5, cw = 100, ch = 50;
	CHECK(hostwin_clamp_guest(&cx, &cy, &cw, &ch, 1024, 768, 20));
	CHECK_EQ(cx, 6);
	CHECK_EQ(cy, 42);
	CHECK_EQ(cw, 160);
	CHECK_EQ(ch, 100);

	/* UTF-8 -> MacRoman Pascal string */
	uint8_t pstr[256];
	size_t n = hostwin_utf8_to_macroman_pstr("Safari \xE2\x80\x94 Test\xE2\x80\xA6 \xF0\x9F\x98\x80!", pstr, 127);
	CHECK_EQ(n, 16);
	CHECK_EQ(pstr[0], 16);
	CHECK(memcmp(pstr + 1, "Safari \xD1 Test\xC9 !", 16) == 0);
}

static void test_lifecycle_and_sync(void)
{
	struct mem m;
	CHECK_EQ(mem_init(&m), 0);
	mem_map(&m, 0, 1u << 20, MEM_RW);
	mem_w16(&m, 0x0BAA, 20);                /* MBarHeight */

	struct hostwin hw;
	struct op_log log = { 0 };
	hostwin_init(&hw);
	hw.op_fn = record_op;
	hw.op_ctx = &log;

	for (unsigned k = 0; k < I_COUNT; k++)
		mem_w32(&m, TOC + hw.layout.import[k], IMPORT(k));

	struct hostwin_geom g = {
		.valid = true, .win_x = 0, .win_y = 25,
		.vx = 0, .vy = 0, .vw = 1024, .vh = 768,
		.sw = 1024, .sh = 768, .density = 1.0,
	};
	struct hostwin_info list[1] = {
		{ .id = 42, .x = 100, .y = 30, .w = 500, .h = 350, .title = "Terminal", .focused = false },
	};
	hostwin_set_host(&hw, &g, list, 1, 1);

	/* Startup Toolbox init + menus + GetCurrentProcess -> sync creates window 42 */
	struct ndrv_call c;
	step(&hw, &m, &c, 0, 0);
	CHECK_EQ(c.tvector, IMPORT(I_InitGraf));
	static const unsigned init_seq[] = {
		I_InitFonts, I_InitWindows, I_InitMenus, I_TEInit, I_InitDialogs, I_InitCursor,
		I_NewMenu, I_InsertMenu, I_NewMenu, I_AppendMenu, I_InsertMenu,
		I_NewMenu, I_InsertMenu, I_DrawMenuBar, I_GetCurrentProcess,
	};
	for (unsigned k = 0; k < sizeof init_seq / sizeof init_seq[0]; k++) {
		step(&hw, &m, &c, NDRV_ENTRY_RESUME, 0x70000 + 0x100 * k);
		CHECK_EQ(c.tvector, IMPORT(init_seq[k]));
	}
	mem_w32(&m, c.out[0], 0);
	mem_w32(&m, c.out[0] + 4, 0x1234);

	/* Resume from GetCurrentProcess -> NewCWindow for host window 42 (y=5 was clamped to 42) */
	step(&hw, &m, &c, NDRV_ENTRY_RESUME, 0);
	CHECK(hw.running);
	CHECK_EQ(c.tvector, IMPORT(I_NewCWindow));
	CHECK_EQ(c.out[7], 42);
	uint32_t win42 = 0x50000;
	set_mock_window(&m, win42, 0x51000, 0x51100, 42, 100, 392, 600);
	step(&hw, &m, &c, NDRV_ENTRY_RESUME, win42);
	CHECK_EQ(c.tvector, IMPORT(I_WaitNextEvent));
	/* Clamping pushed aligned bounds back to host */
	CHECK_EQ(log.count, 1);
	CHECK_EQ(log.ops[0].kind, HOSTWIN_OP_SET_BOUNDS);
	CHECK_EQ(log.ops[0].id, 42);
	CHECK_EQ(log.ops[0].y, 67);             /* 42 guest + 25 win_y */

	uint32_t proxies[4];
	CHECK_EQ(hostwin_proxy_windows(&hw, proxies, 4), 1);
	CHECK_EQ(proxies[0], win42);

	/* User drags the Platinum title bar -> DragWindow -> emits SET_BOUNDS + RAISE */
	uint32_t ev = TOC + hw.layout.extra + 208;
	mem_w16(&m, ev, 1);                     /* mouseDown */
	mem_w32(&m, ev + 10, (30u << 16) | 200u);
	step(&hw, &m, &c, NDRV_ENTRY_RESUME, 1);
	CHECK_EQ(c.tvector, IMPORT(I_FindWindow));
	mem_w32(&m, c.out[1], win42);
	step(&hw, &m, &c, NDRV_ENTRY_RESUME, 4);        /* inDrag */
	CHECK_EQ(c.tvector, IMPORT(I_DragWindow));
	set_mock_window(&m, win42, 0x51000, 0x51100, 120, 220, 470, 720);
	log.count = 0;
	step(&hw, &m, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(I_WaitNextEvent));
	CHECK_EQ(log.count, 2);
	CHECK_EQ(log.ops[0].kind, HOSTWIN_OP_SET_BOUNDS);
	CHECK_EQ(log.ops[0].x, 220);
	CHECK_EQ(log.ops[0].y, 145);            /* 120 + 25 */
	CHECK_EQ(log.ops[1].kind, HOSTWIN_OP_RAISE);

	/* User clicks the Platinum close box -> TrackGoAway -> HOSTWIN_OP_CLOSE */
	mem_w16(&m, ev, 1);
	step(&hw, &m, &c, NDRV_ENTRY_RESUME, 1);
	CHECK_EQ(c.tvector, IMPORT(I_FindWindow));
	mem_w32(&m, c.out[1], win42);
	step(&hw, &m, &c, NDRV_ENTRY_RESUME, 6);        /* inGoAway */
	CHECK_EQ(c.tvector, IMPORT(I_TrackGoAway));
	log.count = 0;
	step(&hw, &m, &c, NDRV_ENTRY_RESUME, 1);
	CHECK_EQ(c.tvector, IMPORT(I_WaitNextEvent));
	CHECK_EQ(log.count, 1);
	CHECK_EQ(log.ops[0].kind, HOSTWIN_OP_CLOSE);
	CHECK_EQ(log.ops[0].id, 42);

	/* Host window title changes + gains focus (from another app) -> SetWTitle then SelectWindow + SetFrontProcess */
	hw.last_focused_host = 0;
	snprintf(list[0].title, sizeof list[0].title, "Terminal — zsh");
	list[0].focused = true;
	hostwin_set_host(&hw, &g, list, 1, 2);
	mem_w16(&m, ev, 0);                     /* nullEvent */
	step(&hw, &m, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(I_SetWTitle));
	step(&hw, &m, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(I_SelectWindow));
	CHECK_EQ(c.out[0], win42);
	step(&hw, &m, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(I_SetFrontProcess));
	step(&hw, &m, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(I_WaitNextEvent));

	/* Host window disappears -> DisposeWindow */
	hostwin_set_host(&hw, &g, NULL, 0, 3);
	step(&hw, &m, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(I_DisposeWindow));
	CHECK_EQ(c.out[0], win42);
	step(&hw, &m, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(I_WaitNextEvent));
	CHECK_EQ(hostwin_proxy_windows(&hw, proxies, 4), 0);

	/* Quit cleanly */
	hw.quit = true;
	step(&hw, &m, &c, NDRV_ENTRY_RESUME, 0);
	CHECK(c.done && !hw.running);
	CHECK_EQ(hw.quits, 1);

	mem_free(&m);
}

void test_hostwin(void)
{
	test_fragment_and_helpers();
	test_lifecycle_and_sync();
}
