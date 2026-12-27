#include "hostwin.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "be.h"
#include "region.h"
#include "seamless.h"
#include "tools.h"

#define FOURCC(a, b, c, d) ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))

/* InterfaceLib imports used by Blue Host Windows */
#define HW_IMPORTS(X) \
	X(InitGraf) X(InitFonts) X(InitWindows) X(InitMenus) X(TEInit) X(InitDialogs) X(InitCursor) \
	X(NewMenu) X(AppendMenu) X(InsertMenu) X(DrawMenuBar) X(MenuSelect) X(HiliteMenu) \
	X(CountMItems) X(DeleteMenuItem) X(SetMenuItemText) \
	X(WaitNextEvent) X(FindWindow) X(SelectWindow) X(FrontWindow) \
	X(DragWindow) X(GrowWindow) X(SizeWindow) X(MoveWindow) \
	X(TrackGoAway) X(TrackBox) X(ZoomWindow) \
	X(BeginUpdate) X(EndUpdate) X(SetPort) X(EraseRect) X(DrawGrowIcon) X(InvalRect) \
	X(NewCWindow) X(DisposeWindow) X(SetWTitle) \
	X(GetCurrentProcess) X(SetFrontProcess) X(SystemClick)

enum {
#define X(name) I_##name,
	HW_IMPORTS(X)
#undef X
	I_COUNT
};

static const struct ndrv_import hw_imports[I_COUNT] = {
#define X(name) { "InterfaceLib", #name },
	HW_IMPORTS(X)
#undef X
};

/* Guest data section layout (offsets from data section start) */
enum {
	D_QD = 0,
	D_THE_PORT = 202,
	D_EVENT = 208,                  /* EventRecord (16 bytes) */
	D_RECT = 224,                   /* Rect (8 bytes) */
	D_RECT2 = 232,                  /* Rect (8 bytes, drag/grow limits) */
	D_WINDOW = 240,                 /* WindowPtr out param (4 bytes) */
	D_PSN = 244,                    /* ProcessSerialNumber (8 bytes) */
	D_PSTR = 256,                   /* Str255 scratch (256 bytes) */
	D_SIZE = 512,
};

/* Classic Mac OS constants */
#define EVERY_EVENT 0xFFFFu
#define SLEEP_TICKS 3u                  /* ~50 ms between host syncs */
#define MOUSE_DOWN 1u
#define KEY_DOWN 3u
#define AUTO_KEY 5u
#define UPDATE_EVT 6u
#define ACTIVATE_EVT 8u
#define HIGH_LEVEL_EVENT 23u
#define CMD_KEY_MASK 0x0100u

#define IN_MENU_BAR 1
#define IN_SYS_WINDOW 2
#define IN_CONTENT 3
#define IN_DRAG 4
#define IN_GROW 5
#define IN_GO_AWAY 6
#define IN_ZOOM_IN 7
#define IN_ZOOM_OUT 8

#define ZOOM_DOC_PROC 8                 /* Platinum title bar + close, zoom, WindowShade & grow box */
#define WINDOW_CONT_RGN 118u            /* WindowRecord.contRgn */
#define PORT_RECT_OFF 16u               /* CGrafPort.portRect */

#define MENU_APPLE_ID 128
#define MENU_FILE_ID 129
#define MENU_WINDOW_ID 130

#define GRACE_NS 600000000ull           /* 600 ms grace period after guest-initiated move/resize */

/* State machine steps (ndrv state word 0) */
enum {
	ST_INIT_GRAF = 1, ST_INIT_FONTS, ST_INIT_WINDOWS, ST_INIT_MENUS, ST_TE_INIT, ST_INIT_DIALOGS, ST_INIT_CURSOR,
	ST_MENU_APPLE, ST_MENU_APPLE_INS, ST_MENU_FILE, ST_MENU_FILE_ADD, ST_MENU_FILE_INS,
	ST_MENU_WIN, ST_MENU_WIN_INS, ST_DRAW_MBAR, ST_GET_PSN,
	ST_WAIT_EVENT,
	ST_FIND_WINDOW, ST_FRONT_FOR_CONTENT, ST_SELECTED,
	ST_DRAGGED, ST_GROWN, ST_SIZED, ST_INVAL_PORT, ST_INVAL_DONE,
	ST_TRACK_GO_AWAY, ST_TRACK_BOX, ST_ZOOMED,
	ST_UPD_BEGIN, ST_UPD_PORT, ST_UPD_ERASE, ST_UPD_GROW, ST_UPD_END,
	ST_ACT_PORT, ST_ACT_GROW,
	ST_SYS_CLICK,
	ST_WM_COUNT, ST_WM_CLEAR, ST_WM_APPEND, ST_WM_NAME, ST_MENU_SELECT, ST_MENU_FRONT, ST_MENU_WIN_SEL, ST_MENU_UNHILITE,
	ST_KEY_FRONT,
	ST_SYNC_DISPOSED, ST_SYNC_CREATED, ST_SYNC_TITLED, ST_SYNC_MOVED, ST_SYNC_SIZED,
	ST_SYNC_SELECT, ST_SYNC_FRONT_PROC,
	ST_QUIT_DISPOSED,
};

static uint64_t mono_ns(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void emit_op(struct hostwin *hw, enum hostwin_op_kind kind, uint64_t id, int x, int y, int w, int h)
{
	if (!id)
		return;
	if (hw->op_fn)
		hw->op_fn(hw->op_ctx, kind, id, x, y, w, h);
	else
		hostwin_host_op(kind, id, x, y, w, h);
}

size_t hostwin_build(uint8_t *out, size_t size, struct ndrv_layout *layout)
{
	static const uint8_t data[D_SIZE];
	const struct ndrv_spec spec = {
		.kind = FRAG_APPLICATION,
		.entries = 1,
		.hostcall = HOSTCALL_TOOLS_HOSTWIN,
		.imports = hw_imports,
		.import_count = I_COUNT,
		.extra = data,
		.extra_len = sizeof data,
	};
	return ndrv_build(&spec, out, size, layout);
}

void hostwin_init(struct hostwin *hw)
{
	static uint8_t scratch[HOSTWIN_FRAGMENT_MAX];
	memset(hw, 0, sizeof *hw);
	hostwin_build(scratch, sizeof scratch, &hw->layout);
	hw->cur_slot = -1;
}

void hostwin_set_host(struct hostwin *hw, const struct hostwin_geom *geom, const struct hostwin_info *list,
		      unsigned count, uint64_t gen)
{
	if (geom)
		hw->geom = *geom;
	unsigned n = count < HOSTWIN_MAX ? count : HOSTWIN_MAX;
	if (n && list)
		memcpy(hw->host_list, list, n * sizeof *list);
	hw->host_count = n;
	hw->host_gen = gen;
}

unsigned hostwin_proxy_windows(const struct hostwin *hw, uint32_t *out, unsigned max)
{
	unsigned n = 0;
	for (unsigned k = 0; k < HOSTWIN_MAX && n < max; k++) {
		if (hw->slots[k].used && hw->slots[k].win)
			out[n++] = hw->slots[k].win;
	}
	return n;
}

void hostwin_host_to_guest(const struct hostwin_geom *g, int hx, int hy, int hw_w, int hw_h,
			   int *gx, int *gy, int *gw, int *gh)
{
	if (!g || !g->valid || g->vw <= 0 || g->vh <= 0 || !g->sw || !g->sh || g->density <= 0) {
		*gx = hx;
		*gy = hy;
		*gw = hw_w;
		*gh = hw_h;
		return;
	}
	double ox = g->win_x + (double)g->vx / g->density;
	double oy = g->win_y + (double)g->vy / g->density;
	double ix = ((double)g->sw * g->density) / g->vw;
	double iy = ((double)g->sh * g->density) / g->vh;
	*gx = (int)lround((hx - ox) * ix);
	*gy = (int)lround((hy - oy) * iy);
	*gw = (int)lround(hw_w * ix);
	*gh = (int)lround(hw_h * iy);
}

void hostwin_guest_to_host(const struct hostwin_geom *g, int gx, int gy, int gw, int gh,
			   int *hx, int *hy, int *hw_w, int *hw_h)
{
	if (!g || !g->valid || g->vw <= 0 || g->vh <= 0 || !g->sw || !g->sh || g->density <= 0) {
		*hx = gx;
		*hy = gy;
		*hw_w = gw;
		*hw_h = gh;
		return;
	}
	double ox = g->win_x + (double)g->vx / g->density;
	double oy = g->win_y + (double)g->vy / g->density;
	double sx = (double)g->vw / ((double)g->sw * g->density);
	double sy = (double)g->vh / ((double)g->sh * g->density);
	*hx = (int)lround(ox + gx * sx);
	*hy = (int)lround(oy + gy * sy);
	*hw_w = (int)lround(gw * sx);
	*hw_h = (int)lround(gh * sy);
}

bool hostwin_clamp_guest(int *gx, int *gy, int *gw, int *gh, unsigned sw, unsigned sh, int mbar)
{
	int orig_x = *gx, orig_y = *gy, orig_w = *gw, orig_h = *gh;
	int min_top = (mbar > 0 ? mbar : 20) + 22;
	int min_w = 160, min_h = 100;
	int max_w = (int)sw > 24 ? (int)sw - 12 : min_w;
	int max_h = (int)sh > min_top + 16 ? (int)sh - min_top - 8 : min_h;
	if (max_w < min_w)
		max_w = min_w;
	if (max_h < min_h)
		max_h = min_h;

	if (*gw < min_w)
		*gw = min_w;
	if (*gw > max_w)
		*gw = max_w;
	if (*gh < min_h)
		*gh = min_h;
	if (*gh > max_h)
		*gh = max_h;

	if (*gx + *gw > (int)sw - 6)
		*gx = (int)sw - 6 - *gw;
	if (*gx < 6)
		*gx = 6;
	if (*gy + *gh > (int)sh - 6)
		*gy = (int)sh - 6 - *gh;
	if (*gy < min_top)
		*gy = min_top;

	return *gx != orig_x || *gy != orig_y || *gw != orig_w || *gh != orig_h;
}

size_t hostwin_utf8_to_macroman_pstr(const char *utf8, uint8_t *pstr, size_t max_chars)
{
	if (!utf8 || !pstr)
		return 0;
	if (max_chars > 255)
		max_chars = 255;
	size_t out = 0;
	const unsigned char *s = (const unsigned char *)utf8;
	while (*s && out < max_chars) {
		uint32_t cp = 0;
		if (*s < 0x80) {
			cp = *s++;
		} else if ((*s & 0xE0) == 0xC0 && (s[1] & 0xC0) == 0x80) {
			cp = ((uint32_t)(s[0] & 0x1F) << 6) | (uint32_t)(s[1] & 0x3F);
			s += 2;
		} else if ((*s & 0xF0) == 0xE0 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80) {
			cp = ((uint32_t)(s[0] & 0x0F) << 12) | ((uint32_t)(s[1] & 0x3F) << 6) | (uint32_t)(s[2] & 0x3F);
			s += 3;
		} else if ((*s & 0xF8) == 0xF0 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80 &&
			   (s[3] & 0xC0) == 0x80) {
			s += 4;
			continue;               /* skip emoji / astral symbols */
		} else {
			s++;
			continue;
		}

		uint8_t ch = 0;
		if (cp >= 0x20 && cp <= 0x7E)
			ch = (uint8_t)cp;
		else if (cp == 0x00A0)
			ch = ' ';
		else if (cp == 0x2013)
			ch = 0xD0;              /* en-dash */
		else if (cp == 0x2014)
			ch = 0xD1;              /* em-dash */
		else if (cp == 0x2018)
			ch = 0xD4;              /* left single quote */
		else if (cp == 0x2019)
			ch = 0xD5;              /* right single quote */
		else if (cp == 0x201C)
			ch = 0xD2;              /* left double quote */
		else if (cp == 0x201D)
			ch = 0xD3;              /* right double quote */
		else if (cp == 0x2022)
			ch = 0xA5;              /* bullet */
		else if (cp == 0x2026)
			ch = 0xC9;              /* ellipsis */
		else if (cp == 0x00A9)
			ch = 0xA9;              /* copyright */
		else if (cp == 0x00B7)
			ch = 0xE1;              /* middle dot */
		if (ch)
			pstr[1 + out++] = ch;
	}
	pstr[0] = (uint8_t)out;
	return out;
}

static uint32_t hw_data(const struct hostwin *hw, const struct ndrv_call *c)
{
	return c->toc + hw->layout.extra;
}

static void write_rect(struct mem *m, uint32_t addr, int top, int left, int bottom, int right)
{
	mem_w16(m, addr, (uint16_t)(int16_t)top);
	mem_w16(m, addr + 2, (uint16_t)(int16_t)left);
	mem_w16(m, addr + 4, (uint16_t)(int16_t)bottom);
	mem_w16(m, addr + 6, (uint16_t)(int16_t)right);
}

static bool read_window_cont_rect(struct mem *m, uint32_t win, int *gx, int *gy, int *gw, int *gh)
{
	if (!win || !mem_ok(m, win, WINDOW_CONT_RGN + 4, MEM_R))
		return false;
	struct region rg;
	if (!region_open(&rg, m, mem_r32(m, win + WINDOW_CONT_RGN)))
		return false;
	if (rg.left >= rg.right || rg.top >= rg.bottom)
		return false;
	*gx = rg.left;
	*gy = rg.top;
	*gw = rg.right - rg.left;
	*gh = rg.bottom - rg.top;
	return true;
}

static int find_slot_by_win(const struct hostwin *hw, uint32_t win)
{
	if (!win)
		return -1;
	for (unsigned k = 0; k < HOSTWIN_MAX; k++)
		if (hw->slots[k].used && hw->slots[k].win == win)
			return (int)k;
	return -1;
}

static int find_slot_by_host(const struct hostwin *hw, uint64_t host_id)
{
	if (!host_id)
		return -1;
	for (unsigned k = 0; k < HOSTWIN_MAX; k++)
		if (hw->slots[k].used && hw->slots[k].host_id == host_id)
			return (int)k;
	return -1;
}

static int find_host_index(const struct hostwin *hw, uint64_t host_id)
{
	for (unsigned k = 0; k < hw->host_count; k++)
		if (hw->host_list[k].id == host_id)
			return (int)k;
	return -1;
}

static void push_slot_bounds(struct hostwin *hw, struct mem *m, int slot_idx, bool also_raise)
{
	if (slot_idx < 0 || slot_idx >= HOSTWIN_MAX || !hw->slots[slot_idx].used)
		return;
	struct hostwin_slot *s = &hw->slots[slot_idx];
	int gx = 0, gy = 0, gw = 0, gh = 0;
	if (!read_window_cont_rect(m, s->win, &gx, &gy, &gw, &gh))
		return;
	bool changed = gx != s->gx || gy != s->gy || gw != s->gw || gh != s->gh;
	s->gx = gx;
	s->gy = gy;
	s->gw = gw;
	s->gh = gh;
	s->grace_until_ns = mono_ns() + GRACE_NS;
	if (changed) {
		int hx = 0, hy = 0, hww = 0, hwh = 0;
		hostwin_guest_to_host(&hw->geom, gx, gy, gw, gh, &hx, &hy, &hww, &hwh);
		emit_op(hw, HOSTWIN_OP_SET_BOUNDS, s->host_id, hx, hy, hww, hwh);
	}
	if (also_raise) {
		hw->last_focused_host = s->host_id;
		emit_op(hw, HOSTWIN_OP_RAISE, s->host_id, 0, 0, 0, 0);
	}
}

static void wait_next_event(struct hostwin *hw, struct ndrv_call *c)
{
	ndrv_set_state(c, 0, ST_WAIT_EVENT);
	ndrv_callout(c, ndrv_import(c, &hw->layout, I_WaitNextEvent), EVERY_EVENT, hw_data(hw, c) + D_EVENT,
		     SLEEP_TICKS, 0);
}

/* Disposes remaining proxy windows when quitting */
static void quit_step(struct hostwin *hw, struct ndrv_call *c)
{
	for (unsigned k = 0; k < HOSTWIN_MAX; k++) {
		if (hw->slots[k].used && hw->slots[k].win) {
			uint32_t w = hw->slots[k].win;
			hw->slots[k].used = false;
			hw->slots[k].win = 0;
			ndrv_set_state(c, 0, ST_QUIT_DISPOSED);
			ndrv_callout(c, ndrv_import(c, &hw->layout, I_DisposeWindow), w, 0, 0, 0);
			return;
		}
	}
	hw->running = false;
	hw->quit = false;
	hw->quits++;
	ndrv_finish(c, 0);
}

/* Reconciles one pending diff between host_list and guest proxy windows; returns true if a callout was issued. */
static bool sync_step(struct hostwin *hw, struct ndrv_call *c)
{
	struct mem *m = c->mem;
	uint32_t data = hw_data(hw, c);
	if (!hw->geom.valid || !hw->geom.sw || !hw->geom.sh)
		return false;
	int mbar = seamless_mbar_height(m);
	uint64_t now = mono_ns();

	/* 1. Dispose proxy windows whose host windows have disappeared */
	for (unsigned k = 0; k < HOSTWIN_MAX; k++) {
		if (hw->slots[k].used && find_host_index(hw, hw->slots[k].host_id) < 0) {
			uint32_t w = hw->slots[k].win;
			if (hw->last_focused_host == hw->slots[k].host_id)
				hw->last_focused_host = 0;
			hw->slots[k].used = false;
			hw->slots[k].win = 0;
			if (w) {
				ndrv_set_state(c, 0, ST_SYNC_DISPOSED);
				ndrv_callout(c, ndrv_import(c, &hw->layout, I_DisposeWindow), w, 0, 0, 0);
				return true;
			}
		}
	}

	/* 2. Create proxy windows for newly discovered host windows (back-to-front so initial z-order matches) */
	for (int i = (int)hw->host_count - 1; i >= 0; i--) {
		const struct hostwin_info *info = &hw->host_list[i];
		if (find_slot_by_host(hw, info->id) >= 0)
			continue;
		int free_slot = -1;
		for (unsigned k = 0; k < HOSTWIN_MAX; k++) {
			if (!hw->slots[k].used) {
				free_slot = (int)k;
				break;
			}
		}
		if (free_slot < 0)
			break;
		int gx = 0, gy = 0, gw = 0, gh = 0;
		hostwin_host_to_guest(&hw->geom, info->x, info->y, info->w, info->h, &gx, &gy, &gw, &gh);
		bool clamped = hostwin_clamp_guest(&gx, &gy, &gw, &gh, hw->geom.sw, hw->geom.sh, mbar);
		write_rect(m, data + D_RECT, gy, gx, gy + gh, gx + gw);
		uint8_t pstr[256];
		hostwin_utf8_to_macroman_pstr(info->title[0] ? info->title : "Host Window", pstr, 127);
		memcpy(mem_ptr(m, data + D_PSTR), pstr, (size_t)pstr[0] + 1);

		hw->cur_slot = free_slot;
		hw->cur_x = gx;
		hw->cur_y = gy;
		hw->cur_w = gw;
		hw->cur_h = gh;
		hw->cur_push_bounds = clamped;
		hw->slots[free_slot] = (struct hostwin_slot){
			.used = true,
			.host_id = info->id,
			.gx = gx,
			.gy = gy,
			.gw = gw,
			.gh = gh,
			.grace_until_ns = clamped ? now + GRACE_NS : 0,
		};
		memcpy(hw->slots[free_slot].title, info->title, sizeof hw->slots[free_slot].title);

		ndrv_set_state(c, 0, ST_SYNC_CREATED);
		ndrv_callout(c, ndrv_import(c, &hw->layout, I_NewCWindow),
			     0, data + D_RECT, data + D_PSTR, 1);
		c->out[4] = ZOOM_DOC_PROC;
		c->out[5] = 0xFFFFFFFFu;        /* front (we create back-to-front) */
		c->out[6] = 1;                  /* goAwayFlag */
		c->out[7] = (uint32_t)info->id;
		return true;
	}

	/* 3. Update titles and external bounds changes */
	for (unsigned i = 0; i < hw->host_count; i++) {
		const struct hostwin_info *info = &hw->host_list[i];
		int idx = find_slot_by_host(hw, info->id);
		if (idx < 0 || !hw->slots[idx].win)
			continue;
		struct hostwin_slot *s = &hw->slots[idx];

		if (strcmp(s->title, info->title) != 0) {
			memcpy(s->title, info->title, sizeof s->title);
			uint8_t pstr[256];
			hostwin_utf8_to_macroman_pstr(info->title[0] ? info->title : "Host Window", pstr, 127);
			memcpy(mem_ptr(m, data + D_PSTR), pstr, (size_t)pstr[0] + 1);
			ndrv_set_state(c, 0, ST_SYNC_TITLED);
			ndrv_callout(c, ndrv_import(c, &hw->layout, I_SetWTitle), s->win, data + D_PSTR, 0, 0);
			return true;
		}

		if (now >= s->grace_until_ns) {
			int gx = 0, gy = 0, gw = 0, gh = 0;
			hostwin_host_to_guest(&hw->geom, info->x, info->y, info->w, info->h, &gx, &gy, &gw, &gh);
			bool clamped = hostwin_clamp_guest(&gx, &gy, &gw, &gh, hw->geom.sw, hw->geom.sh, mbar);
			int cur_x = s->gx, cur_y = s->gy, cur_w = s->gw, cur_h = s->gh;
			bool collapsed = !read_window_cont_rect(m, s->win, &cur_x, &cur_y, &cur_w, &cur_h);
			if (!collapsed && (abs(gx - cur_x) > 2 || abs(gy - cur_y) > 2)) {
				s->gx = gx;
				s->gy = gy;
				s->grace_until_ns = now + (clamped ? GRACE_NS : 200000000ull);
				if (clamped) {
					int hx = 0, hy = 0, hww = 0, hwh = 0;
					hostwin_guest_to_host(&hw->geom, gx, gy, gw, gh, &hx, &hy, &hww, &hwh);
					emit_op(hw, HOSTWIN_OP_SET_BOUNDS, s->host_id, hx, hy, hww, hwh);
				}
				ndrv_set_state(c, 0, ST_SYNC_MOVED);
				ndrv_callout(c, ndrv_import(c, &hw->layout, I_MoveWindow),
					     s->win, (uint32_t)(int16_t)gx, (uint32_t)(int16_t)gy, 0);
				return true;
			}
			if (!collapsed && (abs(gw - cur_w) > 2 || abs(gh - cur_h) > 2)) {
				s->gw = gw;
				s->gh = gh;
				s->grace_until_ns = now + (clamped ? GRACE_NS : 200000000ull);
				if (clamped) {
					int hx = 0, hy = 0, hww = 0, hwh = 0;
					hostwin_guest_to_host(&hw->geom, gx, gy, gw, gh, &hx, &hy, &hww, &hwh);
					emit_op(hw, HOSTWIN_OP_SET_BOUNDS, s->host_id, hx, hy, hww, hwh);
				}
				ndrv_set_state(c, 0, ST_SYNC_SIZED);
				ndrv_callout(c, ndrv_import(c, &hw->layout, I_SizeWindow),
					     s->win, (uint32_t)(int16_t)gw, (uint32_t)(int16_t)gh, 1);
				return true;
			}
		}
	}

	/* 4. If a host window became focused directly (user clicked inside its cutout), raise its Platinum window */
	uint64_t focused_id = 0;
	for (unsigned i = 0; i < hw->host_count; i++) {
		if (hw->host_list[i].focused) {
			focused_id = hw->host_list[i].id;
			break;
		}
	}
	if (focused_id != hw->last_focused_host) {
		hw->last_focused_host = focused_id;
		if (focused_id) {
			int idx = find_slot_by_host(hw, focused_id);
			if (idx >= 0 && hw->slots[idx].win) {
				ndrv_set_state(c, 0, ST_SYNC_SELECT);
				ndrv_callout(c, ndrv_import(c, &hw->layout, I_SelectWindow), hw->slots[idx].win, 0, 0, 0);
				return true;
			}
		}
	}

	return false;
}

static void populate_window_menu(struct hostwin *hw, struct ndrv_call *c)
{
	struct mem *m = c->mem;
	uint32_t pstr = hw_data(hw, c) + D_PSTR;
	if (hw->win_menu_clear > 0) {
		uint32_t item = hw->win_menu_clear--;
		ndrv_set_state(c, 0, ST_WM_CLEAR);
		ndrv_callout(c, ndrv_import(c, &hw->layout, I_DeleteMenuItem), hw->menu_window, item, 0, 0);
		return;
	}
	if (hw->win_menu_idx < hw->win_menu_count) {
		memcpy(mem_ptr(m, pstr), "\x01 ", 2);
		ndrv_set_state(c, 0, ST_WM_APPEND);
		ndrv_callout(c, ndrv_import(c, &hw->layout, I_AppendMenu), hw->menu_window, pstr, 0, 0);
		return;
	}
	ndrv_set_state(c, 0, ST_MENU_SELECT);
	ndrv_callout(c, ndrv_import(c, &hw->layout, I_MenuSelect), hw->cur_point, 0, 0, 0);
}

static void handle_event(struct hostwin *hw, struct ndrv_call *c)
{
	struct mem *m = c->mem;
	uint32_t data = hw_data(hw, c);
	uint32_t ev = data + D_EVENT;
	uint16_t what = mem_r16(m, ev);
	uint32_t msg = mem_r32(m, ev + 2);
	uint32_t where = mem_r32(m, ev + 10);
	uint16_t mods = mem_r16(m, ev + 14);

	if (hw->quit || (what == HIGH_LEVEL_EVENT && msg == FOURCC('a', 'e', 'v', 't') &&
			 where == FOURCC('q', 'u', 'i', 't'))) {
		quit_step(hw, c);
		return;
	}

	switch (what) {
	case MOUSE_DOWN:
		hw->cur_point = where;
		mem_w32(m, data + D_WINDOW, 0);
		ndrv_set_state(c, 0, ST_FIND_WINDOW);
		ndrv_callout(c, ndrv_import(c, &hw->layout, I_FindWindow), where, data + D_WINDOW, 0, 0);
		return;
	case KEY_DOWN:
	case AUTO_KEY: {
		uint8_t ch = (uint8_t)(msg & 0xFFu);
		if ((mods & CMD_KEY_MASK) && (ch == 'w' || ch == 'W')) {
			ndrv_set_state(c, 0, ST_KEY_FRONT);
			ndrv_callout(c, ndrv_import(c, &hw->layout, I_FrontWindow), 0, 0, 0, 0);
			return;
		}
		break;
	}
	case UPDATE_EVT:
		if (msg && find_slot_by_win(hw, msg) >= 0) {
			hw->cur_win = msg;
			ndrv_set_state(c, 0, ST_UPD_BEGIN);
			ndrv_callout(c, ndrv_import(c, &hw->layout, I_BeginUpdate), msg, 0, 0, 0);
			return;
		}
		break;
	case ACTIVATE_EVT:
		if (msg && find_slot_by_win(hw, msg) >= 0) {
			hw->cur_win = msg;
			ndrv_set_state(c, 0, ST_ACT_PORT);
			ndrv_callout(c, ndrv_import(c, &hw->layout, I_SetPort), msg, 0, 0, 0);
			return;
		}
		break;
	default:
		break;
	}

	if (sync_step(hw, c))
		return;
	wait_next_event(hw, c);
}

void hostwin_call(struct hostwin *hw, struct ndrv_call *c)
{
	struct mem *m = c->mem;
	uint32_t data = hw_data(hw, c);

	if (c->entry == 0) {
		hw->launches++;
		hw->quit = false;
		hw->last_focused_host = 0;
		memset(hw->slots, 0, sizeof hw->slots);
		ndrv_set_state(c, 0, ST_INIT_GRAF);
		ndrv_callout(c, ndrv_import(c, &hw->layout, I_InitGraf), data + D_THE_PORT, 0, 0, 0);
		return;
	}

	uint32_t result = c->arg[0];
	uint32_t step = ndrv_state(c, 0);
	switch (step) {
	case ST_INIT_GRAF:
		ndrv_set_state(c, 0, ST_INIT_FONTS);
		ndrv_callout(c, ndrv_import(c, &hw->layout, I_InitFonts), 0, 0, 0, 0);
		return;
	case ST_INIT_FONTS:
		ndrv_set_state(c, 0, ST_INIT_WINDOWS);
		ndrv_callout(c, ndrv_import(c, &hw->layout, I_InitWindows), 0, 0, 0, 0);
		return;
	case ST_INIT_WINDOWS:
		ndrv_set_state(c, 0, ST_INIT_MENUS);
		ndrv_callout(c, ndrv_import(c, &hw->layout, I_InitMenus), 0, 0, 0, 0);
		return;
	case ST_INIT_MENUS:
		ndrv_set_state(c, 0, ST_TE_INIT);
		ndrv_callout(c, ndrv_import(c, &hw->layout, I_TEInit), 0, 0, 0, 0);
		return;
	case ST_TE_INIT:
		ndrv_set_state(c, 0, ST_INIT_DIALOGS);
		ndrv_callout(c, ndrv_import(c, &hw->layout, I_InitDialogs), 0, 0, 0, 0);
		return;
	case ST_INIT_DIALOGS:
		ndrv_set_state(c, 0, ST_INIT_CURSOR);
		ndrv_callout(c, ndrv_import(c, &hw->layout, I_InitCursor), 0, 0, 0, 0);
		return;
	case ST_INIT_CURSOR:
		memcpy(mem_ptr(m, data + D_PSTR), "\x01\x14", 2);      /* Apple menu */
		ndrv_set_state(c, 0, ST_MENU_APPLE);
		ndrv_callout(c, ndrv_import(c, &hw->layout, I_NewMenu), MENU_APPLE_ID, data + D_PSTR, 0, 0);
		return;
	case ST_MENU_APPLE:
		hw->menu_apple = result;
		ndrv_set_state(c, 0, ST_MENU_APPLE_INS);
		ndrv_callout(c, ndrv_import(c, &hw->layout, I_InsertMenu), result, 0, 0, 0);
		return;
	case ST_MENU_APPLE_INS:
		memcpy(mem_ptr(m, data + D_PSTR), "\x04" "File", 5);
		ndrv_set_state(c, 0, ST_MENU_FILE);
		ndrv_callout(c, ndrv_import(c, &hw->layout, I_NewMenu), MENU_FILE_ID, data + D_PSTR, 0, 0);
		return;
	case ST_MENU_FILE:
		hw->menu_file = result;
		memcpy(mem_ptr(m, data + D_PSTR), "\x07" "Close/W", 8);
		ndrv_set_state(c, 0, ST_MENU_FILE_ADD);
		ndrv_callout(c, ndrv_import(c, &hw->layout, I_AppendMenu), result, data + D_PSTR, 0, 0);
		return;
	case ST_MENU_FILE_ADD:
		ndrv_set_state(c, 0, ST_MENU_FILE_INS);
		ndrv_callout(c, ndrv_import(c, &hw->layout, I_InsertMenu), hw->menu_file, 0, 0, 0);
		return;
	case ST_MENU_FILE_INS:
		memcpy(mem_ptr(m, data + D_PSTR), "\x06Window", 7);
		ndrv_set_state(c, 0, ST_MENU_WIN);
		ndrv_callout(c, ndrv_import(c, &hw->layout, I_NewMenu), MENU_WINDOW_ID, data + D_PSTR, 0, 0);
		return;
	case ST_MENU_WIN:
		hw->menu_window = result;
		ndrv_set_state(c, 0, ST_MENU_WIN_INS);
		ndrv_callout(c, ndrv_import(c, &hw->layout, I_InsertMenu), result, 0, 0, 0);
		return;
	case ST_MENU_WIN_INS:
		ndrv_set_state(c, 0, ST_DRAW_MBAR);
		ndrv_callout(c, ndrv_import(c, &hw->layout, I_DrawMenuBar), 0, 0, 0, 0);
		return;
	case ST_DRAW_MBAR:
		ndrv_set_state(c, 0, ST_GET_PSN);
		ndrv_callout(c, ndrv_import(c, &hw->layout, I_GetCurrentProcess), data + D_PSN, 0, 0, 0);
		return;
	case ST_GET_PSN:
		hw->our_psn[0] = mem_r32(m, data + D_PSN);
		hw->our_psn[1] = mem_r32(m, data + D_PSN + 4);
		hw->running = true;
		if (hw->quit) {
			quit_step(hw, c);
			return;
		}
		if (sync_step(hw, c))
			return;
		wait_next_event(hw, c);
		return;

	case ST_WAIT_EVENT:
		handle_event(hw, c);
		return;

	case ST_FIND_WINDOW: {
		int16_t part = (int16_t)result;
		uint32_t win = mem_r32(m, data + D_WINDOW);
		int slot = find_slot_by_win(hw, win);
		hw->cur_part = part;
		hw->cur_win = win;
		hw->cur_slot = slot;
		switch (part) {
		case IN_MENU_BAR: {
			hw->win_menu_count = 0;
			for (unsigned k = 0; k < HOSTWIN_MAX; k++)
				if (hw->slots[k].used && hw->slots[k].win)
					hw->win_menu_map[hw->win_menu_count++] = hw->slots[k].win;
			hw->win_menu_idx = 0;
			ndrv_set_state(c, 0, ST_WM_COUNT);
			ndrv_callout(c, ndrv_import(c, &hw->layout, I_CountMItems), hw->menu_window, 0, 0, 0);
			return;
		}
		case IN_SYS_WINDOW:
			ndrv_set_state(c, 0, ST_SYS_CLICK);
			ndrv_callout(c, ndrv_import(c, &hw->layout, I_SystemClick), data + D_EVENT, win, 0, 0);
			return;
		case IN_CONTENT:
			if (slot >= 0) {
				ndrv_set_state(c, 0, ST_FRONT_FOR_CONTENT);
				ndrv_callout(c, ndrv_import(c, &hw->layout, I_FrontWindow), 0, 0, 0, 0);
				return;
			}
			break;
		case IN_DRAG:
			if (slot >= 0) {
				int mbar = seamless_mbar_height(m);
				write_rect(m, data + D_RECT2, (mbar > 0 ? mbar : 20) + 4, -32000, 32000, 32000);
				ndrv_set_state(c, 0, ST_DRAGGED);
				ndrv_callout(c, ndrv_import(c, &hw->layout, I_DragWindow),
					     win, hw->cur_point, data + D_RECT2, 0);
				return;
			}
			break;
		case IN_GROW:
			if (slot >= 0) {
				int max_w = hw->geom.sw ? (int)hw->geom.sw : 4096;
				int max_h = hw->geom.sh ? (int)hw->geom.sh : 4096;
				write_rect(m, data + D_RECT2, 100, 160, max_h, max_w);
				ndrv_set_state(c, 0, ST_GROWN);
				ndrv_callout(c, ndrv_import(c, &hw->layout, I_GrowWindow),
					     win, hw->cur_point, data + D_RECT2, 0);
				return;
			}
			break;
		case IN_GO_AWAY:
			if (slot >= 0) {
				ndrv_set_state(c, 0, ST_TRACK_GO_AWAY);
				ndrv_callout(c, ndrv_import(c, &hw->layout, I_TrackGoAway), win, hw->cur_point, 0, 0);
				return;
			}
			break;
		case IN_ZOOM_IN:
		case IN_ZOOM_OUT:
			if (slot >= 0) {
				ndrv_set_state(c, 0, ST_TRACK_BOX);
				ndrv_callout(c, ndrv_import(c, &hw->layout, I_TrackBox),
					     win, hw->cur_point, (uint32_t)(uint16_t)part, 0);
				return;
			}
			break;
		default:
			break;
		}
		wait_next_event(hw, c);
		return;
	}

	case ST_FRONT_FOR_CONTENT:
		if (hw->cur_slot >= 0 && hw->slots[hw->cur_slot].used) {
			hw->last_focused_host = hw->slots[hw->cur_slot].host_id;
			emit_op(hw, HOSTWIN_OP_RAISE, hw->slots[hw->cur_slot].host_id, 0, 0, 0, 0);
			if (result != hw->cur_win) {
				ndrv_set_state(c, 0, ST_SELECTED);
				ndrv_callout(c, ndrv_import(c, &hw->layout, I_SelectWindow), hw->cur_win, 0, 0, 0);
				return;
			}
		}
		wait_next_event(hw, c);
		return;

	case ST_SELECTED:
	case ST_SYS_CLICK:
		wait_next_event(hw, c);
		return;

	case ST_DRAGGED:
		push_slot_bounds(hw, m, hw->cur_slot, true);
		wait_next_event(hw, c);
		return;

	case ST_GROWN:
		if (result != 0 && hw->cur_slot >= 0) {
			uint16_t new_w = (uint16_t)(result & 0xFFFFu);
			uint16_t new_h = (uint16_t)(result >> 16);
			ndrv_set_state(c, 0, ST_SIZED);
			ndrv_callout(c, ndrv_import(c, &hw->layout, I_SizeWindow), hw->cur_win, new_w, new_h, 1);
			return;
		}
		wait_next_event(hw, c);
		return;

	case ST_SIZED:
		push_slot_bounds(hw, m, hw->cur_slot, true);
		ndrv_set_state(c, 0, ST_INVAL_PORT);
		ndrv_callout(c, ndrv_import(c, &hw->layout, I_SetPort), hw->cur_win, 0, 0, 0);
		return;

	case ST_INVAL_PORT:
		ndrv_set_state(c, 0, ST_INVAL_DONE);
		ndrv_callout(c, ndrv_import(c, &hw->layout, I_InvalRect), hw->cur_win + PORT_RECT_OFF, 0, 0, 0);
		return;

	case ST_INVAL_DONE:
		wait_next_event(hw, c);
		return;

	case ST_TRACK_GO_AWAY:
		if ((result & 0xFFu) && hw->cur_slot >= 0 && hw->slots[hw->cur_slot].used)
			emit_op(hw, HOSTWIN_OP_CLOSE, hw->slots[hw->cur_slot].host_id, 0, 0, 0, 0);
		wait_next_event(hw, c);
		return;

	case ST_TRACK_BOX:
		if ((result & 0xFFu) && hw->cur_slot >= 0) {
			ndrv_set_state(c, 0, ST_ZOOMED);
			ndrv_callout(c, ndrv_import(c, &hw->layout, I_ZoomWindow),
				     hw->cur_win, (uint32_t)(uint16_t)hw->cur_part, 0, 0);
			return;
		}
		wait_next_event(hw, c);
		return;

	case ST_ZOOMED:
		push_slot_bounds(hw, m, hw->cur_slot, true);
		wait_next_event(hw, c);
		return;

	case ST_UPD_BEGIN:
		ndrv_set_state(c, 0, ST_UPD_PORT);
		ndrv_callout(c, ndrv_import(c, &hw->layout, I_SetPort), hw->cur_win, 0, 0, 0);
		return;
	case ST_UPD_PORT:
		ndrv_set_state(c, 0, ST_UPD_ERASE);
		ndrv_callout(c, ndrv_import(c, &hw->layout, I_EraseRect), hw->cur_win + PORT_RECT_OFF, 0, 0, 0);
		return;
	case ST_UPD_ERASE:
		ndrv_set_state(c, 0, ST_UPD_GROW);
		ndrv_callout(c, ndrv_import(c, &hw->layout, I_DrawGrowIcon), hw->cur_win, 0, 0, 0);
		return;
	case ST_UPD_GROW:
		ndrv_set_state(c, 0, ST_UPD_END);
		ndrv_callout(c, ndrv_import(c, &hw->layout, I_EndUpdate), hw->cur_win, 0, 0, 0);
		return;
	case ST_UPD_END:
		wait_next_event(hw, c);
		return;

	case ST_ACT_PORT:
		ndrv_set_state(c, 0, ST_ACT_GROW);
		ndrv_callout(c, ndrv_import(c, &hw->layout, I_DrawGrowIcon), hw->cur_win, 0, 0, 0);
		return;
	case ST_ACT_GROW:
		wait_next_event(hw, c);
		return;

	case ST_WM_COUNT: {
		int16_t cnt = (int16_t)result;
		hw->win_menu_clear = cnt > 0 ? (cnt > 64 ? 64u : (unsigned)cnt) : 0;
		populate_window_menu(hw, c);
		return;
	}
	case ST_WM_CLEAR:
		populate_window_menu(hw, c);
		return;
	case ST_WM_APPEND: {
		unsigned idx = hw->win_menu_idx++;
		int slot = find_slot_by_win(hw, hw->win_menu_map[idx]);
		uint8_t pstr[256];
		const char *title = slot >= 0 && hw->slots[slot].title[0] ? hw->slots[slot].title : "Host Window";
		hostwin_utf8_to_macroman_pstr(title, pstr, 127);
		memcpy(mem_ptr(m, data + D_PSTR), pstr, (size_t)pstr[0] + 1);
		ndrv_set_state(c, 0, ST_WM_NAME);
		ndrv_callout(c, ndrv_import(c, &hw->layout, I_SetMenuItemText),
			     hw->menu_window, idx + 1, data + D_PSTR, 0);
		return;
	}
	case ST_WM_NAME:
		populate_window_menu(hw, c);
		return;
	case ST_MENU_SELECT: {
		int16_t menu_id = (int16_t)(result >> 16);
		uint16_t item = (uint16_t)(result & 0xFFFFu);
		if (menu_id == MENU_FILE_ID && item == 1) {
			ndrv_set_state(c, 0, ST_MENU_FRONT);
			ndrv_callout(c, ndrv_import(c, &hw->layout, I_FrontWindow), 0, 0, 0, 0);
			return;
		}
		if (menu_id == MENU_WINDOW_ID && item >= 1 && item <= hw->win_menu_count) {
			uint32_t w = hw->win_menu_map[item - 1];
			int slot = find_slot_by_win(hw, w);
			if (slot >= 0) {
				hw->last_focused_host = hw->slots[slot].host_id;
				emit_op(hw, HOSTWIN_OP_RAISE, hw->slots[slot].host_id, 0, 0, 0, 0);
				ndrv_set_state(c, 0, ST_MENU_WIN_SEL);
				ndrv_callout(c, ndrv_import(c, &hw->layout, I_SelectWindow), w, 0, 0, 0);
				return;
			}
		}
		ndrv_set_state(c, 0, ST_MENU_UNHILITE);
		ndrv_callout(c, ndrv_import(c, &hw->layout, I_HiliteMenu), 0, 0, 0, 0);
		return;
	}
	case ST_MENU_WIN_SEL:
		ndrv_set_state(c, 0, ST_MENU_UNHILITE);
		ndrv_callout(c, ndrv_import(c, &hw->layout, I_HiliteMenu), 0, 0, 0, 0);
		return;
	case ST_MENU_FRONT: {
		int slot = find_slot_by_win(hw, result);
		if (slot >= 0)
			emit_op(hw, HOSTWIN_OP_CLOSE, hw->slots[slot].host_id, 0, 0, 0, 0);
		ndrv_set_state(c, 0, ST_MENU_UNHILITE);
		ndrv_callout(c, ndrv_import(c, &hw->layout, I_HiliteMenu), 0, 0, 0, 0);
		return;
	}
	case ST_MENU_UNHILITE:
		wait_next_event(hw, c);
		return;

	case ST_KEY_FRONT: {
		int slot = find_slot_by_win(hw, result);
		if (slot >= 0)
			emit_op(hw, HOSTWIN_OP_CLOSE, hw->slots[slot].host_id, 0, 0, 0, 0);
		wait_next_event(hw, c);
		return;
	}

	case ST_SYNC_CREATED:
		if (hw->cur_slot >= 0 && hw->cur_slot < HOSTWIN_MAX) {
			if (result) {
				hw->slots[hw->cur_slot].win = result;
				if (hw->cur_push_bounds) {
					int hx = 0, hy = 0, hww = 0, hwh = 0;
					hostwin_guest_to_host(&hw->geom, hw->cur_x, hw->cur_y, hw->cur_w, hw->cur_h,
							      &hx, &hy, &hww, &hwh);
					emit_op(hw, HOSTWIN_OP_SET_BOUNDS, hw->slots[hw->cur_slot].host_id,
						hx, hy, hww, hwh);
				}
			} else {
				hw->slots[hw->cur_slot].used = false;
			}
		}
		if (sync_step(hw, c))
			return;
		wait_next_event(hw, c);
		return;

	case ST_SYNC_DISPOSED:
	case ST_SYNC_TITLED:
	case ST_SYNC_MOVED:
	case ST_SYNC_SIZED:
		if (sync_step(hw, c))
			return;
		wait_next_event(hw, c);
		return;

	case ST_SYNC_SELECT:
		mem_w32(m, data + D_PSN, hw->our_psn[0]);
		mem_w32(m, data + D_PSN + 4, hw->our_psn[1]);
		ndrv_set_state(c, 0, ST_SYNC_FRONT_PROC);
		ndrv_callout(c, ndrv_import(c, &hw->layout, I_SetFrontProcess), data + D_PSN, 0, 0, 0);
		return;

	case ST_SYNC_FRONT_PROC:
		wait_next_event(hw, c);
		return;

	case ST_QUIT_DISPOSED:
		quit_step(hw, c);
		return;

	default:
		wait_next_event(hw, c);
		return;
	}
}
