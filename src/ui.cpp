#include "ui.h"

#include <float.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "imgui.h"
#include "version.h"

extern "C" {
#include "browser.h"
#include "font.h"
#include "icon.h"
#include "pad.h"
}

/* (SDL2's values) */
#define SDL_PIXELFORMAT_ARGB8888 0x16362004u    /* 0xAARRGGBB words, as icon_argb() gives them */
#define SDL_PIXELFORMAT_ABGR8888 0x16762004u    /* RGBA in memory, as Dear ImGui's textures */
#define SDL_TEXTUREACCESS_STATIC 0
#define SDL_BLENDMODE_BLEND 1
#define SDL_SCALEMODE_LINEAR 1

/* Mac OS 8's Platinum, and Bondi Blue, as Blue's site has them (site/style.css) */
#define PLATINUM IM_COL32(0xDD, 0xDD, 0xDD, 0xFF)
#define PLATINUM_LIGHT IM_COL32(0xEE, 0xEE, 0xEE, 0xFF)
#define PLATINUM_MID IM_COL32(0xBB, 0xBB, 0xBB, 0xFF)
#define PLATINUM_DARK IM_COL32(0x99, 0x99, 0x99, 0xFF)
#define PLATINUM_DARKER IM_COL32(0x77, 0x77, 0x77, 0xFF)
#define INK IM_COL32(0x11, 0x11, 0x11, 0xFF)
#define MUTED IM_COL32(0x4A, 0x4A, 0x4A, 0xFF)
#define ACCENT IM_COL32(0x00, 0x95, 0xB6, 0xFF)         /* Bondi Blue */
#define ACCENT_LIGHT IM_COL32(0xC4, 0xEC, 0xF4, 0xFF)
#define HIGHLIGHT IM_COL32(0x00, 0x56, 0x6A, 0xFF)
#define WHITE IM_COL32(0xFF, 0xFF, 0xFF, 0xFF)
#define BLACK IM_COL32(0x00, 0x00, 0x00, 0xFF)
#define SHADOW IM_COL32(0x00, 0x00, 0x00, 0x66)

#define FONT 12.0f                      /* Blue Platinum's native grid (see font.h) */
#define TITLE_BAR 20.0f                 /* a box's title bar */
#define BUTTON_PAD 14.0f                /* a button's text from its sides ... */
#define BUTTON_HEIGHT 20.0f             /* ... and its height */
static_assert(TITLE_BAR == BUTTON_HEIGHT, "a box's title bar is the height of Dear ImGui's menu bar, a frame");
#define BAR 15.0f                       /* a box's scroll bar: its width, and its arrows' height */
#define BAR_LINE 20.0f                  /* what an arrow scrolls: a button's height, about a line */
#define BUTTON_ROUNDING 4.0f
#define RING 4.0f                       /* the default button's ring, around it */
#define BOX 12.0f                       /* a checkbox */
#define ICON 32.0f                      /* Blue's icon in prompts, as a Mac OS alert's ... */
#define ICON_PIXELS 64u                 /* ... in pixels: twice that, for high-density displays */

enum page { DRIVES, STARTUP, DISPLAY, SOUND, INPUT, NETWORK, USB_SERIAL, MODEM, PAGE_COUNT };

struct ui {
	struct ui_renderer r;
	ImGuiContext *imgui;
	uint8_t *ttf;                   /* the font's file (the atlas reads it while it lives) */
	void *icon;                     /* Blue's icon (NULL: none) */
	bool icon_made;
	bool enter, enter_held;         /* Return was pressed (and is held): the default button's */
	bool broken;                    /* a texture couldn't be made: nothing is drawn */
	/* the game controllers' mappings, shown in the menu's place */
	bool mappings;
	char map_id[UI_PAD_ID];         /* ... the type's shown ("": all of them) */
	unsigned map_page;
	int capture;                    /* ... the control waiting for a key (-1: none) */
	uint8_t capture_mods;           /* ... the modifiers held meanwhile */
	bool edited;                    /* ... a change made, to be said (UI_PAD_EDIT) */
	struct ui_pad_edit edit;
	/* the launcher: its page, the New Disk box (the size chosen), and what was done in it (UI_LAUNCH) */
	page launch_page;
	bool advanced;                  /* ROM and NVRAM paths */
	bool usb_open;                  /* the menu's connections for this run */
	enum ui_action confirm;         /* UI_RESTART, UI_TURN_OFF or UI_LAUNCH (restart with settings) */
	bool settings_open;             /* ... or the menu's Settings, in a run */
	enum ui_action direct;          /* ... what it asks of the window itself (its scale, say), for ui_draw() to give */
	bool new_disk;
	unsigned new_size;              /* ... a preset's index, or LAUNCH_SIZES: the size typed */
	char new_other[16];             /* ... in gigabytes */
	bool new_standard;              /* ... HFS rather than HFS+ */
	bool resizing;                  /* the Resize Disk box is open: for drive resize_drive, the new size typed */
	unsigned resize_drive;
	char resize_text[16];
	bool launched;
	struct ui_launch_event launch;
	bool about;                     /* the About box is open */
	/* USB & Serial lists devices on entry; Modem's address as it's edited ... */
	bool devices_shown;
	char listen_text[UI_LAUNCH_LISTEN];
	char listen_seen[UI_LAUNCH_LISTEN];     /* ... and as the machine had it (the field follows it when it changes) */
	char serial_text[UI_LAUNCH_SERIAL_PATH];        /* the Mac's serial port */
	char serial_seen[UI_LAUNCH_SERIAL_PATH];
	/* ... and the box for a forwarded port: its kind, the two ports as they're typed, and who may connect */
	unsigned forward_kind;
	char forward_host[8], forward_guest[8];
	bool forward_any;
	/* the box that asks about a machine (a name, or whether to delete it): which, and its text */
	enum { DIALOG_NONE, DIALOG_NEW, DIALOG_DUPLICATE, DIALOG_RENAME, DIALOG_DELETE, DIALOG_FORWARD } dialog;
	char dialog_text[UI_MACHINE_NAME];
	bool dialog_focus;
	char file_text[UI_FILES][UI_LAUNCH_TEXT];       /* paths, as they're edited ... */
	char file_seen[UI_FILES][UI_LAUNCH_TEXT];       /* ... and as the machine had them (they follow it when it changes) */
	/* text fields (the clipboard they copy to and paste from) and the boxes Esc closes */
	char *clip;                     /* the clipboard's text, as Dear ImGui last had it */
	bool escape;                    /* Esc was pressed: it closes the box in front, unless a field takes it */
	bool modal;                     /* ... a box it closes is open (as of the last frame) */
	bool typing;                    /* ... a text field is being edited (likewise) */
	/* the file browser: the one shown last (a new one starts afresh), and what's typed to find a name */
	const struct browser *browser_seen;
	bool browser_scroll;            /* ... its selection is to be scrolled into view */
	char find[64];
	double find_time;
	bool new_folder;                /* ... its New Folder box is open (and the keyboard is to go to its field) */
	bool folder_focus;
	char folder_name[BROWSER_NAME];
	bool has_bounds;                /* the boxes drawn by the last ui_draw(), in window units */
	struct ui_rect bounds;
};

/* Return, for the default button of the box in front */
struct keys {
	bool pressed, held;
};

/* (asked for by ImDrawList callbacks; our renderer has no state to reset) */
static void reset_render_state(const ImDrawList *, const ImDrawCmd *)
{
}

/* Window pixels per unit */
static float density(void)
{
	float k = ImGui::GetIO().DisplayFramebufferScale.x;
	return k > 0 ? k : 1;
}

/* A position at the nearest pixel's edge, so that lines and text land on whole pixels */
static float snap(float v)
{
	return floorf(v * density() + 0.5f) / density();
}

static ImVec2 snap(const ImVec2 &p)
{
	return ImVec2(snap(p.x), snap(p.y));
}

/* A line's width: a unit, in whole pixels */
static float hair(void)
{
	float k = density();
	return (k >= 1 ? floorf(k) : 1) / k;
}

/* A colour, faded as what it's drawn for is (disabled) */
static ImU32 col(ImU32 c)
{
	return ImGui::GetColorU32(c);
}

static ImU32 mix(ImU32 a, ImU32 b, float t)
{
	ImVec4 x = ImGui::ColorConvertU32ToFloat4(a), y = ImGui::ColorConvertU32ToFloat4(b);
	return ImGui::ColorConvertFloat4ToU32(ImVec4(x.x + (y.x - x.x) * t, x.y + (y.y - x.y) * t, x.z + (y.z - x.z) * t,
						     x.w + (y.w - x.w) * t));
}

/* The vertices added since `from` shaded from `top` at y0 to `bottom` at y1 (their alpha kept) */
static void shade(ImDrawList *dl, int from, float y0, float y1, ImU32 top, ImU32 bottom)
{
	for (int k = from; k < dl->VtxBuffer.Size; k++) {
		ImDrawVert &v = dl->VtxBuffer[k];
		float t = y1 > y0 ? (v.pos.y - y0) / (y1 - y0) : 0;
		t = t < 0 ? 0 : t > 1 ? 1 : t;
		v.col = (mix(top, bottom, t) & ~IM_COL32_A_MASK) | (v.col & IM_COL32_A_MASK);
	}
}

/* A rectangle filled from `top` to `bottom` */
static void gradient(ImDrawList *dl, const ImVec2 &a, const ImVec2 &b, ImU32 top, ImU32 bottom, float rounding)
{
	int from = dl->VtxBuffer.Size;
	dl->AddRectFilled(a, b, col(WHITE), rounding);
	shade(dl, from, a.y, b.y, top, bottom);
}

/* Lines inside a rectangle's top and left edges (`light`) and its bottom and right ones (`dark`), short of `r` at the corners */
static void bevel(ImDrawList *dl, const ImVec2 &a, const ImVec2 &b, ImU32 light, ImU32 dark, float r)
{
	const float h = hair();
	dl->AddRectFilled(ImVec2(a.x + r, a.y), ImVec2(b.x - r, a.y + h), light);
	dl->AddRectFilled(ImVec2(a.x, a.y + r), ImVec2(a.x + h, b.y - r), light);
	dl->AddRectFilled(ImVec2(a.x + r, b.y - h), ImVec2(b.x - r, b.y), dark);
	dl->AddRectFilled(ImVec2(b.x - h, a.y + r), ImVec2(b.x, b.y - r), dark);
}

/* Dear ImGui's copy and paste, through the host's clipboard (or a text of our own, without one) */
static const char *get_clipboard(ImGuiContext *)
{
	struct ui *u = (struct ui *)ImGui::GetIO().UserData;
	if (u->r.GetClipboardText) {
		char *text = u->r.GetClipboardText();
		if (text) {
			free(u->clip);
			u->clip = strdup(text);
			if (u->r.Free)
				u->r.Free(text);
		}
	}
	return u->clip ? u->clip : "";
}

static void set_clipboard(ImGuiContext *, const char *text)
{
	struct ui *u = (struct ui *)ImGui::GetIO().UserData;
	free(u->clip);
	u->clip = strdup(text);
	if (u->r.SetClipboardText)
		u->r.SetClipboardText(text);
}

struct ui *ui_open(const struct ui_renderer *r)
{
	struct ui *u = (struct ui *)calloc(1, sizeof *u);
	if (!u)
		return nullptr;
	u->r = *r;
	u->capture = -1;
	IMGUI_CHECKVERSION();
	u->imgui = ImGui::CreateContext();
	ImGui::GetPlatformIO().DrawCallback_ResetRenderState = reset_render_state;
	ImGuiIO &io = ImGui::GetIO();
	io.IniFilename = nullptr;       /* (no imgui.ini wherever we were started) */
	io.LogFilename = nullptr;
	io.UserData = u;
	ImGui::GetPlatformIO().Platform_GetClipboardTextFn = get_clipboard;
	ImGui::GetPlatformIO().Platform_SetClipboardTextFn = set_clipboard;
	io.BackendPlatformName = "Blue";
	io.BackendRendererName = "Blue (SDL2 renderer)";
	io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset;
	io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
	/*
	 * Blue Platinum, with Dear ImGui's own font for what it hasn't, rasterized at
	 * the display's density: whole pixels to its grid's squares, and to
	 * its glyphs' advances, so that it's as sharp as Mac OS's
	 */
	size_t size = 0;
	u->ttf = font_ttf(&size);
	ImFontConfig platinum;
	platinum.FontDataOwnedByAtlas = false;
	platinum.ExtraSizeScale = font_em_scale;
	platinum.PixelSnapH = true;
	platinum.OversampleH = platinum.OversampleV = 1;
	ImFont *font = u->ttf ? io.Fonts->AddFontFromMemoryTTF(u->ttf, (int)size, 0, &platinum) : nullptr;
	ImFontConfig rest;
	rest.MergeMode = font != nullptr;
	io.Fonts->AddFontDefaultVector(&rest);

	ImGui::StyleColorsLight();
	ImGuiStyle &style = ImGui::GetStyle();
	style.FontSizeBase = FONT;
	style.WindowRounding = 0;
	style.WindowBorderSize = 1;
	style.PopupRounding = 0;
	style.PopupBorderSize = 1;
	style.FrameRounding = BUTTON_ROUNDING;
	style.WindowPadding = ImVec2(16, 12);
	style.FramePadding = ImVec2(BUTTON_PAD, (BUTTON_HEIGHT - FONT) / 2);
	style.ItemSpacing = ImVec2(8, 6);
	style.DisabledAlpha = 0.4f;     /* (black on Platinum: Mac OS's grey) */
	ImVec4 *c = style.Colors;
	c[ImGuiCol_Text] = ImGui::ColorConvertU32ToFloat4(INK);
	c[ImGuiCol_TextDisabled] = ImGui::ColorConvertU32ToFloat4(MUTED);
	c[ImGuiCol_WindowBg] = ImGui::ColorConvertU32ToFloat4(PLATINUM);
	c[ImGuiCol_PopupBg] = ImGui::ColorConvertU32ToFloat4(WHITE);
	c[ImGuiCol_Border] = ImGui::ColorConvertU32ToFloat4(BLACK);
	c[ImGuiCol_BorderShadow] = ImVec4(0, 0, 0, 0);
	c[ImGuiCol_CheckMark] = ImGui::ColorConvertU32ToFloat4(ACCENT);
	c[ImGuiCol_TextSelectedBg] = ImGui::ColorConvertU32ToFloat4(ACCENT_LIGHT);
	c[ImGuiCol_Separator] = ImGui::ColorConvertU32ToFloat4(PLATINUM_DARK);
	c[ImGuiCol_NavCursor] = ImVec4(0, 0, 0, 0);     /* (the widgets below draw their own, in Bondi Blue) */
	c[ImGuiCol_MenuBarBg] = ImVec4(0, 0, 0, 0);     /* (a box's, which is only its title bar's place: see begin_box()) */
	c[ImGuiCol_ScrollbarBg] = ImGui::ColorConvertU32ToFloat4(PLATINUM_LIGHT);
	c[ImGuiCol_ScrollbarGrab] = ImGui::ColorConvertU32ToFloat4(PLATINUM_DARK);
	c[ImGuiCol_ScrollbarGrabHovered] = ImGui::ColorConvertU32ToFloat4(PLATINUM_DARKER);
	c[ImGuiCol_ScrollbarGrabActive] = ImGui::ColorConvertU32ToFloat4(PLATINUM_DARKER);
	style.ScrollbarSize = 15;
	style.ScrollbarRounding = 0;
	return u;
}

void ui_close(struct ui *u)
{
	if (!u)
		return;
	ImGui::SetCurrentContext(u->imgui);
	for (ImTextureData *tex : ImGui::GetPlatformIO().Textures)
		if (tex->TexID != ImTextureID_Invalid)
			u->r.DestroyTexture((void *)(intptr_t)tex->TexID);
	ImGui::DestroyContext(u->imgui);
	if (u->icon)
		u->r.DestroyTexture(u->icon);
	free(u->ttf);
	free(u->clip);
	free(u);
}

void ui_mouse_move(struct ui *u, float x, float y)
{
	ImGui::SetCurrentContext(u->imgui);
	ImGui::GetIO().AddMousePosEvent(x, y);
}

void ui_mouse_button(struct ui *u, int button, bool down)
{
	ImGui::SetCurrentContext(u->imgui);
	if (button >= 0 && button < ImGuiMouseButton_COUNT)
		ImGui::GetIO().AddMouseButtonEvent(button, down);
}

void ui_mouse_wheel(struct ui *u, float dx, float dy)
{
	ImGui::SetCurrentContext(u->imgui);
	ImGui::GetIO().AddMouseWheelEvent(dx, dy);
}

/*
 * (Return is the default button's, not the focused one's: Space is that one's; while a text field is
 * being edited it's the field's, which it ends)
 */
void ui_key(struct ui *u, enum ui_key key, bool down)
{
	static const ImGuiKey keys[] = { ImGuiKey_Tab, ImGuiKey_LeftArrow, ImGuiKey_RightArrow, ImGuiKey_UpArrow,
					 ImGuiKey_DownArrow, ImGuiKey_Space, ImGuiKey_None, ImGuiKey_Escape,
					 ImGuiKey_Backspace, ImGuiKey_Delete, ImGuiKey_Home, ImGuiKey_End, ImGuiKey_PageUp,
					 ImGuiKey_PageDown, ImGuiKey_A, ImGuiKey_C, ImGuiKey_V, ImGuiKey_X };
	ImGui::SetCurrentContext(u->imgui);
	ImGuiIO &io = ImGui::GetIO();
	if (key == UI_KEY_ENTER) {
		if (io.WantTextInput) {
			io.AddKeyEvent(ImGuiKey_Enter, down);
		} else {
			u->enter |= down && !u->enter_held;
			u->enter_held = down;
		}
		if (!down) {                    /* (a press that went to a field is let go of whatever comes of it) */
			io.AddKeyEvent(ImGuiKey_Enter, false);
			u->enter_held = false;
		}
	} else if ((unsigned)key < sizeof keys / sizeof keys[0]) {
		if (key == UI_KEY_ESCAPE && down)
			u->escape = true;
		io.AddKeyEvent(keys[key], down);
	}
}

void ui_text(struct ui *u, const char *utf8)
{
	ImGui::SetCurrentContext(u->imgui);
	ImGui::GetIO().AddInputCharactersUTF8(utf8);
}

void ui_modifiers(struct ui *u, bool shift, bool ctrl, bool alt, bool super)
{
	ImGui::SetCurrentContext(u->imgui);
	ImGuiIO &io = ImGui::GetIO();
	io.AddKeyEvent(ImGuiMod_Shift, shift);
	io.AddKeyEvent(ImGuiMod_Ctrl, ctrl);
	io.AddKeyEvent(ImGuiMod_Alt, alt);
	io.AddKeyEvent(ImGuiMod_Super, super);
}

bool ui_wants_keys(const struct ui *u)
{
	return u->typing || u->modal || u->usb_open || u->settings_open || u->mappings || u->confirm != UI_NONE;
}

/* Dear ImGui's requests for its textures (the font's glyphs): made, added to, let go of */
static void update_texture(struct ui *u, ImTextureData *tex)
{
	void *t = (void *)(intptr_t)tex->TexID;
	if (tex->Status == ImTextureStatus_WantCreate) {
		t = u->r.CreateTexture(u->r.renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, tex->Width,
				       tex->Height);
		if (!t) {
			u->broken = true;
			return;
		}
		u->r.UpdateTexture(t, nullptr, tex->GetPixels(), tex->GetPitch());
		u->r.SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
		if (u->r.SetTextureScaleMode)
			u->r.SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);
		tex->SetTexID((ImTextureID)(intptr_t)t);
		tex->SetStatus(ImTextureStatus_OK);
	} else if (tex->Status == ImTextureStatus_WantUpdates) {
		for (const ImTextureRect &r : tex->Updates) {
			struct ui_rect rect = { r.x, r.y, r.w, r.h };
			u->r.UpdateTexture(t, &rect, tex->GetPixelsAt(r.x, r.y), tex->GetPitch());
		}
		tex->SetStatus(ImTextureStatus_OK);
	} else if (tex->Status == ImTextureStatus_WantDestroy) {
		if (t)
			u->r.DestroyTexture(t);
		tex->SetTexID(ImTextureID_Invalid);
		tex->SetStatus(ImTextureStatus_Destroyed);
	}
}

/* Blue's icon, for prompts: made the first time (ICON_PIXELS square, each pixel the average of those it covers) */
static void *icon(struct ui *u)
{
	if (u->icon_made)
		return u->icon;
	u->icon_made = true;
	const unsigned n = ICON_SIZE / ICON_PIXELS;
	uint32_t *big = (uint32_t *)malloc(ICON_SIZE * ICON_SIZE * sizeof *big);
	uint32_t *small = (uint32_t *)malloc(ICON_PIXELS * ICON_PIXELS * sizeof *small);
	if (big && small && icon_argb(big)) {
		for (unsigned y = 0; y < ICON_PIXELS; y++) {
			for (unsigned x = 0; x < ICON_PIXELS; x++) {
				uint32_t sum[4] = { 0, 0, 0, 0 };          /* (colours weighted by their alpha) */
				for (unsigned dy = 0; dy < n; dy++) {
					for (unsigned dx = 0; dx < n; dx++) {
						uint32_t p = big[(y * n + dy) * ICON_SIZE + x * n + dx], a = p >> 24;
						sum[0] += a;
						for (unsigned c = 1; c < 4; c++)
							sum[c] += (p >> (24 - 8 * c) & 0xFF) * a;
					}
				}
				uint32_t px = (sum[0] + n * n / 2) / (n * n) << 24;
				for (unsigned c = 1; c < 4 && sum[0]; c++)
					px |= (sum[c] + sum[0] / 2) / sum[0] << (24 - 8 * c);
				small[y * ICON_PIXELS + x] = px;
			}
		}
		u->icon = u->r.CreateTexture(u->r.renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC,
					     ICON_PIXELS, ICON_PIXELS);
		if (u->icon) {
			u->r.UpdateTexture(u->icon, nullptr, small, ICON_PIXELS * sizeof *small);
			u->r.SetTextureBlendMode(u->icon, SDL_BLENDMODE_BLEND);
			if (u->r.SetTextureScaleMode)
				u->r.SetTextureScaleMode(u->icon, SDL_SCALEMODE_LINEAR);
		}
	}
	free(big);
	free(small);
	return u->icon;
}

/*
 * The draw lists, as triangles in the window's units: the renderer is
 * scaled to pixels meanwhile (and so are the clip rectangles).
 */
static void render(struct ui *u, ImDrawData *dd)
{
	if (dd->Textures)
		for (ImTextureData *tex : *dd->Textures)
			if (tex->Status != ImTextureStatus_OK)
				update_texture(u, tex);
	if (u->broken)
		return;
	u->r.RenderSetScale(u->r.renderer, dd->FramebufferScale.x, dd->FramebufferScale.y);
	for (const ImDrawList *list : dd->CmdLists) {
		const ImDrawVert *vtx = list->VtxBuffer.Data;
		const ImDrawIdx *idx = list->IdxBuffer.Data;
		for (const ImDrawCmd &cmd : list->CmdBuffer) {
			if (cmd.UserCallback) {
				if (cmd.UserCallback != ImGui::GetPlatformIO().DrawCallback_ResetRenderState)
					cmd.UserCallback(list, &cmd);
				continue;
			}
			float x0 = cmd.ClipRect.x - dd->DisplayPos.x, y0 = cmd.ClipRect.y - dd->DisplayPos.y;
			float x1 = cmd.ClipRect.z - dd->DisplayPos.x, y1 = cmd.ClipRect.w - dd->DisplayPos.y;
			x0 = x0 > 0 ? x0 : 0;
			y0 = y0 > 0 ? y0 : 0;
			x1 = x1 < dd->DisplaySize.x ? x1 : dd->DisplaySize.x;
			y1 = y1 < dd->DisplaySize.y ? y1 : dd->DisplaySize.y;
			if (x1 <= x0 || y1 <= y0)
				continue;
			struct ui_rect clip = { (int)x0, (int)y0, (int)(x1 - x0), (int)(y1 - y0) };
			u->r.RenderSetClipRect(u->r.renderer, &clip);
			const ImDrawVert *v = vtx + cmd.VtxOffset;
			/* (colors are RGBA bytes, as SDL_Color) */
			u->r.RenderGeometryRaw(u->r.renderer, (void *)(intptr_t)cmd.GetTexID(), &v->pos.x, (int)sizeof *v,
					       &v->col, (int)sizeof *v, &v->uv.x, (int)sizeof *v,
					       list->VtxBuffer.Size - (int)cmd.VtxOffset, idx + cmd.IdxOffset,
					       (int)cmd.ElemCount, (int)sizeof *idx);
		}
	}
	u->r.RenderSetClipRect(u->r.renderer, nullptr);
	u->r.RenderSetScale(u->r.renderer, 1, 1);
}

#define LINE_GAP 3.0f                   /* between lines of text (Mac OS's Chicago 12 had 15 or 16 to a line) */

/*
 * Text wrapped to `width`, breaking lines only at spaces: Dear ImGui's own
 * wrapping also breaks after punctuation, quotes among it, which could leave
 * an opening quote at the end of a line, apart from the word it opens. (A
 * word wider than `width` is wrapped as Dear ImGui wraps it.)
 */
static void text_wrapped(const char *text, float width)
{
	char buf[2048];
	size_t n = strlen(text);
	if (n < sizeof buf) {
		memcpy(buf, text, n + 1);
		for (char *line = buf, *p = buf; *p;) {         /* (p: after a word, or at the start) */
			char *next = p;
			while (*next == ' ')
				next++;
			while (*next && *next != ' ' && *next != '\n')
				next++;
			if (p != line && *p == ' ' && ImGui::CalcTextSize(line, next).x > width) {
				*p = '\n';
				line = ++p;
			} else if (*next == '\n') {
				line = p = next + 1;
			} else {
				p = next;
			}
		}
		text = buf;
	}
	ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width + 1);
	ImGui::BeginGroup();
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, LINE_GAP));
	for (const char *line = text;;) {               /* (a line at a time, LINE_GAP apart) */
		const char *end = strchr(line, '\n');
		ImGui::TextUnformatted(line, end ? end : line + strlen(line));
		if (!end)
			break;
		line = end + 1;
	}
	ImGui::PopStyleVar();
	ImGui::EndGroup();
	ImGui::PopTextWrapPos();
}

/* ---- Platinum: boxes and their controls -------------------------------------------- */

/* (whole units, so that its edges land on whole pixels: see snap()) */
static void whole_size(ImGuiSizeCallbackData *data)
{
	data->DesiredSize = ImVec2(ceilf(data->DesiredSize.x), ceilf(data->DesiredSize.y));
}

/* The thickness of a box's frame: its black line, and the bevel inside it */
static float box_frame(void)
{
	return ImGui::GetStyle().WindowBorderSize + hair();
}

static ImVec2 box_at;                   /* where the box being drawn is (its lists, which are windows in it, aren't there) */
static bool frame_has_bounds;
static float frame_x0, frame_y0, frame_x1, frame_y1;

/*
 * A box in the middle of the window, as a Mac OS 8 dialog: Platinum,
 * bevelled inside a black frame, with a shadow, and its title centred in
 * a striped title bar. Its contents follow, below the bar.
 *
 * A box that's taller than the window scrolls (with the wheel, the keyboard, and a scroll bar at its
 * right edge: see scroll_bar()), under its title bar and short of its frame. The title bar is
 * painted here, as a menu bar's place is kept (empty, a frame tall as the bar is), so that Dear ImGui
 * knows that's not part of what scrolls: where the contents are cut, and what keyboard navigation
 * scrolls to.
 */
static void begin_box(const char *name, const char *title, ImGuiWindowFlags extra = 0)
{
	const ImGuiViewport *vp = ImGui::GetMainViewport();
	ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
	ImGui::SetNextWindowSizeConstraints(ImVec2(0, 0), ImVec2(FLT_MAX, FLT_MAX), whole_size);
	ImGui::Begin(name, nullptr,
		     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove |
			     ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
			     ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_MenuBar | extra);
	ImDrawList *dl = ImGui::GetWindowDrawList();
	const ImVec2 a = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
	const ImVec2 b(a.x + size.x, a.y + size.y);
	const float h = hair();
	box_at = a;
	if (!frame_has_bounds) {
		frame_x0 = a.x;
		frame_y0 = a.y;
		frame_x1 = b.x + 2;
		frame_y1 = b.y + 2;
		frame_has_bounds = true;
	} else {
		if (a.x < frame_x0) frame_x0 = a.x;
		if (a.y < frame_y0) frame_y0 = a.y;
		if (b.x + 2 > frame_x1) frame_x1 = b.x + 2;
		if (b.y + 2 > frame_y1) frame_y1 = b.y + 2;
	}
	dl->PushClipRect(ImVec2(a.x - 4, a.y - 4), ImVec2(b.x + 4, b.y + 4), false);
	dl->AddRectFilled(ImVec2(a.x + 2, b.y), ImVec2(b.x + 2, b.y + 2), SHADOW);
	dl->AddRectFilled(ImVec2(b.x, a.y + 2), ImVec2(b.x + 2, b.y), SHADOW);
	bevel(dl, ImVec2(a.x + h, a.y + h), ImVec2(b.x - h, b.y - h), WHITE, PLATINUM_DARK, 0);

	/* the title bar's stripes (6 light lines, 5 dark ones), with the title over them */
	const float top = a.y + floorf((TITLE_BAR - 11) / 2);
	for (int k = 0; k < 11; k++)
		dl->AddRectFilled(ImVec2(a.x + 8, top + k), ImVec2(b.x - 8, top + k + h), k & 1 ? PLATINUM_DARK : WHITE);
	const ImVec2 t = ImGui::CalcTextSize(title);
	const float x = snap(a.x + (size.x - t.x) / 2);
	dl->AddRectFilled(ImVec2(x - 8, top), ImVec2(x + t.x + 8, top + 11), PLATINUM);
	dl->AddText(ImVec2(x, snap(a.y + (TITLE_BAR - ImGui::GetFontSize()) / 2)), INK, title);
	dl->PopClipRect();
	ImGui::PushClipRect(ImVec2(a.x, a.y + TITLE_BAR), ImVec2(b.x, b.y - box_frame()), true);
	ImGui::SetCursorPosY(TITLE_BAR + 6);
}

/* A position at the nearest whole unit: its rows and columns are of whole units, as Mac OS 8's pixels were */
static float whole(float v)
{
	return floorf(v + 0.5f);
}

/* A scroll bar's arrow in `a`..`b`, pointing up or down, bevelled as a button is (dark while it's pressed) */
static void bar_arrow(ImDrawList *dl, const ImVec2 &a, const ImVec2 &b, bool up, bool pressed)
{
	if (pressed) {
		dl->AddRectFilled(a, b, col(PLATINUM_DARK));
		bevel(dl, a, b, col(PLATINUM_DARKER), col(PLATINUM_MID), 0);
	} else {
		gradient(dl, a, b, IM_COL32(0xF6, 0xF6, 0xF6, 0xFF), IM_COL32(0xD2, 0xD2, 0xD2, 0xFF), 0);
		bevel(dl, a, b, col(WHITE), col(PLATINUM_DARK), 0);
	}
	const float x = whole((a.x + b.x) / 2), y = whole((a.y + b.y) / 2) - 2;
	for (int k = 0; k < 4; k++)             /* (a triangle, a pixel wider each side with each row) */
		dl->AddRectFilled(ImVec2(x - 1 - k, y + (up ? k : 3 - k)), ImVec2(x + 1 + k, y + (up ? k : 3 - k) + 1), col(INK));
}

enum bar_part { BAR_NONE, BAR_UP, BAR_DOWN, BAR_PAGE_UP, BAR_PAGE_DOWN, BAR_THUMB };

/*
 * A box's scroll bar, as Mac OS 8's: an arrow at each end of a trough, and in it the thumb, which shows where
 * the box is in its contents and how much of them it shows. It's down the box's right edge, in the margin
 * (nothing else is there) and over the frame's inside, from the title bar to the frame: drawn only when
 * there's more than the box shows (end_box()). Dear ImGui's own has no arrows, and nothing of Platinum's
 * look, so this is drawn here, and used here: an arrow scrolls a line (and again, while it's held), the
 * trough a page (until the thumb's where it was pressed), and the thumb follows the pointer. `live`: the
 * box can be used (it isn't under another), not just seen.
 *
 * What's chosen is Dear ImGui's scroll, which it applies with the next frame. The wheel and the keyboard
 * scroll as they do anywhere.
 */
static void scroll_bar(bool live)
{
	const float h = hair(), border = ImGui::GetStyle().WindowBorderSize;
	const ImVec2 a = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
	const ImVec2 b(a.x + size.x, a.y + size.y);
	const float x1 = b.x - border, x0 = x1 - BAR, y0 = a.y + TITLE_BAR, y1 = b.y - border;
	const float trough = (y1 - y0) - 2 * BAR + 2 * h;       /* (the arrows' lines are its) */
	const float max = ImGui::GetScrollMaxY(), view = y1 - y0;
	if (trough < 8)
		return;
	float length = whole(trough * view / (view + max));
	length = length > trough ? trough : length < BAR ? (BAR < trough ? BAR : trough) : length;
	const float travel = trough - length, first = y0 + BAR - h;      /* (the thumb's: its range, and its top at the start) */

	const ImGuiIO &io = ImGui::GetIO();
	ImGuiStorage *state = ImGui::GetStateStorage();
	const ImGuiID id = ImGui::GetID("##scroll"), id_grab = ImGui::GetID("##grab");
	const ImVec2 m = io.MousePos;
	float scroll = ImGui::GetScrollY();
	scroll = scroll < 0 ? 0 : scroll > max ? max : scroll;
	const float top = whole(first + (max > 0 ? travel * scroll / max : 0));
	const bool on_bar = m.x >= x0 && m.x < x1 && m.y >= y0 && m.y < y1;
	const bool on_up = on_bar && m.y < y0 + BAR, on_down = on_bar && m.y >= y1 - BAR;

	int part = state->GetInt(id, BAR_NONE);
	if (!io.MouseDown[0] || !live)
		part = BAR_NONE;
	if (part == BAR_NONE && live && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && ImGui::IsWindowHovered() &&
	    on_bar) {
		part = on_up ? BAR_UP : on_down ? BAR_DOWN : m.y < top ? BAR_PAGE_UP : m.y >= top + length ? BAR_PAGE_DOWN :
									   BAR_THUMB;
		state->SetFloat(id_grab, m.y - top);
	}
	const bool step = ImGui::IsMouseClicked(ImGuiMouseButton_Left, true);
	const float page = view - BAR_LINE;
	float to = scroll;
	if (part == BAR_UP && step && on_up)
		to -= BAR_LINE;
	else if (part == BAR_DOWN && step && on_down)
		to += BAR_LINE;
	else if (part == BAR_PAGE_UP && step && m.y < top)
		to -= page;
	else if (part == BAR_PAGE_DOWN && step && m.y >= top + length)
		to += page;
	else if (part == BAR_THUMB && travel > 0)
		to = (m.y - state->GetFloat(id_grab, 0) - first) / travel * max;
	to = to < 0 ? 0 : to > max ? max : to;
	if (to != scroll) {
		ImGui::SetScrollY(to);
		scroll = to;
	}
	state->SetInt(id, part);

	ImDrawList *dl = ImGui::GetWindowDrawList();
	const float t0 = whole(first + (max > 0 ? travel * scroll / max : 0)), t1 = t0 + length;
	dl->PushClipRect(a, b, false);
	if (!live)
		ImGui::BeginDisabled();
	dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), col(BLACK));          /* (its lines: the faces are inside them) */
	dl->AddRectFilled(ImVec2(x0 + h, y0 + BAR), ImVec2(x1, y1 - BAR), col(PLATINUM_MID));
	dl->AddRectFilled(ImVec2(x0 + h, y0 + BAR), ImVec2(x0 + 2 * h, y1 - BAR), col(PLATINUM_DARK));
	bar_arrow(dl, ImVec2(x0 + h, y0 + h), ImVec2(x1, y0 + BAR - h), true, part == BAR_UP && on_up);
	bar_arrow(dl, ImVec2(x0 + h, y1 - BAR + h), ImVec2(x1, y1), false, part == BAR_DOWN && on_down);
	const ImVec2 ta(x0 + h, t0 + h), tb(x1, t1 - h);
	dl->AddRectFilled(ImVec2(x0, t0), ImVec2(x1, t1), col(BLACK));
	if (part == BAR_THUMB) {
		dl->AddRectFilled(ta, tb, col(PLATINUM_DARK));
		bevel(dl, ta, tb, col(PLATINUM_DARKER), col(PLATINUM_MID), 0);
	} else {
		gradient(dl, ta, tb, IM_COL32(0xF6, 0xF6, 0xF6, 0xFF), IM_COL32(0xD2, 0xD2, 0xD2, 0xFF), 0);
		bevel(dl, ta, tb, col(WHITE), col(PLATINUM_DARK), 0);
	}
	if (length >= 32) {             /* the grip: three ridges, each a dark line and a light one, in the middle */
		const float gx = whole((ta.x + tb.x) / 2), gy = whole((t0 + t1) / 2) - 5;
		for (int k = 0; k < 3; k++) {
			dl->AddRectFilled(ImVec2(gx - 4, gy + 4 * k), ImVec2(gx + 4, gy + 4 * k + 1), col(PLATINUM_DARKER));
			dl->AddRectFilled(ImVec2(gx - 4, gy + 4 * k + 1), ImVec2(gx + 4, gy + 4 * k + 2), col(WHITE));
		}
	}
	if (!live)
		ImGui::EndDisabled();
	dl->PopClipRect();
}

/* The end of a box (`live`: it's the front one, so its scroll bar, if it has one, can be used) */
static void end_box(bool live = true)
{
	ImGui::PopClipRect();
	if (ImGui::GetScrollMaxY() > 0)
		scroll_bar(live);
	ImGui::End();
}

/*
 * Draws into the whole box or list (a default button's ring and focus rings go outside its contents), but not over a
 * box's title bar and frame, which what's scrolled is cut short of
 */
static ImDrawList *box_draw_list(void)
{
	ImDrawList *dl = ImGui::GetWindowDrawList();
	const ImVec2 a = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
	const bool box = a.x == box_at.x && a.y == box_at.y;
	dl->PushClipRect(ImVec2(a.x, a.y + (box ? TITLE_BAR : 0)), ImVec2(a.x + size.x, a.y + size.y - (box ? box_frame() : 0)),
			 !box);
	return dl;
}

/* The keyboard's focus (Tab, the arrows; Space presses), as Mac OS 8 draws it: a ring in the highlight colour */
static void focus_ring(ImDrawList *dl, const ImVec2 &a, const ImVec2 &b, float out, float rounding)
{
	if (ImGui::IsItemFocused() && ImGui::GetIO().NavVisible)
		dl->AddRect(ImVec2(a.x - out, a.y - out), ImVec2(b.x + out, b.y + out), col(ACCENT), rounding + out, 2);
}

/* A Mac OS 8 line between parts of a box: etched, a dark line over a light one */
static void separator(void)
{
	ImGui::Dummy(ImVec2(0, 1));
	ImDrawList *dl = ImGui::GetWindowDrawList();
	const float h = hair(), y = snap(ImGui::GetCursorScreenPos().y);
	const float x0 = ImGui::GetWindowPos().x + ImGui::GetStyle().WindowPadding.x;
	const float x1 = ImGui::GetWindowPos().x + ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x;
	dl->AddRectFilled(ImVec2(x0, y), ImVec2(x1, y + h), PLATINUM_DARK);
	dl->AddRectFilled(ImVec2(x0, y + h), ImVec2(x1, y + 2 * h), WHITE);
	ImGui::Dummy(ImVec2(0, 2 * h + 1));
}

/*
 * A push button (`width` 0: as wide as its label needs): bevelled, black
 * framed and rounded, dark while pressed. The default one has Mac OS's
 * thick ring around it, and Return presses it (`keys`).
 */
static bool button(const char *label, float width, const struct keys *keys = nullptr)
{
	const ImVec2 t = ImGui::CalcTextSize(label);
	const ImVec2 size(snap(width > 0 ? width : t.x + 2 * BUTTON_PAD), BUTTON_HEIGHT);
	const ImVec2 a = snap(ImGui::GetCursorScreenPos()), b(a.x + size.x, a.y + size.y);
	bool pressed = ImGui::InvisibleButton(label, size, ImGuiButtonFlags_EnableNav);
	bool down = ImGui::IsItemActive() && ImGui::IsItemHovered(), hovered = ImGui::IsItemHovered();
	if (keys) {
		pressed |= keys->pressed;
		down |= keys->held;
	}
	ImDrawList *dl = box_draw_list();
	const float h = hair(), r = BUTTON_ROUNDING;
	if (keys) {
		dl->AddRectFilled(ImVec2(a.x - RING, a.y - RING), ImVec2(b.x + RING, b.y + RING), col(BLACK), r + RING);
		gradient(dl, ImVec2(a.x - RING + h, a.y - RING + h), ImVec2(b.x + RING - h, b.y + RING - h), PLATINUM_MID,
			 PLATINUM_DARK, r + RING - h);
		dl->AddRectFilled(ImVec2(a.x - h, a.y - h), ImVec2(b.x + h, b.y + h), col(WHITE), r + h);
	}
	dl->AddRectFilled(a, b, col(BLACK), r);
	const ImVec2 ia(a.x + h, a.y + h), ib(b.x - h, b.y - h);
	if (down) {
		dl->AddRectFilled(ia, ib, col(IM_COL32(0x6B, 0x6B, 0x6B, 0xFF)), r - h);
		bevel(dl, ia, ib, col(IM_COL32(0x3A, 0x3A, 0x3A, 0xFF)), col(PLATINUM_DARKER), r - h);
	} else {
		gradient(dl, ia, ib, hovered ? WHITE : IM_COL32(0xF6, 0xF6, 0xF6, 0xFF),
			 hovered ? IM_COL32(0xDC, 0xDC, 0xDC, 0xFF) : IM_COL32(0xD2, 0xD2, 0xD2, 0xFF), r - h);
		bevel(dl, ia, ib, col(WHITE), col(PLATINUM_DARK), r - h);
	}
	dl->AddText(snap(ImVec2(a.x + (size.x - t.x) / 2, a.y + (size.y - ImGui::GetFontSize()) / 2)),
		    col(down ? WHITE : INK), label);
	focus_ring(dl, a, b, keys ? RING + 2 : 2, r);
	dl->PopClipRect();
	return pressed;
}

/* The square of a checkbox at `a` (BOX across), ticked in Bondi Blue, its check overhanging it */
static void check_square(ImDrawList *dl, const ImVec2 &a, bool on, bool down, bool hovered)
{
	const float h = hair();
	const ImVec2 b(a.x + BOX, a.y + BOX);
	dl->AddRectFilled(a, b, col(BLACK));
	const ImVec2 ia(a.x + h, a.y + h), ib(b.x - h, b.y - h);
	if (down) {
		dl->AddRectFilled(ia, ib, col(PLATINUM_DARK));
		bevel(dl, ia, ib, col(PLATINUM_DARKER), col(PLATINUM_MID), 0);
	} else {
		gradient(dl, ia, ib, hovered ? WHITE : PLATINUM_LIGHT, hovered ? PLATINUM_LIGHT : PLATINUM, 0);
		bevel(dl, ia, ib, col(WHITE), col(PLATINUM_DARK), 0);
	}
	if (on) {
		const float k = BOX / 12;
		const ImVec2 p[] = { ImVec2(a.x + 3 * k, a.y + 6 * k), ImVec2(a.x + 5.5f * k, a.y + 9 * k),
				     ImVec2(a.x + 13.5f * k, a.y - 1.5f * k) };
		dl->AddPolyline(p, 3, col(HIGHLIGHT), 3.6f * k);
		dl->AddPolyline(p, 3, col(ACCENT), 2 * k);
	}
}

/* A checkbox, as Mac OS 8's (its check overhanging the box), checked in Bondi Blue */
static bool checkbox(const char *label, bool *on)
{
	const float font = ImGui::GetFontSize(), height = font + 6;
	const ImVec2 t = ImGui::CalcTextSize(label), at = ImGui::GetCursorScreenPos();
	bool pressed = ImGui::InvisibleButton(label, ImVec2(BOX + 7 + t.x, height), ImGuiButtonFlags_EnableNav);
	if (pressed)
		*on = !*on;
	bool down = ImGui::IsItemActive() && ImGui::IsItemHovered(), hovered = ImGui::IsItemHovered();
	ImDrawList *dl = box_draw_list();
	const ImVec2 a = snap(ImVec2(at.x, at.y + (height - BOX) / 2)), b(a.x + BOX, a.y + BOX);
	check_square(dl, a, *on, down, hovered);
	dl->AddText(snap(ImVec2(b.x + 7, at.y + (height - font) / 2)), col(INK), label);
	focus_ring(dl, a, b, 2, 1);
	dl->PopClipRect();
	return pressed;
}

/* A radio button, as Mac OS 8's (round, shaded, a dot when it's the one on), its dot in Bondi Blue */
static bool radio(const char *id, const char *label, bool on)
{
	const float font = ImGui::GetFontSize(), height = font + 6;
	const ImVec2 t = ImGui::CalcTextSize(label), at = ImGui::GetCursorScreenPos();
	bool pressed = ImGui::InvisibleButton(id, ImVec2(BOX + 6 + t.x, height), ImGuiButtonFlags_EnableNav);
	bool down = ImGui::IsItemActive() && ImGui::IsItemHovered(), hovered = ImGui::IsItemHovered();
	ImDrawList *dl = box_draw_list();
	const float h = hair(), r = BOX / 2;
	const ImVec2 c = snap(ImVec2(at.x + r, at.y + height / 2));
	dl->AddCircleFilled(c, r, col(BLACK));
	int from = dl->VtxBuffer.Size;
	dl->AddCircleFilled(c, r - h, col(WHITE));
	if (down)
		shade(dl, from, c.y - r, c.y + r, PLATINUM_DARKER, PLATINUM_MID);
	else
		shade(dl, from, c.y - r, c.y + r, hovered ? WHITE : PLATINUM_LIGHT, hovered ? PLATINUM : PLATINUM_MID);
	if (on) {
		dl->AddCircleFilled(c, r / 2, col(HIGHLIGHT));
		dl->AddCircleFilled(c, r / 2 - h, col(ACCENT));
	}
	dl->AddText(snap(ImVec2(at.x + BOX + 6, at.y + (height - font) / 2)), col(INK), label);
	if (ImGui::IsItemFocused() && ImGui::GetIO().NavVisible)
		dl->AddCircle(c, r + 2, col(ACCENT), 0, 2);
	dl->PopClipRect();
	return pressed;
}

static bool tips_off;                   /* a box that's under another is being drawn: it's tips would show through */

/* What an item does, in a tooltip while the pointer rests on it (Mac OS 8's Balloon Help, plainer) */
static void tip(const char *text)
{
	if (tips_off || !ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled))
		return;
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8, 5));
	ImGui::BeginTooltip();
	ImDrawList *dl = ImGui::GetWindowDrawList();
	const ImVec2 a = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
	dl->PushClipRect(a, ImVec2(a.x + size.x + 2, a.y + size.y + 2), false);
	dl->AddRectFilled(ImVec2(a.x + 2, a.y + size.y), ImVec2(a.x + size.x + 2, a.y + size.y + 2), SHADOW);
	dl->AddRectFilled(ImVec2(a.x + size.x, a.y + 2), ImVec2(a.x + size.x + 2, a.y + size.y), SHADOW);
	dl->PopClipRect();
	text_wrapped(text, 300);
	ImGui::EndTooltip();
	ImGui::PopStyleVar();
}

/* Text beside buttons, in the middle of their height */
static void beside_buttons(void)
{
	ImGui::SameLine();
	ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (BUTTON_HEIGHT - ImGui::GetFontSize()) / 2);
}

/* ---- the menu and prompts ---------------------------------------------------------- */

#define ELLIPSIS "\xE2\x80\xA6"
#define MENU_BUTTON 144.0f
/* A label and a drop-down list: the line chosen now, or -1 */
static int dropdown(const char *label, const char *id, int selected, const char *const *names, int count, const char *why,
		    float label_width = 0)
{
	ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6, 3));
	ImGui::AlignTextToFramePadding();
	const float x = ImGui::GetCursorPosX();
	ImGui::TextUnformatted(label);
	ImGui::SameLine(label_width ? x + label_width : 0, 12);
	const float spacing = ImGui::GetStyle().ItemSpacing.y;
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8, 6));
	ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0);
	ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1);
	ImGui::PushStyleColor(ImGuiCol_FrameBg, WHITE);
	ImGui::PushStyleColor(ImGuiCol_Button, PLATINUM);
	ImGui::PushStyleColor(ImGuiCol_Header, ACCENT_LIGHT);
	ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ACCENT_LIGHT);
	ImGui::SetNextItemWidth(289);
	bool changed = ImGui::Combo(id, &selected, names, count, 10);
	ImGui::SetCursorPosY(ImGui::GetCursorPosY() + spacing - ImGui::GetStyle().ItemSpacing.y);
	ImGui::PopStyleColor(4);
	ImGui::PopStyleVar(4);
	tip(why);
	return changed ? selected : -1;
}

static int cpu_throttle(unsigned mhz, const char *why, float label_width = 0)
{
	const char *names[CPU_PRESETS];
	for (int k = 0; k < CPU_PRESETS; k++)
		names[k] = cpu_presets[k].label;
	return dropdown("CPU Throttle:", "##cpu-throttle", cpu_preset_index(mhz), names, CPU_PRESETS, why, label_width);
}
#define MENU_WIDTH (3 * MENU_BUTTON + 16)

static const char *fit(char *out, size_t size, const char *text, float width, size_t tail);

/* Keep long filenames and device names from pushing the controls off screen. */
static void menu_line(const char *text, float width)
{
	char shown[512];
	ImGui::TextUnformatted(fit(shown, sizeof shown, text, width, 6));
	if (ImGui::IsItemHovered())
		tip(text);
}

/*
 * The drives with removable media: what's in each, with an Eject button
 * (disabled while Mac OS uses the disc: it's the one to eject it then) and
 * an Insert... button (the host's file chooser: the image chosen goes in
 * that drive, as if dropped on the window).
 */
static enum ui_action drives_menu(const struct ui_drives *dr)
{
	enum ui_action action = UI_NONE;
	bool in_use = false;
	separator();
	for (unsigned k = 0; k < dr->count && k < UI_DRIVES; k++) {
		const struct ui_drive *d = &dr->drive[k];
		ImGui::PushID((int)k);
		ImGui::BeginDisabled(!d->in[0] || d->in_use);
		if (button("Eject", 64))
			action = (enum ui_action)(UI_EJECT + k);
		ImGui::EndDisabled();
		ImGui::SameLine();
		if (button("Insert" ELLIPSIS, 0))
			action = (enum ui_action)(UI_INSERT + k);
		beside_buttons();
		char line[512];
		snprintf(line, sizeof line, "%s: %s%s", d->name, d->in[0] ? d->in : "empty", d->locked ? " (locked)" : "");
		menu_line(line, MENU_WIDTH - 170);
		ImGui::PopID();
		in_use |= d->in_use;
	}
	if (in_use)
		ImGui::TextDisabled("(Mac OS is using a disc: drag it to the Trash there to eject it)");
	if (dr->next[0]) {
		ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + MENU_WIDTH);
		ImGui::TextDisabled("Next floppies, as Mac OS ejects: %s", dr->next);
		ImGui::PopTextWrapPos();
	}
	if (dr->count)
		ImGui::TextDisabled("(or drop an image on the window to put it in)");
	if (dr->share[0]) {
		ImGui::BeginDisabled(dr->share_why_not[0] != '\0');
		if (button("Refresh Folder", MENU_BUTTON))
			action = UI_SHARE_REFRESH;
		ImGui::EndDisabled();
		tip(dr->share_why_not[0] ? dr->share_why_not :
					   "Mac OS puts the shared folder's disk away, what it changed goes to the folder "
					   "on your computer, and the disk comes back with what's in the folder now");
		beside_buttons();
		if (dr->share_changed) {
			ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(HIGHLIGHT), "Changed:");
			ImGui::SameLine();
		}
		menu_line(dr->share, dr->share_changed ? 214 : 280);
	}
	return action;
}

/* USB: the Mac's two ports, and the host's devices that can go into them */
static enum ui_action usb_menu(const struct ui_usb *u)
{
	enum ui_action action = UI_NONE;
	separator();
	for (unsigned k = 0; k < UI_USB_PORTS; k++) {
		ImGui::PushID((int)k + 100);
		ImGui::BeginDisabled(!u->port[k][0]);
		if (button("Disconnect", 0))
			action = (enum ui_action)(UI_USB_DISCONNECT + k);
		ImGui::EndDisabled();
		tip("Unplugs it from the Mac (put away any disk of it in Mac OS first): it goes back to your computer");
		beside_buttons();
		char line[160];
		snprintf(line, sizeof line, "USB port %u: %s", k + 1, u->port[k][0] ? u->port[k] : "empty");
		menu_line(line, 350);
		ImGui::PopID();
	}
	if (u->why_none[0]) {
		ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 480);
		ImGui::TextDisabled("%s", u->why_none);
		ImGui::PopTextWrapPos();
		return action;
	}
	if (button("Refresh", 0))
		action = UI_USB_REFRESH;
	tip("Lists your computer's USB devices again");
	beside_buttons();
	if (u->count)
		ImGui::TextDisabled("Your computer's USB devices, to connect to the Mac:");
	else
		ImGui::TextDisabled("Your computer has no USB devices to connect (hubs aren't listed)");
	bool password = false;
	for (unsigned k = 0; k < u->count && k < UI_USB_DEVICES; k++) {
		const struct ui_usb_device *d = &u->dev[k];
		ImGui::PushID((int)k + 200);
		ImGui::BeginDisabled(d->why_not[0] != '\0');
		password |= d->password;
		if (button(d->password ? "Connect" ELLIPSIS : "Connect", 96))
			action = (enum ui_action)(UI_USB_CONNECT + k);
		ImGui::EndDisabled();
		tip(d->why_not[0] ? d->why_not :
		    d->password ? "macOS's own driver has it: macOS asks for an administrator's password, and Blue's USB "
				  "helper takes it from macOS for the Mac (and any others macOS has, until Blue quits)" :
				  "Plugs it into a free USB port of the Mac: Mac OS needs a driver for it (built in, or "
				  "its maker's, installed in Mac OS)");
		beside_buttons();
		menu_line(d->name, 350 - ImGui::CalcTextSize(d->about).x);
		ImGui::SameLine();
		ImGui::TextDisabled("(%s)", d->about);
		ImGui::PopID();
	}
	if (password)
		ImGui::TextDisabled("Connect" ELLIPSIS " asks for an administrator's password.");
	return action;
}

#define TIMES "\xC3\x97"

/*
 * The window's scale: Auto (saying what it chose) or a number of the
 * display's pixels to a Mac pixel, as radio buttons on a line
 */
static enum ui_action scale_menu(const struct ui_state *s)
{
	enum ui_action action = UI_NONE;
	const float y = ImGui::GetCursorPosY();
	ImGui::SetCursorPosY(y + 3);
	ImGui::TextUnformatted("Scale:");
	for (unsigned k = 0; k < UI_SCALES; k++) {
		char id[16], label[32], why[400];
		snprintf(id, sizeof id, "##scale%u", k);
		if (k) {
			snprintf(label, sizeof label, "%u" TIMES, k);
			snprintf(why, sizeof why, "Each Mac pixel %u " TIMES " %u of the display's pixels", k, k);
		} else {
			snprintf(label, sizeof label, "Auto (%u" TIMES ")", s->scale_auto);
			snprintf(why, sizeof why,
				 "The whole number of the display's pixels to a Mac pixel that makes Mac OS about 80 pixels "
				 "to the inch, as a 1999 Mac's screen was: %u on this display. With Blue Enhancements on "
				 "supported systems, the resolution changes to fill the window. Otherwise the window's size "
				 "changes", s->scale_auto);
		}
		ImGui::SameLine(0, k ? 12 : 10);
		ImGui::SetCursorPosY(y);
		if (radio(id, label, s->scale == k))
			action = (enum ui_action)(UI_SCALE + k);
		tip(why);
	}
	return action;
}

/* The menu: the guest is paused while it's open */
/* Whether the file browser is open, over whatever else is shown (which can't be used then) */
static bool browsing(const struct ui_state *s)
{
	return s->browser != nullptr && s->browser->state == BROWSER_OPEN;
}

static void backdrop(const struct ui_state *s)
{
	if (!s->seamless_active) {
		const ImGuiViewport *vp = ImGui::GetMainViewport();
		ImGui::GetBackgroundDrawList()->AddRectFilled(vp->Pos, ImVec2(vp->Pos.x + vp->Size.x, vp->Pos.y + vp->Size.y),
							      IM_COL32(0, 0, 0, 110));
	}
}

static enum ui_action menu(struct ui *u, const struct ui_state *s, const struct keys *keys)
{
	enum ui_action action = UI_NONE;
	backdrop(s);
	if (u->usb_open && s->usb) {
		begin_box("Blue: USB", "USB Devices");
		ImGui::TextUnformatted(s->settings ? "This run only. To connect at startup, use Settings > USB & Serial." : "This run only.");
		action = usb_menu(s->usb);
		if (s->news)
			text_wrapped(s->news, 480);
		separator();
		if (button("Done", 92, keys))
			u->usb_open = false;
		end_box();
		return action;
	}
	begin_box("Blue: paused", "Blue: paused", browsing(s) || u->about ? ImGuiWindowFlags_NoBringToFrontOnFocus : 0);
	ImGui::BeginDisabled(browsing(s) || u->about);
	tips_off = browsing(s) || u->about;
	ImGui::SetCursorPosY(ImGui::GetCursorPosY() + RING);
	if (button("Resume", MENU_BUTTON, keys))
		action = UI_RESUME;
	ImGui::SetItemDefaultFocus();
	ImGui::SameLine();
	if (button("Screenshot", MENU_BUTTON))
		action = UI_SCREENSHOT;
	if (s->settings) {
		ImGui::SameLine();
		if (button("Settings" ELLIPSIS, MENU_BUTTON))
			u->settings_open = true;
		tip("Change this Mac's drives, startup options, display and devices");
	}
	separator();
	bool fullscreen = s->fullscreen;
	if (checkbox("Fullscreen", &fullscreen))
		action = UI_FULLSCREEN;
	ImGui::SameLine(0, 24);
	bool seamless = s->seamless;
	ImGui::BeginDisabled(s->seamless_why_not != nullptr && !s->seamless);
	if (checkbox("Seamless mode", &seamless))
		action = UI_SEAMLESS;
	ImGui::EndDisabled();
	tip(s->seamless_why_not ? s->seamless_why_not :
	    s->seamless && !s->seamless_active ? "Waiting for the Finder and Blue Enhancements to run" :
	    "Mac OS's windows float over your desktop, without the Mac's desktop behind them (once the Finder and Blue "
	    "Enhancements are running)");
	if (s->seamless_active) {
		ImGui::SameLine(0, 18);
		bool show_desktop = s->show_desktop;
		if (checkbox("Show Mac Desktop", &show_desktop))
			action = UI_SHOW_DESKTOP;
		tip("Shows Mac OS's desktop and its icons (Macintosh HD, CDs, the Trash) in place while Seamless mode is on");
	}
	enum ui_action scale = scale_menu(s);
	if (scale != UI_NONE)
		action = scale;
	if (s->settings) {
		int preset = cpu_throttle(s->throttle_mhz, "Approximate speed for 68k and PowerPC apps until restart.");
		if (preset >= 0)
			action = (enum ui_action)(UI_THROTTLE + preset);
	}
	if (!s->settings) {         /* runs without a settings model still have the live switches */
		bool bar = s->status_bar > 0;
		if (checkbox("Status bar", &bar))
			action = UI_STATUS_BAR;
	}
	if (s->drives) {
		enum ui_action chosen = drives_menu(s->drives);
		if (chosen != UI_NONE)
			action = chosen;
	}
	separator();
	if (s->usb) {
		char label[48];
		unsigned count = 0;
		for (const auto &port : s->usb->port)
			count += port[0] != 0;
		snprintf(label, sizeof label, "USB Devices (%u)" ELLIPSIS, count);
		if (button(label, MENU_BUTTON))
			u->usb_open = true;
		tip("Connect or disconnect USB devices for this run only");
	}
	if (s->pads) {
		if (s->usb)
			ImGui::SameLine();
		if (button("Controllers" ELLIPSIS, MENU_BUTTON))
			action = UI_PAD_MAPPINGS;
		tip("Connected game controllers and their keyboard and mouse mappings");
	}
	if (s->usb || s->pads)
		ImGui::SameLine();
	bool capture = s->mouse == UI_MOUSE_CAPTURED;
	ImGui::BeginDisabled(s->mouse == UI_MOUSE_FOLLOWS);
	if (checkbox("Capture the mouse", &capture))
		action = capture ? UI_CAPTURE_MOUSE : UI_RELEASE_MOUSE;
	ImGui::EndDisabled();
	tip(s->mouse == UI_MOUSE_FOLLOWS ? "The Mac shows its cursor: the mouse follows the pointer" :
	    "While the Mac hides its cursor; Control-Option releases it");
	if (!s->settings && s->has_right_click) {
		bool right_click = s->right_click;
		if (checkbox("Right button as a Control-click", &right_click))
			action = UI_RIGHT_CLICK;
		tip("The Mac has a one-button mouse: your right button (or a trackpad's two-finger click) is a "
		    "Control-click, for contextual menus. Off, it's the Mac's second button, as a USB mouse's, for "
		    "games that use one");
	}
	if (s->mic) {
		bool on = s->mic_on;
		if (checkbox("Microphone", &on))
			action = UI_MIC;
		tip("Mac OS records from your computer's microphone, which Blue opens only while Mac OS records (your "
		    "computer may ask first). Off, Mac OS records silence");
		ImGui::SameLine();
		menu_line(s->mic, MENU_WIDTH - 120);
	}
	if (s->modem && s->modem_call) {
		if (button("Hang Up", MENU_BUTTON))
			action = UI_MODEM_HANG_UP;
		beside_buttons();
		menu_line(s->modem, MENU_WIDTH - MENU_BUTTON - 8);
	}
	separator();
	if (s->tools) {
		ImGui::BeginDisabled(s->tools_why_not != nullptr);
		if (button("Install Guest Tools" ELLIPSIS, MENU_BUTTON))
			action = UI_INSTALL_TOOLS;
		ImGui::EndDisabled();
		tip(s->tools_why_not ? s->tools_why_not : "Install Blue's guest tools on the startup disk");
		ImGui::SameLine();
	}
	if (button("About Blue" ELLIPSIS, MENU_BUTTON))
		u->about = true;
	if (s->news) {
		separator();
		text_wrapped(s->news, MENU_WIDTH);
	}
	separator();
	if (button("Shut Down" ELLIPSIS, MENU_BUTTON))
		action = UI_SHUT_DOWN;
	tip("Ask Mac OS to shut down so applications can offer to save your work");
	ImGui::SameLine();
	if (button("Restart" ELLIPSIS, MENU_BUTTON))
		u->confirm = UI_RESTART;
	ImGui::SameLine();
	if (button("Turn Off" ELLIPSIS, MENU_BUTTON))
		u->confirm = UI_TURN_OFF;
	ImGui::TextDisabled("F12 or Esc resumes");
	ImGui::EndDisabled();
	tips_off = false;
	end_box(!(browsing(s) || u->about));
	return action;
}

/* ---- the game controllers' mappings ---------------------------------------------------- */

bool ui_capturing(const struct ui *u)
{
	return u->mappings && u->capture >= 0;
}

static uint8_t modifier_bit(uint8_t vk)
{
	switch (vk) {
	case 0x37: return PAD_MOD_COMMAND;
	case 0x38: return PAD_MOD_SHIFT;
	case 0x3A: return PAD_MOD_OPTION;
	case 0x3B: return PAD_MOD_CONTROL;
	default: return 0;
	}
}

/* The key chosen: the first that isn't a modifier, with those held; or a modifier let go of alone */
void ui_capture_key(struct ui *u, uint8_t adb, bool down)
{
	uint8_t vk = pad_virtual_key(adb), bit = modifier_bit(vk);
	if (u->capture < 0 || vk == 0xFF)
		return;
	if (bit && down) {
		u->capture_mods |= bit;
		return;
	}
	if ((bit && !(u->capture_mods & bit)) || (!bit && !down))
		return;
	u->edit.change = UI_PAD_SET;
	u->edit.control = (unsigned)u->capture;
	u->edit.action = pad_key_action(vk, bit ? 0 : u->capture_mods);
	u->edited = true;
	u->capture = -1;
}

void ui_pad_edit(const struct ui *u, struct ui_pad_edit *out)
{
	*out = u->edit;
}

static void pad_change(struct ui *u, const struct ui_pad_type *t, enum ui_pad_change change, unsigned control,
		       unsigned mode, struct pad_switch action)
{
	snprintf(u->edit.id, sizeof u->edit.id, "%s", t->id);
	u->edit.change = change;
	u->edit.control = control;
	u->edit.mode = mode;
	u->edit.action = action;
	u->edited = true;
}

#define MAP_LABEL 104.0f                /* a row's label, then its box */
#define MAP_BOX 150.0f
#define MAP_COLUMN (MAP_LABEL + MAP_BOX + 24)

/*
 * What a control does, in a box as Mac OS 8's pop-up menus (a triangle on
 * its right): clicked, a menu of what it can be, a key pressed among them
 */
static void action_box(struct ui *u, const struct ui_pad_type *t, unsigned control)
{
	char text[64], id[32];
	const bool waiting = u->capture == (int)control;
	if (waiting)
		snprintf(text, sizeof text, "Press a key" ELLIPSIS);
	else
		pad_action_name(&t->map.control[control], text, sizeof text);
	snprintf(id, sizeof id, "##control%u", control);
	const ImVec2 a = snap(ImGui::GetCursorScreenPos()), size(MAP_BOX, BUTTON_HEIGHT), b(a.x + size.x, a.y + size.y);
	if (ImGui::InvisibleButton(id, size, ImGuiButtonFlags_EnableNav)) {
		u->capture = -1;
		ImGui::OpenPopup(id);
	}
	bool down = ImGui::IsItemActive() && ImGui::IsItemHovered();
	ImDrawList *dl = box_draw_list();
	const float h = hair();
	dl->AddRectFilled(ImVec2(a.x + 1, a.y + 1), ImVec2(b.x + 1, b.y + 1), col(PLATINUM_DARK));
	dl->AddRectFilled(a, b, col(BLACK));
	dl->AddRectFilled(ImVec2(a.x + h, a.y + h), ImVec2(b.x - h, b.y - h), col(down || waiting ? ACCENT_LIGHT : WHITE));
	const float tri = 4, cx = b.x - 10, cy = a.y + size.y / 2;
	dl->AddTriangleFilled(ImVec2(cx - tri, cy - tri / 2), ImVec2(cx + tri, cy - tri / 2), ImVec2(cx, cy + tri / 2),
			      col(INK));
	dl->PushClipRect(a, ImVec2(b.x - 20, b.y), true);
	dl->AddText(snap(ImVec2(a.x + 6, a.y + (size.y - ImGui::GetFontSize()) / 2)), col(waiting ? MUTED : INK), text);
	dl->PopClipRect();
	focus_ring(dl, a, b, 2, 0);
	dl->PopClipRect();

	ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImGui::ColorConvertU32ToFloat4(ACCENT_LIGHT));
	ImGui::PushStyleColor(ImGuiCol_HeaderActive, ImGui::ColorConvertU32ToFloat4(ACCENT_LIGHT));
	ImGui::PushStyleColor(ImGuiCol_Header, ImGui::ColorConvertU32ToFloat4(PLATINUM_LIGHT));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(4, 4));
	if (ImGui::BeginPopup(id)) {
		static const struct pad_switch mouse[] = {
			{ PAD_DO_MOUSE, 0, 0, 0 }, { PAD_DO_MOUSE, PAD_MOD_SHIFT, 0, 0 }, { PAD_DO_MOUSE, PAD_MOD_COMMAND, 0, 0 },
			{ PAD_DO_MOUSE, PAD_MOD_OPTION, 0, 0 }, { PAD_DO_MOUSE, PAD_MOD_CONTROL, 0, 0 },
			{ PAD_DO_DOUBLE_CLICK, 0, 0, 0 }, { PAD_DO_MOUSE_LOCK, 0, 0, 0 }, { PAD_DO_NOTHING, 0, 0, 0 },
		};
		const struct pad_switch *now = &t->map.control[control];
		bool key = now->function == PAD_DO_KEY || now->function == PAD_DO_MODIFIER;
		snprintf(text, sizeof text, "%s", "Press a Key" ELLIPSIS);
		if (ImGui::Selectable(text, key)) {
			u->capture = (int)control;
			u->capture_mods = 0;
			snprintf(u->edit.id, sizeof u->edit.id, "%s", t->id);
		}
		separator();
		for (const struct pad_switch &m : mouse) {
			pad_action_name(&m, text, sizeof text);
			if (m.function == PAD_DO_NOTHING)
				separator();
			bool same = !key && now->function == m.function && now->modifiers == m.modifiers;
			if (ImGui::Selectable(text, same))
				pad_change(u, t, UI_PAD_SET, control, 0, m);
		}
		ImGui::EndPopup();
	}
	ImGui::PopStyleVar();
	ImGui::PopStyleColor(3);
	if (control == PAD_LT || control == PAD_RT)
		tip("Pressed past half way");
}

/* A row: the control's name, and what it does */
static void map_row(struct ui *u, const struct ui_pad_type *t, const char *label, unsigned control)
{
	ImGui::PushID((int)control);
	const float x = ImGui::GetCursorPosX(), y = ImGui::GetCursorPosY();
	ImGui::SetCursorPosY(y + (BUTTON_HEIGHT - ImGui::GetFontSize()) / 2);
	ImGui::TextUnformatted(label);
	ImGui::SameLine();
	ImGui::SetCursorPos(ImVec2(x + MAP_LABEL, y));
	action_box(u, t, control);
	ImGui::PopID();
}

/* A stick: the mouse, or keys (its four ways, each a control) */
static void map_stick(struct ui *u, const struct ui_pad_type *t, unsigned stick)
{
	static const char *const ways[4] = { "Up", "Down", "Left", "Right" };
	const unsigned first = stick ? PAD_RSTICK_UP : PAD_STICK_UP;
	const bool mouse = t->map.stick[stick] == PAD_STICK_MOUSE;
	ImGui::PushID(stick ? "right" : "left");
	const float x = ImGui::GetCursorPosX(), y = ImGui::GetCursorPosY();
	ImGui::SetCursorPosY(y + 3);
	ImGui::TextUnformatted(stick ? "Right stick:" : "Left stick:");
	ImGui::SameLine();
	ImGui::SetCursorPos(ImVec2(x + MAP_LABEL, y));
	if (radio("##keys", "Keys", !mouse) && mouse)
		pad_change(u, t, UI_PAD_STICK, stick, PAD_STICK_KEYS, pad_switch{});
	ImGui::SameLine(0, 12);
	ImGui::SetCursorPosY(y);
	if (radio("##mouse", "The mouse", mouse) && !mouse)
		pad_change(u, t, UI_PAD_STICK, stick, PAD_STICK_MOUSE, pad_switch{});
	ImGui::BeginDisabled(mouse);
	for (unsigned k = 0; k < 4; k++) {
		ImGui::SetCursorPosX(x + 12);
		map_row(u, t, ways[k], first + k);
	}
	ImGui::EndDisabled();
	ImGui::SetCursorPosX(x + 12);
	map_row(u, t, "Pressed", stick ? PAD_RIGHT_STICK : PAD_LEFT_STICK);
	ImGui::PopID();
}

/* Rows in two columns */
static void map_rows(struct ui *u, const struct ui_pad_type *t, const char *const *labels, const unsigned *controls,
		     unsigned n)
{
	const float x = ImGui::GetCursorPosX(), y = ImGui::GetCursorPosY();
	const unsigned half = (n + 1) / 2;
	float bottom = y;
	for (unsigned k = 0; k < n; k++) {
		if (k == half)
			ImGui::SetCursorPos(ImVec2(x + MAP_COLUMN, y));
		else if (k)
			ImGui::SetCursorPosX(k < half ? x : x + MAP_COLUMN);
		map_row(u, t, labels[k], controls[k]);
		bottom = ImGui::GetCursorPosY() > bottom ? ImGui::GetCursorPosY() : bottom;
	}
	ImGui::SetCursorPos(ImVec2(x, bottom));
}

/*
 * The mappings: the type shown (all controllers, or a kind plugged in,
 * which may have its own or take the one for all), and what each control
 * does, a page of them at a time
 */
static enum ui_action mappings(struct ui *u, const struct ui_state *s, const struct keys *keys)
{
	static const char *const pages[] = { "Buttons", "D-pad and more", "Sticks" };
	static const char *const buttons[] = { "A", "B", "X", "Y", "Back", "Guide", "Start", "Left shoulder",
					       "Right shoulder", "Left trigger", "Right trigger" };
	static const unsigned button_controls[] = { PAD_A, PAD_B, PAD_X, PAD_Y, PAD_BACK, PAD_GUIDE, PAD_START,
						    PAD_LEFT_SHOULDER, PAD_RIGHT_SHOULDER, PAD_LT, PAD_RT };
	static const char *const more[] = { "D-pad up", "D-pad down", "D-pad left", "D-pad right", "Touchpad", "Misc",
					    "Paddle 1", "Paddle 2", "Paddle 3", "Paddle 4" };
	static const unsigned more_controls[] = { PAD_UP, PAD_DOWN, PAD_LEFT, PAD_RIGHT, PAD_TOUCHPAD, PAD_MISC,
						  PAD_PADDLE1, PAD_PADDLE2, PAD_PADDLE3, PAD_PADDLE4 };
	enum ui_action action = UI_NONE;
	const struct ui_pads *p = s->pads;
	unsigned shown = 0;
	for (unsigned k = 0; k < p->types; k++)
		if (!strcmp(p->type[k].id, u->map_id))
			shown = k;
	const struct ui_pad_type *t = &p->type[shown];
	snprintf(u->map_id, sizeof u->map_id, "%s", t->id);

	backdrop(s);
	begin_box("Blue: controllers", "Controllers");
	text_wrapped(p->count ? p->names : "No controllers connected", 2 * MAP_COLUMN - 24);
	bool on = p->on;
	if (checkbox("Controllers as the keyboard and mouse", &on))
		action = UI_PADS;
	ImGui::SameLine();
	ImGui::TextDisabled("This run only");
	if (p->mapping[0])
		text_wrapped(p->mapping, 2 * MAP_COLUMN - 24);
	separator();
	const float top = ImGui::GetCursorPosY();
	ImGui::SetCursorPosY(top + 3);
	ImGui::TextUnformatted("Mapping for:");
	for (unsigned k = 0; k < p->types; k++) {
		char id[24];
		snprintf(id, sizeof id, "##type%u", k);
		ImGui::SameLine(0, k ? 12 : 10);
		ImGui::SetCursorPosY(top);
		if (radio(id, p->type[k].name, k == shown)) {
			snprintf(u->map_id, sizeof u->map_id, "%s", p->type[k].id);
			u->capture = -1;
		}
	}
	if (shown) {
		bool own = t->own;
		if (checkbox("A mapping of its own", &own))
			pad_change(u, t, UI_PAD_OWN, 0, own, pad_switch{});
		tip("Off: this kind of controller has the mapping for all controllers. On: one of its own, starting as "
		    "a copy of that");
	} else {
		ImGui::TextDisabled("(for each controller without a mapping of its own)");
	}
	separator();
	for (unsigned k = 0; k < 3; k++) {
		char id[24];
		snprintf(id, sizeof id, "##page%u", k);
		if (k)
			ImGui::SameLine(0, 16);
		if (radio(id, pages[k], u->map_page == k)) {
			u->map_page = k;
			u->capture = -1;
		}
	}
	ImGui::Dummy(ImVec2(0, 2));
	ImGui::BeginDisabled(shown && !t->own);
	const float y = ImGui::GetCursorPosY();
	if (u->map_page == 0) {
		map_rows(u, t, buttons, button_controls, sizeof buttons / sizeof buttons[0]);
	} else if (u->map_page == 1) {
		map_rows(u, t, more, more_controls, sizeof more / sizeof more[0]);
	} else {
		const float x = ImGui::GetCursorPosX();
		map_stick(u, t, 0);
		const float bottom = ImGui::GetCursorPosY();
		ImGui::SetCursorPos(ImVec2(x + MAP_COLUMN, y));
		map_stick(u, t, 1);
		ImGui::SetCursorPos(ImVec2(x, bottom > ImGui::GetCursorPosY() ? bottom : ImGui::GetCursorPosY()));
	}
	/* (as tall as the tallest page, so that the box keeps its size) */
	const float tallest = 6 * (BUTTON_HEIGHT + ImGui::GetStyle().ItemSpacing.y) + ImGui::GetFontSize() +
			      ImGui::GetStyle().ItemSpacing.y;
	if (ImGui::GetCursorPosY() < y + tallest)
		ImGui::Dummy(ImVec2(2 * MAP_COLUMN - 24, y + tallest - ImGui::GetCursorPosY()));
	separator();
	if (button("Restore Defaults", 0))
		pad_change(u, t, UI_PAD_RESTORE, 0, 0, pad_switch{});
	tip("Blue's own mapping: the D-pad and left stick the arrow keys, A Return, B Command-period, X Space, Y "
	    "Tab, Start Esc, Back Command, the shoulders Shift and Option, the right stick the mouse, and the "
	    "triggers clicks (the left one a Control-click)");
	ImGui::EndDisabled();
	ImGui::SameLine();
	ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 2 * MAP_COLUMN - 24 - ImGui::CalcTextSize("Restore Defaults").x -
			     2 * BUTTON_PAD - 72 - 8);
	if (button("Done", 72, keys) && u->capture < 0)
		u->mappings = false;
	ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 2 * MAP_COLUMN - 24);
	ImGui::TextDisabled("%s", p->kept);
	ImGui::PopTextWrapPos();
	end_box();
	if (u->edited) {
		u->edited = false;
		action = UI_PAD_EDIT;
	}
	return action;
}

#define PROMPT_WIDTH 380.0f             /* (its text's) */
#define PROMPT_BUTTON 86.0f             /* (Mac OS's buttons were at least 58 wide; ours as wide as their labels need) */
#define PROMPT_GAP 12.0f                /* (between buttons; the third, on the left, further) */

/*
 * A question (or news) in a box over the screen, the guest running on
 * underneath, as a Mac OS alert: Blue's icon, the text beside it, and the
 * buttons below, the default last, on the right, and a third on the left.
 * While the menu is open, it waits.
 */
static enum ui_action prompt(struct ui *u, const struct ui_state *s, const struct keys *keys)
{
	enum ui_action action = UI_NONE;
	begin_box("Blue##prompt", "Blue");
	ImGui::BeginDisabled(s->menu);
	ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 4);
	void *tex = icon(u);
	float x = ImGui::GetCursorPosX();
	if (tex) {
		const ImVec2 a = snap(ImGui::GetCursorScreenPos());
		ImGui::GetWindowDrawList()->AddImage((ImTextureID)(intptr_t)tex, a, ImVec2(a.x + ICON, a.y + ICON),
						     ImVec2(0, 0), ImVec2(1, 1), col(WHITE));
		ImGui::Dummy(ImVec2(ICON, ICON));
		ImGui::SameLine(0, 16);
		x = ImGui::GetCursorPosX();
	}
	text_wrapped(s->prompt, PROMPT_WIDTH);
	ImGui::Dummy(ImVec2(0, 8));
	/* (as wide as the wider label needs: "Put Back and Restart"; a third button on the left, apart) */
	const char *const labels[] = { s->prompt_no, s->prompt_yes };
	float wide = PROMPT_BUTTON;
	for (const char *label : labels)
		if (label && ImGui::CalcTextSize(label).x + 2 * BUTTON_PAD > wide)
			wide = ImGui::CalcTextSize(label).x + 2 * BUTTON_PAD;
	float buttons = s->prompt_no ? 2 * wide + PROMPT_GAP : wide;
	ImGui::SetCursorPosX(x);
	if (s->prompt_alt) {
		float alt = ImGui::CalcTextSize(s->prompt_alt).x + 2 * BUTTON_PAD;
		if (button(s->prompt_alt, alt > PROMPT_BUTTON ? alt : PROMPT_BUTTON))
			action = UI_PROMPT_ALT;
		ImGui::SameLine(0, 2 * PROMPT_GAP);
	}
	if (x + PROMPT_WIDTH - buttons > ImGui::GetCursorPosX())
		ImGui::SetCursorPosX(x + PROMPT_WIDTH - buttons);
	if (s->prompt_no) {
		if (button(s->prompt_no, wide))
			action = UI_PROMPT_NO;
		ImGui::SameLine(0, PROMPT_GAP);
	}
	if (button(s->prompt_yes, wide, keys))
		action = UI_PROMPT_YES;
	if (!s->menu)
		ImGui::SetItemDefaultFocus();
	ImGui::EndDisabled();
	end_box();
	return action;
}

/* ---- the launcher ------------------------------------------------------------------ */

/* The options pane scrolls independently. Leave room for its scrollbar even on short pages. */
#define MIN_PANE 414.0f
static float page_width()
{
	return fmaxf(MIN_PANE, ImGui::GetWindowWidth()) - 2 * ImGui::GetStyle().WindowPadding.x - ImGui::GetStyle().ScrollbarSize;
}

#define LAUNCH_CHANGE 76.0f             /* (the buttons at a row's end) */
#define LAUNCH_REMOVE 66.0f
#define LAUNCH_RESIZE 70.0f
#define LAUNCH_LABEL 112.0f             /* (the floppies' and the shared folder's labels) */
#define MISSING IM_COL32(0xA8, 0x14, 0x14, 0xFF)        /* (an image that's gone) */

static const unsigned launch_rams[] = { 64, 128, 256, 512, 768, 1024 };
static const unsigned launch_sizes[] = { 500, 1024, 2048, 4096, 8192 };
static const char *const launch_size_names[] = { "500 MB", "1 GB", "2 GB", "4 GB", "8 GB" };
#define LAUNCH_SIZES (sizeof launch_sizes / sizeof launch_sizes[0])
#define LAUNCH_MAX_GB 128               /* (DISK_MAX_SIZE) */

/* A size typed in gigabytes ("20", "2.5", "20 GB"), in megabytes: 0 if it isn't one, or is over LAUNCH_MAX_GB */
static int typed_mb(const char *text)
{
	char *end;
	double gb = strtod(text, &end);
	while (*end == ' ')
		end++;
	if (end == text || (*end && strcasecmp(end, "GB") && strcasecmp(end, "G")) || !(gb > 0) || gb > LAUNCH_MAX_GB)
		return 0;
	return (int)(gb * 1024 + 0.5);
}

/* A size in bytes, as the boxes say it: "500 MB", "2 GB", "2.5 GB" */
static void size_text(char *out, size_t size, uint64_t bytes)
{
	const double gb = (double)bytes / (1u << 30);
	if (bytes < (1u << 30))
		snprintf(out, size, "%.0f MB", (double)bytes / (1u << 20));
	else if (gb == (double)(uint64_t)gb)
		snprintf(out, size, "%.0f GB", gb);
	else
		snprintf(out, size, "%.1f GB", gb);
}

void ui_launch_event(const struct ui *u, struct ui_launch_event *out)
{
	*out = u->launch;
}

static void launch(struct ui *u, enum ui_launch_what what, int index = 0, int value = 0, const char *text = nullptr)
{
	u->launched = true;
	u->launch.what = what;
	u->launch.index = index;
	u->launch.value = value;
	snprintf(u->launch.text, sizeof u->launch.text, "%s", text ? text : "");
}

/*
 * `text` as it fits in `width`: whole, or with an ellipsis in the middle
 * (the last `tail` bytes kept: a file's extension), in `out`
 */
static const char *fit(char *out, size_t size, const char *text, float width, size_t tail)
{
	if (ImGui::CalcTextSize(text).x <= width)
		return text;
	const size_t len = strlen(text);
	if (tail > len / 2)
		tail = len / 2;
	while (tail < len && (text[len - tail] & 0xC0) == 0x80)         /* (not inside a character) */
		tail++;
	for (size_t head = len - tail; head > 0; head--) {
		if ((text[head] & 0xC0) == 0x80)
			continue;
		snprintf(out, size, "%.*s" ELLIPSIS "%s", (int)head, text, text + len - tail);
		if (ImGui::CalcTextSize(out).x <= width)
			return out;
	}
	snprintf(out, size, ELLIPSIS "%s", text + len - tail);
	return out;
}

/* Text in the middle of a button's height, `x` from the line's start, `y` down */
static void line_text_at(float x, float y)
{
	ImGui::SetCursorPos(ImVec2(x, y + (BUTTON_HEIGHT - ImGui::GetFontSize()) / 2));
}

/*
 * The image or folder's name and, where there's room, its location.
 */
static void launch_line(const struct ui_launch_item *it, const char *empty, float x, float y, float right)
{
	char name[256], where[256];
	const float room = right - x - 8;
	line_text_at(x, y);
	if (!it->name[0]) {
		ImGui::TextDisabled("%s", empty);
	} else {
		/* (the name takes what it needs, and where it is what's left, with a little room kept) */
		const char *place = it->missing ? "not there" : it->where;
		const bool hide_place = room < 140 || (room < 210 && !it->missing);
		const float place_room = hide_place ? 0 : fminf(ImGui::CalcTextSize(place).x, 64);
		const float name_width = room - place_room - (hide_place ? 0 : 8);
		const char *shown = fit(name, sizeof name, it->name, name_width, name_width < 100 ? 3 : 6);
		ImGui::PushStyleColor(ImGuiCol_Text, it->missing ? MISSING : INK);
		ImGui::TextUnformatted(shown);
		ImGui::PopStyleColor();
		if (hide_place || shown == name) {
			char path[300];
			snprintf(path, sizeof path, "%s\n%s", it->name, place);
			tip(path);
		}
		if (!hide_place) {
			const float used = ImGui::CalcTextSize(shown).x + 8;
			ImGui::SameLine(0, 8);
			ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(it->missing ? MISSING : MUTED), "%s",
					   fit(where, sizeof where, place, room - used, 5));
		}
	}
}

static void drive_arrow(struct ui *u, unsigned index, bool up, bool disabled)
{
	const ImVec2 a = snap(ImGui::GetCursorScreenPos()), b(a.x + BUTTON_HEIGHT, a.y + BUTTON_HEIGHT);
	ImGui::BeginDisabled(disabled);
	if (ImGui::InvisibleButton(up ? "Move up" : "Move down", ImVec2(BUTTON_HEIGHT, BUTTON_HEIGHT), ImGuiButtonFlags_EnableNav))
		launch(u, UI_LAUNCH_MOVE_DRIVE, (int)index, up ? -1 : 1);
	ImDrawList *dl = ImGui::GetWindowDrawList();
	dl->AddRectFilled(a, b, col(ImGui::IsItemHovered() ? HIGHLIGHT : INK));
	bar_arrow(dl, ImVec2(a.x + hair(), a.y + hair()), ImVec2(b.x - hair(), b.y - hair()), up,
		  ImGui::IsItemActive() && ImGui::IsItemHovered());
	focus_ring(dl, a, b, 2, 0);
	ImGui::EndDisabled();
	tip(up ? "Move this drive up in the startup order" : "Move this drive down in the startup order");
}

/* The drives, floppies and shared folder */
static void launch_drives(struct ui *u, const struct ui_launcher *l)
{
	const float x0 = ImGui::GetCursorPosX(), step = BUTTON_HEIGHT + ImGui::GetStyle().ItemSpacing.y;
	const bool small = page_width() < 426;
	const float buttons = x0 + page_width() - LAUNCH_CHANGE - LAUNCH_REMOVE - 8;
	const float change = small ? 64 : LAUNCH_CHANGE, resize = small ? 60 : LAUNCH_RESIZE;
	const float remove = small ? 58 : LAUNCH_REMOVE, gap = small ? 4 : 8;
	const float drive_buttons = x0 + page_width() - change - resize - remove - 2 * gap;
	const bool floppy_start = l->on[UI_SWITCH_BOOT_FLOPPY];
	ImGui::TextUnformatted(floppy_start ? "Drive 1: temporary copy of the first floppy" : "Startup order");
	if (!floppy_start && l->on[UI_SWITCH_NVRAM] && l->drives > 1) {
		ImGui::SameLine();
		ImGui::TextDisabled("Mac OS's Startup Disk choice takes priority.");
	}
	for (unsigned k = 0; k < l->drives && k < UI_LAUNCH_DRIVES; k++) {
		const struct ui_launch_item *d = &l->drive[k];
		ImGui::PushID((int)k);
		const float y = ImGui::GetCursorPosY();
		drive_arrow(u, k, true, k == 0);
		ImGui::SameLine(0, 4);
		drive_arrow(u, k, false, k + 1 == l->drives);
		line_text_at(x0 + 52, y);
		ImGui::Text("%u  %s", k + 1 + floppy_start, d->cdrom ? "CD" : "Disk");
		const float first = drive_buttons + (small && d->cdrom ? resize + gap : 0);
		launch_line(d, "empty", x0 + (small ? 96 : 104), y, first);
		ImGui::SetCursorPos(ImVec2(first, y));
		if (button(d->name[0] || !d->cdrom ? "Change" ELLIPSIS : "Insert" ELLIPSIS, change))
			launch(u, UI_LAUNCH_CHANGE, (int)k);
		tip(d->cdrom ? "Another CD image in this drive" : "Another disk image for this drive");
		if (!d->cdrom) {
			ImGui::SameLine(0, gap);
			ImGui::BeginDisabled(!d->size || d->busy);
			if (button("Resize" ELLIPSIS, resize)) {
				u->resizing = true;
				u->resize_drive = k;
				size_text(u->resize_text, sizeof u->resize_text, d->size < (1ull << 30) ? 2ull << 30 : 2 * d->size);
				if (d->size >= ((uint64_t)LAUNCH_MAX_GB << 30) / 2)
					snprintf(u->resize_text, sizeof u->resize_text, "%u GB", LAUNCH_MAX_GB);
			}
			ImGui::EndDisabled();
			tip(d->busy ? "The Mac has this disk now: resize it once Mac OS has shut down, before the Mac starts again" :
				      "Makes this disk image bigger, and its Mac OS Extended (HFS+) volume with it");
		}
		ImGui::SameLine(x0 + page_width() - remove);
		if (button("Remove", remove))
			launch(u, UI_LAUNCH_REMOVE, (int)k);
		tip("Takes this drive away from the Mac: the image stays where it is");
		ImGui::SetCursorPos(ImVec2(x0, y + step));
		ImGui::PopID();
	}
	if (!l->drives && !floppy_start)
		ImGui::TextDisabled("No drives yet: add a disk Mac OS is installed on, or a Mac OS CD.");
	ImGui::BeginDisabled(l->drives_full);
	const char *full = "All eight drives are taken. A shared folder and a boot floppy each use one.";
	if (button("Add Disk" ELLIPSIS, small ? 78 : 88))
		launch(u, UI_LAUNCH_ADD_DISK);
	tip(l->drives_full ? full :
			     "A disk image, to install Mac OS on or with Mac OS installed: .img, .dsk, .dmg and the like");
	ImGui::SameLine();
	if (button("Add CD" ELLIPSIS, small ? 70 : 80))
		launch(u, UI_LAUNCH_ADD_CDROM);
	tip(l->drives_full ? full :
			     "A CD image (.iso, .toast, .cue/.bin, .dmg and more), in a CD-ROM drive of its own: a Mac OS "
			     "CD starts the Mac up, and installs Mac OS");
	ImGui::SameLine();
	if (button("Empty CD-ROM Drive", small ? 130 : 144))
		launch(u, UI_LAUNCH_ADD_EMPTY_CDROM);
	tip(l->drives_full ? full :
			     "A CD-ROM drive with no disc: put one in later (the menu's Insert... in the window, or drop an "
			     "image on it)");
	ImGui::SameLine();
	if (button("New Disk" ELLIPSIS, small ? 82 : 90)) {
		u->new_disk = true;
		u->new_standard = l->on[UI_SWITCH_OLD_WORLD];
		u->new_size = u->new_standard ? 0 : 2;
		snprintf(u->new_other, sizeof u->new_other, "16");
	}
	tip(l->drives_full ? full :
			     "Makes an empty disk image for Mac OS to be installed on, and adds it");
	ImGui::EndDisabled();

	separator();
	const float y = ImGui::GetCursorPosY();
	line_text_at(x0, y);
	ImGui::TextUnformatted("Floppy disks");
	line_text_at(x0 + LAUNCH_LABEL, y);
	if (!l->floppies) {
		ImGui::TextDisabled("none");
	} else {
		char text[512] = "", shown[512];
		for (unsigned k = 0; k < l->floppies && k < UI_LAUNCH_FLOPPIES; k++)
			snprintf(text + strlen(text), sizeof text - strlen(text), "%s%s", k ? ", " : "", l->floppy[k].name);
		ImGui::TextUnformatted(fit(shown, sizeof shown, text, buttons - x0 - LAUNCH_LABEL - 8, 8));
	}
	ImGui::SetCursorPos(ImVec2(buttons, y));
	ImGui::PushID(100);
	ImGui::BeginDisabled(l->floppies >= UI_LAUNCH_FLOPPIES);
	if (button("Add" ELLIPSIS, LAUNCH_CHANGE))
		launch(u, UI_LAUNCH_ADD_FLOPPY);
	ImGui::EndDisabled();
	tip(floppy_start ? "Add an image to the removable floppy drive's queue after the startup image" :
	    "A floppy image: the first is in the floppy drive when the Mac starts up, the rest go in, one after "
	    "another, as Mac OS ejects the one in (for a program on several disks)");
	ImGui::SameLine(0, 8);
	ImGui::BeginDisabled(!l->floppies);
	if (button("Remove", LAUNCH_REMOVE))
		launch(u, UI_LAUNCH_REMOVE_FLOPPIES);
	ImGui::EndDisabled();
	tip("Takes all the floppy images away from the Mac: they stay where they are");
	ImGui::PopID();

	const float y2 = y + step;
	ImGui::SetCursorPos(ImVec2(x0, y2));
	line_text_at(x0, y2);
	ImGui::TextUnformatted("Shared folder");
	if (l->share) {
		launch_line(&l->folder, "", x0 + LAUNCH_LABEL, y2, buttons);
	} else {
		line_text_at(x0 + LAUNCH_LABEL, y2);
		ImGui::TextDisabled("none");
	}
	ImGui::SetCursorPos(ImVec2(buttons, y2));
	ImGui::PushID(101);
	ImGui::BeginDisabled(!l->share && l->drives_full);
	if (button(l->share ? "Change" ELLIPSIS : "Choose" ELLIPSIS, LAUNCH_CHANGE))
		launch(u, UI_LAUNCH_SHARE);
	ImGui::EndDisabled();
	tip(!l->share && l->drives_full ? full :
					  "A folder on your computer, shown to Mac OS as a disk: what Mac OS changes on it is "
					  "written back when it puts the disk away or shuts down");
	ImGui::SameLine(0, 8);
	ImGui::BeginDisabled(!l->share);
	if (button("Remove", LAUNCH_REMOVE))
		launch(u, UI_LAUNCH_REMOVE_SHARE);
	ImGui::EndDisabled();
	tip("The folder stays where it is");
	ImGui::PopID();
	ImGui::SetCursorPos(ImVec2(x0, y2 + step));
	if ((l->on[UI_SWITCH_OLD_WORLD] && l->floppies) || floppy_start) {
		bool boot = floppy_start;
		ImGui::BeginDisabled(!floppy_start && l->drives_full);
		if (checkbox("Start from a temporary copy of the first floppy", &boot))
			launch(u, UI_LAUNCH_SWITCH, UI_SWITCH_BOOT_FLOPPY, boot);
		ImGui::EndDisabled();
		tip(!floppy_start && l->drives_full ? full :
		    "System 7 only. Uses one disk drive. Changes to the copy are lost on restart or quit. Other floppies stay removable.");
	} else {
		ImGui::TextDisabled("You can also drop disk and CD images here.");
	}
}

/* A label and a row of radio buttons after it, `on` the one chosen (-1: none): the number clicked, or -1 */
static int launch_radios(const char *label, const char *const *names, unsigned count, int on, float label_width,
			 float gap = 14)
{
	int chosen = -1;
	const float y = ImGui::GetCursorPosY(), x0 = ImGui::GetCursorPosX();
	ImGui::SetCursorPosY(y + 3);
	ImGui::TextUnformatted(label);
	for (unsigned k = 0; k < count; k++) {
		char id[48];
		snprintf(id, sizeof id, "##%s%u", label, k);
		if (!k)
			ImGui::SetCursorPos(ImVec2(x0 + label_width, y));
		else
			ImGui::SameLine(0, gap);
		ImGui::SetCursorPosY(y);
		if (radio(id, names[k], on == (int)k))
			chosen = (int)k;
	}
	return chosen;
}

static void launch_switch(struct ui *u, const struct ui_launcher *l, enum ui_launch_switch which, const char *label,
			  const char *why)
{
	bool on = l->on[which];
	if (checkbox(label, &on))
		launch(u, UI_LAUNCH_SWITCH, (int)which, on);
	tip(why);
}

/* ---- text fields, and the file browser ------------------------------------------------- */

/*
 * A text field, as Mac OS 8's: white in a black frame, shadowed along its top and left, `width` wide,
 * its text edited in place. True once Return is pressed in it, or it's left after a change. `focus`
 * puts the keyboard in it; `select` selects all of its text whenever it's taken up.
 */
static bool text_field(const char *id, char *text, size_t size, float width, bool focus = false, bool select = false,
		       bool *returned = nullptr)
{
	const float h = hair();
	const ImVec2 a = snap(ImGui::GetCursorScreenPos()), b(a.x + width, a.y + BUTTON_HEIGHT);
	const ImVec2 ia(a.x + h, a.y + h), ib(b.x - h, b.y - h);
	ImDrawList *dl = box_draw_list();
	dl->AddRectFilled(a, b, col(BLACK));
	dl->AddRectFilled(ia, ib, col(WHITE));
	dl->AddRectFilled(ia, ImVec2(ib.x, ia.y + h), col(PLATINUM_DARK));
	dl->AddRectFilled(ia, ImVec2(ia.x + h, ib.y), col(PLATINUM_DARK));
	dl->PopClipRect();
	ImGui::SetCursorScreenPos(ImVec2(a.x + 5, a.y + (BUTTON_HEIGHT - ImGui::GetFontSize()) / 2));
	ImGui::PushStyleColor(ImGuiCol_FrameBg, 0u);
	ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0);
	ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, 0));
	ImGui::SetNextItemWidth(width - 10);
	if (focus)
		ImGui::SetKeyboardFocusHere();
	bool entered = ImGui::InputText(id, text, size,
					ImGuiInputTextFlags_EnterReturnsTrue | (select ? ImGuiInputTextFlags_AutoSelectAll : 0));
	const bool left = ImGui::IsItemDeactivatedAfterEdit(), active = ImGui::IsItemActive();
	if (returned)
		*returned = entered;
	ImGui::PopStyleVar(2);
	ImGui::PopStyleColor();
	if (active) {
		dl = box_draw_list();
		dl->AddRect(ImVec2(a.x - 2, a.y - 2), ImVec2(b.x + 2, b.y + 2), col(ACCENT), 2.0f, 2.0f);
		dl->PopClipRect();
	}
	ImGui::SetCursorScreenPos(a);
	ImGui::Dummy(ImVec2(width, BUTTON_HEIGHT));
	return entered || left;
}

#define BROWSE_WIDTH 540.0f             /* the file browser's contents' width ... */
#define BROWSE_PLACES 124.0f            /* ... the places' list's ... */
#define BROWSE_HEIGHT 220.0f            /* ... and the lists' height */
#define BROWSE_ROW 18.0f

/* A folder's small picture, or a file's, at `a` (14 by 12) */
static void list_icon(ImDrawList *dl, const ImVec2 &a, bool folder, ImU32 shade)
{
	const float h = hair();
	if (folder) {
		dl->AddRectFilled(ImVec2(a.x, a.y + 1), ImVec2(a.x + 6, a.y + 4), BLACK);
		dl->AddRectFilled(ImVec2(a.x, a.y + 3), ImVec2(a.x + 14, a.y + 12), BLACK);
		dl->AddRectFilled(ImVec2(a.x + h, a.y + 3 + h), ImVec2(a.x + 14 - h, a.y + 12 - h), shade);
	} else {
		dl->AddRectFilled(ImVec2(a.x + 2, a.y), ImVec2(a.x + 12, a.y + 12), BLACK);
		dl->AddRectFilled(ImVec2(a.x + 2 + h, a.y + h), ImVec2(a.x + 12 - h, a.y + 12 - h), WHITE);
		dl->AddRectFilled(ImVec2(a.x + 4, a.y + 4), ImVec2(a.x + 10, a.y + 4 + h), PLATINUM_DARK);
		dl->AddRectFilled(ImVec2(a.x + 4, a.y + 7), ImVec2(a.x + 10, a.y + 7 + h), PLATINUM_DARK);
	}
}

/* A character as UTF-8, added to `out` (of `size`) */
static void append_utf8(char *out, size_t size, unsigned c)
{
	char add[5] = { 0 };
	if (c < 0x80) {
		add[0] = (char)c;
	} else if (c < 0x800) {
		add[0] = (char)(0xC0 | (c >> 6));
		add[1] = (char)(0x80 | (c & 0x3F));
	} else if (c < 0x10000) {
		add[0] = (char)(0xE0 | (c >> 12));
		add[1] = (char)(0x80 | ((c >> 6) & 0x3F));
		add[2] = (char)(0x80 | (c & 0x3F));
	} else {
		add[0] = (char)(0xF0 | (c >> 18));
		add[1] = (char)(0x80 | ((c >> 12) & 0x3F));
		add[2] = (char)(0x80 | ((c >> 6) & 0x3F));
		add[3] = (char)(0x80 | (c & 0x3F));
	}
	size_t n = strlen(out);
	if (n + strlen(add) < size)
		memcpy(out + n, add, strlen(add) + 1);
}

/* A row of a list, `width` wide, from the cursor: where it is, and whether the pointer is on it (it's shaded as it should be) */
static bool list_row(const char *id, float width, bool selected, ImVec2 *at)
{
	*at = ImGui::GetCursorScreenPos();
	ImGui::InvisibleButton(id, ImVec2(width, BROWSE_ROW));
	const bool hovered = ImGui::IsItemHovered();
	if (selected)
		ImGui::GetWindowDrawList()->AddRectFilled(*at, ImVec2(at->x + width, at->y + BROWSE_ROW), ACCENT_LIGHT);
	else if (hovered)
		ImGui::GetWindowDrawList()->AddRectFilled(*at, ImVec2(at->x + width, at->y + BROWSE_ROW), PLATINUM_LIGHT);
	return hovered;
}

/* The New Folder box over the browser: a name, and it's made */
static void browser_new_folder_box(struct ui *u, struct browser *b, const struct keys *keys)
{
	begin_box("Blue: new folder", "New Folder");
	ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 4);
	ImGui::TextUnformatted("Name of the new folder:");
	const bool focus = u->folder_focus;
	u->folder_focus = false;
	bool go = text_field("##folder", u->folder_name, sizeof u->folder_name, 320, focus);
	ImGui::Dummy(ImVec2(0, 6));
	const float width = 86, gap = 12;
	ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 320 - 2 * width - gap);
	if (button("Cancel", width))
		u->new_folder = false;
	ImGui::SameLine(0, gap);
	go |= button("Create", width, keys);
	if (go && u->new_folder && browser_new_folder(b, u->folder_name))
		u->new_folder = false;
	end_box();
}

/* The file browser (browser.h): places at the left, the folder's files to choose from, and its buttons below */
static void browser_box(struct ui *u, const struct ui_state *s, const struct keys *keys)
{
	struct browser *b = s->browser;
	const struct keys none = { false, false };
	ImGuiIO &io = ImGui::GetIO();
	if (u->browser_seen != b) {             /* (a new one) */
		u->browser_seen = b;
		u->browser_scroll = true;
		u->find[0] = '\0';
		u->new_folder = false;
		ImGui::SetNextWindowFocus();
	}
	const bool dialog = u->new_folder;
	const float gap = ImGui::GetStyle().ItemSpacing.x;

	/* the keyboard, when no field has it: moving about, typing to find a name, Backspace for the folder above */
	if (!io.WantTextInput && !dialog) {
		int moved = 0;
		if (ImGui::IsKeyPressed(ImGuiKey_UpArrow))
			moved = -1;
		else if (ImGui::IsKeyPressed(ImGuiKey_DownArrow))
			moved = 1;
		else if (ImGui::IsKeyPressed(ImGuiKey_PageUp))
			moved = -10;
		else if (ImGui::IsKeyPressed(ImGuiKey_PageDown))
			moved = 10;
		if (moved) {
			browser_move(b, moved);
			u->browser_scroll = true;
		}
		if (ImGui::IsKeyPressed(ImGuiKey_Home)) {
			browser_select(b, 0);
			u->browser_scroll = true;
		} else if (ImGui::IsKeyPressed(ImGuiKey_End)) {
			browser_select(b, (int)b->count - 1);
			u->browser_scroll = true;
		}
		if (ImGui::IsKeyPressed(ImGuiKey_Backspace)) {
			if (u->find[0])
				u->find[strlen(u->find) - 1] = '\0';
			else
				browser_up(b);
		}
		for (int k = 0; k < io.InputQueueCharacters.Size; k++) {
			unsigned c = io.InputQueueCharacters[k];
			if (c < 32 || c == 127)
				continue;
			if (ImGui::GetTime() - u->find_time > 1.0)
				u->find[0] = '\0';
			u->find_time = ImGui::GetTime();
			append_utf8(u->find, sizeof u->find, c);
			if (browser_find(b, u->find))
				u->browser_scroll = true;
		}
	}

	begin_box("Blue: browser", b->message[0] ? b->message : "Choose",
		  ImGuiWindowFlags_NoNav | (dialog ? ImGuiWindowFlags_NoBringToFrontOnFocus : 0));
	ImGui::BeginDisabled(dialog);
	ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 2);

	/* the folder: up, its path (typed, to go there), and for choosing a folder or a place to save, a new one */
	const bool make = b->kind != BROWSER_FILE;
	const float newer = 108;
	if (button("Up", 44))
		browser_up(b);
	tip("The folder this one is in");
	ImGui::SameLine();
	if (text_field("##path", b->path_edit, sizeof b->path_edit, BROWSE_WIDTH - 44 - gap - (make ? newer + gap : 0)))
		browser_go(b, b->path_edit);
	if (make) {
		ImGui::SameLine();
		ImGui::BeginDisabled(b->recent_view);
		if (button("New Folder" ELLIPSIS, newer)) {
			u->new_folder = true;
			u->folder_focus = true;
			u->folder_name[0] = '\0';
		}
		ImGui::EndDisabled();
	}

	/* the places, and what's in the folder */
	const float list_width = BROWSE_WIDTH - BROWSE_PLACES - gap;
	ImGui::PushStyleColor(ImGuiCol_ChildBg, WHITE);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));          /* (rows touch, as a list's do) */
	ImGui::BeginChild("##places", ImVec2(BROWSE_PLACES, BROWSE_HEIGHT), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoNav);
	{
		const float w = ImGui::GetContentRegionAvail().x;
		int chosen = -2;                /* (-1: Recent) */
		for (int k = b->recents ? -1 : 0; k < (int)b->places; k++) {
			ImVec2 at;
			const bool here = k < 0 ? b->recent_view : !b->recent_view && !strcmp(b->place[k].path, b->dir);
			ImGui::PushID(k);
			const bool hovered = list_row("##place", w, here, &at);
			if (hovered && ImGui::IsMouseClicked(0))
				chosen = k;
			char text[64];
			ImGui::GetWindowDrawList()->AddText(snap(ImVec2(at.x + 8, at.y + (BROWSE_ROW - ImGui::GetFontSize()) / 2)),
							    INK, fit(text, sizeof text, k < 0 ? "Recent" : b->place[k].name, w - 12, 4));
			ImGui::PopID();
		}
		if (chosen == -1)
			browser_recent(b);
		else if (chosen >= 0)
			browser_place(b, (unsigned)chosen);
	}
	ImGui::EndChild();
	ImGui::SameLine(0, gap);
	ImGui::BeginChild("##files", ImVec2(list_width, BROWSE_HEIGHT), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoNav);
	{
		const float w = ImGui::GetContentRegionAvail().x;
		int open = -1;
		for (unsigned k = 0; k < b->count; k++) {
			const struct browser_entry *e = &b->entry[k];
			ImVec2 at;
			const bool disabled = b->kind == BROWSER_FOLDER && !e->dir;
			const bool selected = b->selected == (int)k;
			ImGui::PushID((int)k);
			const bool hovered = list_row("##file", w, selected, &at);
			if (selected && u->browser_scroll)
				ImGui::SetScrollHereY(0.5f);
			if (hovered && !disabled && ImGui::IsMouseClicked(0)) {
				browser_select(b, (int)k);
				if (ImGui::IsMouseDoubleClicked(0))
					open = (int)k;
			}
			ImDrawList *dl = ImGui::GetWindowDrawList();
			list_icon(dl, ImVec2(at.x + 6, at.y + 3), e->dir, ACCENT_LIGHT);
			char size[32] = "", text[BROWSER_NAME + 8];
			if (!e->dir)
				browser_size_text(e->size, size, sizeof size);
			const float size_w = size[0] ? ImGui::CalcTextSize(size).x + 12 : 0;
			dl->AddText(snap(ImVec2(at.x + 26, at.y + (BROWSE_ROW - ImGui::GetFontSize()) / 2)),
				    disabled ? MUTED : INK, fit(text, sizeof text, e->name, w - 32 - size_w, 6));
			if (size[0])
				dl->AddText(snap(ImVec2(at.x + w - size_w + 4, at.y + (BROWSE_ROW - ImGui::GetFontSize()) / 2)),
					    MUTED, size);
			ImGui::PopID();
		}
		u->browser_scroll = false;
		if (!b->count) {
			ImGui::SetCursorPos(ImVec2(10, 8));
			ImGui::TextDisabled(b->recent_view ? "Nothing used lately is still there" : "This folder is empty");
		}
		if (open >= 0)
			browser_open_entry(b, open);
	}
	ImGui::EndChild();
	ImGui::PopStyleVar(2);
	ImGui::PopStyleColor();

	/* the name of a file to be made */
	if (b->kind == BROWSER_SAVE) {
		ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 2);
		ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (BUTTON_HEIGHT - ImGui::GetFontSize()) / 2);
		ImGui::TextUnformatted("Name:");
		ImGui::SameLine();
		ImGui::SetCursorPosY(ImGui::GetCursorPosY() - (BUTTON_HEIGHT - ImGui::GetFontSize()) / 2);
		if (text_field("##name", b->name, sizeof b->name, BROWSE_WIDTH - 52))
			browser_choose(b);
	}

	/* what went wrong, or what's asked */
	char note[BROWSER_NAME + 80];
	if (browser_asks_replace(b)) {
		snprintf(note, sizeof note, "\"%s\" is there already. Replace it?", b->name);
	} else if (b->error[0]) {
		snprintf(note, sizeof note, "%s", b->error);
	} else if (b->truncated) {
		snprintf(note, sizeof note, "Only the first %d are shown.", BROWSER_ENTRIES);
	} else {
		note[0] = '\0';
	}
	/* (a line is kept for it, whatever it says, so that the box doesn't change as it comes and goes) */
	ImGui::PushStyleColor(ImGuiCol_Text, b->error[0] ? MISSING : INK);
	char shown[BROWSER_NAME + 160];
	ImGui::TextUnformatted(note[0] ? fit(shown, sizeof shown, note, BROWSE_WIDTH, 44) : " ");
	ImGui::PopStyleColor();
	if (note[0])
		tip(note);
	ImGui::Dummy(ImVec2(0, 2));
	const float width = 92, choose = 104;
	if (button("Cancel", width))
		browser_cancel(b);
	ImGui::SameLine(0, 18);
	ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (BUTTON_HEIGHT - (ImGui::GetFontSize() + 6)) / 2);
	bool hidden = b->show_hidden;
	if (checkbox("Show hidden files", &hidden))
		browser_hidden(b, hidden);
	ImGui::SameLine(0, 0);
	ImGui::SetCursorPosY(ImGui::GetCursorPosY() - (BUTTON_HEIGHT - (ImGui::GetFontSize() + 6)) / 2);
	ImGui::SetCursorPosX(ImGui::GetStyle().WindowPadding.x + BROWSE_WIDTH - choose);
	ImGui::BeginDisabled(!browser_can_choose(b));
	if (button(browser_button(b), choose, dialog ? &none : keys))
		browser_choose(b);
	ImGui::EndDisabled();
	ImGui::EndDisabled();
	end_box();
	if (dialog)
		browser_new_folder_box(u, b, keys);
}

/* The New Disk box: how big and which format, then where (the host's chooser) */
static void launch_new_disk(struct ui *u, const struct keys *keys)
{
	const float label = 60;
	begin_box("Blue: new disk", "New Disk");
	ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 4);
	text_wrapped("Makes an empty disk image, for Mac OS to be installed on from a Mac OS CD. It's as big as it's "
		     "made, but takes only what Mac OS writes on it.", 400);
	ImGui::Dummy(ImVec2(0, 6));
	const float x0 = ImGui::GetCursorPosX();
	int chosen = launch_radios("Size:", launch_size_names, LAUNCH_SIZES, (int)u->new_size, label);
	if (chosen >= 0)
		u->new_size = (unsigned)chosen;
	const float y = ImGui::GetCursorPosY() + 4;
	ImGui::SetCursorPos(ImVec2(x0 + label, y + (BUTTON_HEIGHT - ImGui::GetFontSize() - 6) / 2));
	if (radio("##size-other", "Other:", u->new_size == LAUNCH_SIZES))
		u->new_size = LAUNCH_SIZES;
	ImGui::SameLine(0, 8);
	ImGui::SetCursorPosY(y);
	char was[sizeof u->new_other];
	memcpy(was, u->new_other, sizeof was);
	bool returned = false;
	text_field("##size-gb", u->new_other, sizeof u->new_other, 64, false, false, &returned);
	if (strcmp(was, u->new_other))
		u->new_size = LAUNCH_SIZES;
	ImGui::SameLine(0, 6);
	line_text_at(ImGui::GetCursorPosX(), y);
	ImGui::Text("GB (up to %u)", LAUNCH_MAX_GB);
	ImGui::SetCursorPos(ImVec2(x0, y + BUTTON_HEIGHT + 8));

	static const char *const formats[] = { "Mac OS Extended", "Mac OS Standard" };
	chosen = launch_radios("Format:", formats, 2, u->new_standard ? 1 : 0, label);
	if (chosen >= 0)
		u->new_standard = chosen == 1;
	const int mb = u->new_size < LAUNCH_SIZES ? (int)launch_sizes[u->new_size] : typed_mb(u->new_other);
	char why[200];
	if (!u->new_standard) {
		snprintf(why, sizeof why, "HFS+, for Mac OS 8.1 and later: small files take little room, and Resize... "
			 "makes the disk bigger later.");
	} else {
		/* (HFS has at most 65535 allocation blocks: a big volume's are big, and every file takes one at least) */
		uint64_t block = mb > 0 ? ((((uint64_t)mb << 20) / 512 + 65534) / 65535) * 512 : 512;
		char each[32];
		if (block < 1024)
			snprintf(each, sizeof each, "%u bytes", (unsigned)block);
		else if (block < (1u << 20))
			snprintf(each, sizeof each, "%g KB", (double)block / 1024);
		else
			size_text(each, sizeof each, block);
		snprintf(why, sizeof why, "HFS, as every Mac OS reads: on a disk this big, every file takes %s at "
			 "least, and the disk can't be made bigger.", each);
	}
	ImGui::SetCursorPosX(x0 + label);
	ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
	text_wrapped(why, 400 - label);
	ImGui::PopStyleColor();
	ImGui::Dummy(ImVec2(0, 8));
	const bool ok = mb > 0 && (u->new_standard || mb >= 20);
	const float width = 86, gap = 12;
	ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 400 - 2 * width - gap);
	if (button("Cancel", width))
		u->new_disk = false;
	ImGui::SameLine(0, gap);
	ImGui::BeginDisabled(!ok);
	if (button("Create" ELLIPSIS, width, ok ? keys : nullptr) || (ok && returned)) {
		u->new_disk = false;
		launch(u, UI_LAUNCH_NEW_DISK, u->new_standard ? 0 : 1, mb);
	}
	ImGui::EndDisabled();
	if (!ok)
		tip(mb > 0 ? "A Mac OS Extended disk is 20 MB or more" : "Type a size in gigabytes, up to 128");
	ImGui::SetItemDefaultFocus();
	end_box();
}

/* The Resize Disk box: a drive's disk image, made bigger */
static void launch_resize(struct ui *u, const struct ui_launcher *l, const struct keys *keys)
{
	const struct ui_launch_item *d = u->resize_drive < l->drives ? &l->drive[u->resize_drive] : nullptr;
	if (!d || d->cdrom || !d->size || d->busy) {
		u->resizing = false;
		return;
	}
	char text[600], now[32];
	size_text(now, sizeof now, d->size);
	begin_box("Blue: resize disk", "Resize Disk");
	ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 4);
	snprintf(text, sizeof text, "Makes %s bigger, and its volume with it: Mac OS has the room the next time it "
		 "starts up. Only a Mac OS Extended (HFS+) volume grows, and a disk can't be made smaller.", d->name);
	text_wrapped(text, 400);
	ImGui::Dummy(ImVec2(0, 6));
	const float label = 76, x0 = ImGui::GetCursorPosX(), y = ImGui::GetCursorPosY();
	line_text_at(x0, y);
	ImGui::TextUnformatted("Now:");
	line_text_at(x0 + label, y);
	ImGui::TextUnformatted(now);
	const float y2 = y + BUTTON_HEIGHT + 6;
	line_text_at(x0, y2);
	ImGui::TextUnformatted("New size:");
	ImGui::SetCursorPos(ImVec2(x0 + label, y2));
	bool returned = false;
	text_field("##resize-gb", u->resize_text, sizeof u->resize_text, 80, ImGui::IsWindowAppearing(), true, &returned);
	ImGui::SameLine(0, 6);
	line_text_at(ImGui::GetCursorPosX(), y2);
	ImGui::Text("GB (up to %u)", LAUNCH_MAX_GB);
	ImGui::SetCursorPos(ImVec2(x0, y2 + BUTTON_HEIGHT + 10));
	const int mb = typed_mb(u->resize_text);
	const bool ok = mb > 0 && ((uint64_t)mb << 20) > d->size;
	const float width = 86, gap = 12;
	ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 400 - 2 * width - gap);
	if (button("Cancel", width))
		u->resizing = false;
	ImGui::SameLine(0, gap);
	ImGui::BeginDisabled(!ok);
	if (button("Resize", width, ok ? keys : nullptr) || (ok && returned)) {
		u->resizing = false;
		launch(u, UI_LAUNCH_RESIZE, (int)u->resize_drive, mb);
	}
	ImGui::EndDisabled();
	if (!ok)
		tip(mb > 0 ? "Bigger than it is now" : "Type a size in gigabytes, up to 128");
	end_box();
}

/*
 * The startup files, NVRAM and the modem's phone book. Each is a path to type, choose or clear.
 */
static void launch_file(struct ui *u, const struct ui_launcher *l, unsigned k)
{
	static const char *const names[UI_FILES] = { "Startup ROM file", "Mac OS's settings file", "Modem phone book", "System Enabler" };
	static const char *const help[UI_FILES] = {
		"Leave blank to use the ROM on the startup disk.",
		"NVRAM stores the startup disk, time zone and volume.",
		"One number per line: NUMBER HOST:PORT.",
		"Use the original MacBinary (.bin) file. Leave blank if the System Folder already has the enabler.",
	};
	const bool compact = l->on[UI_SWITCH_OLD_WORLD] && k != UI_FILE_PHONEBOOK;
	const char *label = compact && k == UI_FILE_ROM ? "Startup ROM (patched 1.7.1)" : names[k];
	if (strcmp(l->file[k], u->file_seen[k])) {      /* (the machine's changed: the field follows it) */
		snprintf(u->file_seen[k], sizeof u->file_seen[k], "%s", l->file[k]);
		snprintf(u->file_text[k], sizeof u->file_text[k], "%s", l->file[k]);
	}
	ImGui::PushID((int)k);
	const float choose = 108, clear = 76, y = ImGui::GetCursorPosY();
	line_text_at(ImGui::GetCursorPosX(), ImGui::GetCursorPosY());
	ImGui::TextUnformatted(label);
	if (compact)
		tip(k == UI_FILE_ROM ? "Choose a New World Mac OS ROM compatible with the original iMac G3. "
		                       "Patched 1.7.1 was tested with System 7.1.2, 7.5.3 and Mac OS 8.1." : help[k]);
	ImGui::SameLine();
	ImGui::SetCursorPosY(ImGui::GetCursorPosY() - (BUTTON_HEIGHT - ImGui::GetFontSize()) / 2);
	const float gap = k == UI_FILE_PHONEBOOK ? 8 : 16;
	ImGui::SetCursorPosX(ImGui::GetCursorPosX() + page_width() - choose - clear - gap -
			     ImGui::CalcTextSize(label).x - ImGui::GetStyle().ItemSpacing.x);
	if (button("Choose" ELLIPSIS, choose))
		launch(u, UI_LAUNCH_CHOOSE_FILE, (int)k);
	ImGui::SameLine(0, gap);
	ImGui::SetCursorPosY(y);
	ImGui::BeginDisabled(!l->file[k][0] && !u->file_text[k][0]);
	if (button("Clear", clear)) {
		u->file_text[k][0] = '\0';
		launch(u, UI_LAUNCH_SET_FILE, (int)k);
	}
	ImGui::EndDisabled();
	if (l->file_missing[k])
		ImGui::PushStyleColor(ImGuiCol_Text, MISSING);
	if (text_field("##file", u->file_text[k], sizeof u->file_text[k], page_width()))
		launch(u, UI_LAUNCH_SET_FILE, (int)k, 0, u->file_text[k]);
	if (l->file_missing[k])
		ImGui::PopStyleColor();
	if (compact && k == UI_FILE_ENABLER)
		ImGui::TextDisabled("%s", l->enabler_hint);
	else if (!compact)
		ImGui::TextDisabled("%s", l->file_missing[k] ? "It isn't there: choose another, or clear it." : help[k]);
	ImGui::PopID();
}

/* About Blue: version, licence and links */
static void about_box(struct ui *u, const struct keys *keys)
{
	const float width = 380;
	begin_box("Blue: about", "About Blue");
	ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 6);
	void *tex = icon(u);
	const float top = ImGui::GetCursorPosY();
	const float x = ImGui::GetCursorPosX() + (tex ? 1.5f * ICON + 16 : 0);
	if (tex) {
		const ImVec2 a = snap(ImGui::GetCursorScreenPos());
		ImGui::GetWindowDrawList()->AddImage((ImTextureID)(intptr_t)tex, a, ImVec2(a.x + 1.5f * ICON, a.y + 1.5f * ICON),
						     ImVec2(0, 0), ImVec2(1, 1), col(WHITE));
	}
	ImGui::SetCursorPos(ImVec2(x, top + 10));
	ImGui::TextUnformatted("Blue");
	ImGui::SetCursorPos(ImVec2(x, top + 10 + ImGui::GetFontSize() + LINE_GAP));
	ImGui::TextDisabled("Version " BLUE_VERSION);
	ImGui::SetCursorPos(ImVec2(ImGui::GetStyle().WindowPadding.x, top + 1.5f * ICON + 6));
	ImGui::Dummy(ImVec2(width, 0));
	separator();
	ImGui::TextUnformatted("https://blue.tx.au/");
	ImGui::TextUnformatted("https://github.com/mcbridet/Blue");
	ImGui::TextDisabled("AGPL-3.0-only. No warranty. No Apple software included.");
	ImGui::TextDisabled("Credits: THIRD-PARTY-NOTICES.md");
	ImGui::Dummy(ImVec2(0, 6));
	ImGui::SetCursorPosX(ImGui::GetCursorPosX() + width - 92);
	if (button("OK", 92, keys))
		u->about = false;
	end_box();
}

/* ---- Network, Modem and USB & Serial ---- */

/* A port as it's typed: a number from 1 to 65535 */
static bool port_typed(const char *text)
{
	unsigned long v = 0;
	if (!text[0])
		return false;
	for (const char *p = text; *p; p++) {
		if (*p < '0' || *p > '9' || (v = v * 10 + (unsigned long)(*p - '0')) > 65535)
			return false;
	}
	return v >= 1;
}

#define DEVICE_ROW 21.0f                /* a row of the lists: the forwarded ports', and the USB devices' */

/* Beginning and end of a list in a box of its own, rows touching, `rows` tall (the children's own scroll beyond) */
static void device_list_begin(const char *id, float rows, float row)
{
	const float width = page_width();
	ImGui::PushStyleColor(ImGuiCol_ChildBg, WHITE);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
	ImGui::BeginChild(id, ImVec2(width, rows * row + 2), ImGuiChildFlags_Borders | ImGuiChildFlags_NavFlattened);
}

static void device_list_end(void)
{
	ImGui::EndChild();
	ImGui::PopStyleVar(2);
	ImGui::PopStyleColor();
}

/* A section's title at the left, and a button at the right on the same line (`width` wide) */
static bool device_heading(const char *title, const char *label, float width, bool off)
{
	const float pad = ImGui::GetStyle().WindowPadding.x;
	line_text_at(ImGui::GetCursorPosX(), ImGui::GetCursorPosY());
	ImGui::TextUnformatted(title);
	ImGui::SameLine();
	ImGui::SetCursorPosY(ImGui::GetCursorPosY() - (BUTTON_HEIGHT - ImGui::GetFontSize()) / 2);
	ImGui::SetCursorPosX(pad + page_width() - width);
	ImGui::BeginDisabled(off);
	bool pressed = button(label, width);
	ImGui::EndDisabled();
	return pressed;
}

/* "Serial port on", its device (typed, or chosen from what the host has) */
static void serial_row(struct ui *u, const struct ui_launcher *l)
{
	const float pad = ImGui::GetStyle().WindowPadding.x;
	const float choose = 92;
	line_text_at(ImGui::GetCursorPosX(), ImGui::GetCursorPosY());
	ImGui::TextUnformatted("Serial port on");
	ImGui::SameLine();
	ImGui::SetCursorPosY(ImGui::GetCursorPosY() - (BUTTON_HEIGHT - ImGui::GetFontSize()) / 2);
	ImGui::SetCursorPosX(pad + 112);
	if (text_field("##serial", u->serial_text, sizeof u->serial_text, page_width() - 112 - choose - 8))
		launch(u, UI_LAUNCH_SERIAL, 0, 0, u->serial_text);
	char about[700];
	snprintf(about, sizeof about, "%s%sThe Mac's serial port, where the iMac had its infrared port, is on this serial device of "
		 "your computer's (a USB serial adapter: /dev/cu.usbserial-1410, /dev/ttyUSB0), or \"pty\": a pseudo-terminal Blue makes "
		 "for other programs to open. For System 7, choose ImageWriter to print to PDF (Faster or Best, Automatic feed). "
		 "Empty: the Mac has no serial port. Takes effect when the Mac restarts",
		 l->serial_info, l->serial_info[0] ? "\n\n" : "");
	tip(about);
	ImGui::SameLine(0, 8);
	const ImVec2 at = ImGui::GetCursorScreenPos();
	ImGui::PushID("serial");
	if (button("Choose" ELLIPSIS, choose))
		ImGui::OpenPopup("##serials");
	tip("Choose what connects to the Mac's serial port");
	const float width = 330;
	ImGui::SetNextWindowPos(ImVec2(at.x + choose - width, at.y + BUTTON_HEIGHT));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 2));
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
	if (ImGui::BeginPopup("##serials", ImGuiWindowFlags_NoNav)) {
		struct row {
			const char *label, *spec;
		};
		row rows[UI_LAUNCH_SERIALS + 3];
		unsigned n = 0;
		rows[n++] = { "None: the Mac has no serial port", "" };
		rows[n++] = { "A pseudo-terminal (other programs open it)", "pty" };
		if (l->on[UI_SWITCH_OLD_WORLD])
			rows[n++] = { "ImageWriter to PDF (System 7)", "imagewriter" };
		for (unsigned k = 0; k < l->serials && k < UI_LAUNCH_SERIALS; k++)
			rows[n++] = { l->serial_name[k], l->serial_name[k] };
		bool chosen = false;
		for (unsigned k = 0; k < n; k++) {
			ImVec2 at_row;
			ImGui::PushID((int)k);
			const bool hovered = list_row("##serial", width, false, &at_row);
			ImDrawList *p = ImGui::GetWindowDrawList();
			if (hovered)
				p->AddRectFilled(at_row, ImVec2(at_row.x + width, at_row.y + BROWSE_ROW), ACCENT_LIGHT);
			if (!strcmp(rows[k].spec, l->serial)) {         /* (the one now: ticked) */
				const ImVec2 t[] = { ImVec2(at_row.x + 7, at_row.y + 9), ImVec2(at_row.x + 10, at_row.y + 12),
						     ImVec2(at_row.x + 15, at_row.y + 5) };
				p->AddPolyline(t, 3, ACCENT, 2.0f);
			}
			char text[UI_LAUNCH_SERIAL_PATH + 8];
			p->AddText(snap(ImVec2(at_row.x + 22, at_row.y + (BROWSE_ROW - ImGui::GetFontSize()) / 2)), INK,
				   fit(text, sizeof text, rows[k].label, width - 30, 6));
			if (hovered && ImGui::IsMouseClicked(0)) {
				launch(u, UI_LAUNCH_SERIAL, 0, 0, rows[k].spec);
				chosen = true;
			}
			ImGui::PopID();
		}
		if (chosen)
			ImGui::CloseCurrentPopup();
		ImGui::EndPopup();
	}
	ImGui::PopStyleVar(2);
	ImGui::PopID();
}

static void launch_network(struct ui *u, const struct ui_launcher *l)
{
	launch_switch(u, l, UI_SWITCH_NET, "Enable network", "Connect Mac OS to the network over Ethernet");
	if (l->running) {
		ImGui::SameLine();
		ImGui::TextDisabled("After restart");
	}
	separator();
	/* the host's ports that go to the Mac's, so that Mac OS can serve */
	if (device_heading("Ports forwarded to the Mac", "Add" ELLIPSIS, 92, l->forwards >= UI_LAUNCH_FORWARDS)) {
		u->dialog = u->DIALOG_FORWARD;
		u->forward_kind = 0;
		snprintf(u->forward_host, sizeof u->forward_host, "8080");
		snprintf(u->forward_guest, sizeof u->forward_guest, "80");
		u->forward_any = false;
	}
	tip("A connection to a port of your computer goes on to the Mac, so that Mac OS can serve: a web server, FTP, "
	    "file sharing over IP. They take effect at once in a Mac that's running");
	device_list_begin("##forwards", 4, DEVICE_ROW);
	{
		const float w = ImGui::GetContentRegionAvail().x;
		if (!l->forwards) {
			ImGui::SetCursorPos(ImVec2(10, 7));
			ImGui::TextDisabled("No ports forwarded");
		}
		for (unsigned k = 0; k < l->forwards; k++) {
			const struct ui_launch_forward *f = &l->forward[k];
			char text[96], who[64];
			const ImVec2 at = ImGui::GetCursorScreenPos();
			ImGui::PushID((int)k);
			ImGui::Dummy(ImVec2(w, DEVICE_ROW));
			snprintf(text, sizeof text, "%s %u to Mac port %u", f->udp ? "UDP" : "TCP", f->host_port, f->guest_port);
			snprintf(who, sizeof who, "%s", !strcmp(f->address, "127.0.0.1") ? "this computer only" :
				 !strcmp(f->address, "0.0.0.0") ? "any computer" : f->address);
			ImDrawList *dl = ImGui::GetWindowDrawList();
			const float ty = at.y + (DEVICE_ROW - ImGui::GetFontSize()) / 2;
			dl->AddText(snap(ImVec2(at.x + 10, ty)), INK, text);
			dl->AddText(snap(ImVec2(at.x + 212, ty)), MUTED, who);
			ImGui::SetCursorScreenPos(ImVec2(at.x + w - 74, at.y + (DEVICE_ROW - BUTTON_HEIGHT) / 2));
			if (button("Remove", 68))
				launch(u, UI_LAUNCH_FORWARD_REMOVE, (int)k);
			ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + DEVICE_ROW));
			ImGui::PopID();
		}
	}
	device_list_end();

	/* how the Mac's network is */
	ImGui::Dummy(ImVec2(0, 2));
	ImGui::PushStyleColor(ImGuiCol_Text, l->net_problem ? MISSING : MUTED);
	text_wrapped(l->net_info, page_width());
	ImGui::PopStyleColor();
}

static void launch_modem(struct ui *u, const struct ui_state *s, const struct ui_launcher *l)
{
	const float pad = ImGui::GetStyle().WindowPadding.x;
	launch_switch(u, l, UI_SWITCH_MODEM, "Internal modem", "Dial an internet address with ATDT host:port");
	if (s->modem)
		text_wrapped(s->modem, page_width());
	separator();
	launch_file(u, l, UI_FILE_PHONEBOOK);
	separator();
	if (strcmp(l->modem_listen, u->listen_seen)) {          /* (the machine's changed: the field follows it) */
		snprintf(u->listen_seen, sizeof u->listen_seen, "%s", l->modem_listen);
		snprintf(u->listen_text, sizeof u->listen_text, "%s", l->modem_listen);
	}
	/* the modem answers calls on a port of the host's (set when the Mac starts) */
	line_text_at(ImGui::GetCursorPosX(), ImGui::GetCursorPosY());
	ImGui::TextUnformatted("Incoming calls on");
	ImGui::SameLine();
	ImGui::SetCursorPosY(ImGui::GetCursorPosY() - (BUTTON_HEIGHT - ImGui::GetFontSize()) / 2);
	ImGui::SetCursorPosX(pad + 134);
	if (text_field("##listen", u->listen_text, sizeof u->listen_text, 150))
		launch(u, UI_LAUNCH_MODEM_LISTEN, 0, 0, u->listen_text);
	tip("A connection to this port of your computer is a call to the Mac's modem: it rings (ATA, or S0 answers). A "
	    "port, or ADDRESS:PORT (127.0.0.1:2323: this computer only); empty: none. Takes effect when the Mac restarts");
	beside_buttons();
	ImGui::TextDisabled("a port, or address:port");

	ImGui::TextDisabled("Leave blank to ignore incoming calls.");
}

static void launch_usb_list(struct ui *u, const struct ui_launcher *l)
{
	/* the host's USB devices the Mac connects when it starts (and now, in a run) */
	if (device_heading("Connect at startup", "Refresh", 92, false))
		launch(u, UI_LAUNCH_USB_REFRESH);
	tip("The host's USB devices, listed again. A device ticked is connected to one of the Mac's two USB ports each time it "
	    "starts (in real time), if it's plugged in then; in a Mac that's running, at once");
	device_list_begin("##usbs", 6, DEVICE_ROW - 3);
	{
		const float w = ImGui::GetContentRegionAvail().x, row = DEVICE_ROW - 3;
		if (!l->usbs) {
			ImGui::SetCursorPos(ImVec2(10, 6));
			ImGui::PushTextWrapPos(w - 10);
			ImGui::TextDisabled("%s", l->usb_why[0] ? l->usb_why : "No USB devices are plugged in to your computer.");
			ImGui::PopTextWrapPos();
		}
		for (unsigned k = 0; k < l->usbs; k++) {
			const struct ui_launch_usb *d = &l->usb[k];
			ImVec2 at;
			ImGui::PushID((int)k);
			const bool off = !d->saved && d->why_not[0];
			at = ImGui::GetCursorScreenPos();
			ImDrawList *dl = ImGui::GetWindowDrawList();
			ImGui::BeginDisabled(off);
			if (ImGui::InvisibleButton("##usb", ImVec2(w, row), ImGuiButtonFlags_EnableNav))
				launch(u, UI_LAUNCH_USB_SET, 0, !d->saved, d->spec);
			const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
			if (!off && (hovered || (ImGui::IsItemFocused() && ImGui::GetIO().NavVisible)))
				dl->AddRectFilled(at, ImVec2(at.x + w, at.y + row), ACCENT_LIGHT);
			ImGui::EndDisabled();
			check_square(dl, snap(ImVec2(at.x + 8, at.y + (row - BOX) / 2)), d->saved, false, hovered && !off);
			char shown[128], about[96];
			const float ty = at.y + (row - ImGui::GetFontSize()) / 2;
			snprintf(about, sizeof about, "%s%s%s", d->about, d->about[0] && (d->connected || !d->present) ? ", " : "",
				 d->connected ? "connected now" : !d->present ? "not plugged in" : "");
			const float about_w = ImGui::CalcTextSize(about).x;
			dl->AddText(snap(ImVec2(at.x + 28, ty)), off ? PLATINUM_DARKER : INK,
				    fit(shown, sizeof shown, d->name, w - 28 - about_w - 24, 8));
			dl->AddText(snap(ImVec2(at.x + w - about_w - 10, ty)), MUTED, about);
			ImGui::PopID();
			if (hovered && (d->why_not[0] || d->password))
				tip(d->why_not[0] ? d->why_not : "macOS's own driver has this device: connecting it asks for an "
				    "administrator's password (when the Mac starts, if it's ticked)");
		}
	}
	device_list_end();

	if (l->running)
		ImGui::TextDisabled("For this run only, use F12 > USB Devices.");
}

static void launch_usb(struct ui *u, const struct ui_launcher *l)
{
	if (!u->devices_shown) {                /* also refreshes serial ports */
		u->devices_shown = true;
		launch(u, UI_LAUNCH_USB_REFRESH);
	}
	if (strcmp(l->serial, u->serial_seen)) {
		snprintf(u->serial_seen, sizeof u->serial_seen, "%s", l->serial);
		snprintf(u->serial_text, sizeof u->serial_text, "%s", l->serial);
	}
	if (l->usb_disabled) {
		ImGui::TextDisabled("USB passthrough requires Mac OS 8.1 or later.");
		if (device_heading("Serial devices", "Refresh", 92, false))
			launch(u, UI_LAUNCH_USB_REFRESH);
	} else {
		if (l->on[UI_SWITCH_OLD_WORLD])
			ImGui::TextDisabled("Mac OS 8.1 requires USB extensions.");
		launch_usb_list(u, l);
	}
	separator();
	serial_row(u, l);
	if (l->running)
		ImGui::TextDisabled("Serial port changes take effect after restart.");
	if (l->serial_info[0]) {
		ImGui::PushStyleColor(ImGuiCol_Text, l->serial_problem ? MISSING : MUTED);
		text_wrapped(l->serial_info, page_width());
		ImGui::PopStyleColor();
	}
}

/* A disclosure triangle and its label share one keyboard stop. */
static bool disclosure(const char *label, bool open)
{
	const ImVec2 at = ImGui::GetCursorScreenPos();
	const ImVec2 end(at.x + 18 + ImGui::CalcTextSize(label).x, at.y + 18);
	if (ImGui::InvisibleButton(label, ImVec2(end.x - at.x, 18), ImGuiButtonFlags_EnableNav))
		open = !open;
	ImDrawList *dl = ImGui::GetWindowDrawList();
	const ImU32 color = col(ImGui::IsItemHovered() ? ACCENT : MUTED);
	if (open)
		dl->AddTriangleFilled(ImVec2(at.x, at.y+5), ImVec2(at.x+11, at.y+5), ImVec2(at.x+5, at.y+14), color);
	else
		dl->AddTriangleFilled(ImVec2(at.x+2, at.y+3), ImVec2(at.x+11, at.y+9), ImVec2(at.x+2, at.y+15), color);
	dl->AddText(ImVec2(at.x + 18, at.y + 3), col(INK), label);
	focus_ring(dl, at, end, 2, 1);
	return open;
}

static void launch_startup(struct ui *u, const struct ui_launcher *l)
{
	const unsigned rams = sizeof launch_rams / sizeof launch_rams[0];
	char ram[sizeof launch_rams / sizeof launch_rams[0]][16];
	const char *ram_names[sizeof launch_rams / sizeof launch_rams[0]];
	int ram_on = -1;
	for (unsigned k = 0; k < rams; k++) {
		snprintf(ram[k], sizeof ram[k], "%u", launch_rams[k]);
		ram_names[k] = ram[k];
		if (launch_rams[k] == l->ram_mb)
			ram_on = (int)k;
	}
	/* Share the first control column and spread the choices across the available width. */
	const float width = page_width(), label = width >= 440 ? 120 : 100;
	float free_width = width - label;
	for (unsigned k = 0; k < rams; k++)
		free_width -= BOX + 6 + ImGui::CalcTextSize(ram_names[k]).x;
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8, 6));
	int chosen = launch_radios("Memory (MB):", ram_names, rams, ram_on, label, floorf(free_width / (rams - 1)));
	if (chosen >= 0)
		launch(u, UI_LAUNCH_RAM, 0, (int)launch_rams[chosen]);
	if (ram_on < 0)
		ImGui::TextDisabled("(%u MB, as it was set)", l->ram_mb);
	static const char *const processors[] = { "G3 (750)", "G4 (7400, AltiVec)" };
	chosen = launch_radios("Processor:", processors, 2, l->on[UI_SWITCH_G4], label, 40);
	if (chosen >= 0)
		launch(u, UI_LAUNCH_SWITCH, UI_SWITCH_G4, chosen);
	separator();
	launch_switch(u, l, UI_SWITCH_NVRAM, "Keep Mac OS's settings between runs",
		      "Remember the startup disk, time zone, volume and other NVRAM settings");
	launch_switch(u, l, UI_SWITCH_SKIP_LAUNCHER, "Start this Mac as Blue opens",
		      "Skip the launcher. Use F12 to open Settings while the Mac is running");
	launch_switch(u, l, UI_SWITCH_OLD_WORLD, "Old World Mode (System 7.1 - 8.1)",
		      "Experimental. Use patched Mac OS ROM 1.7.1 for System 7 or retail Mac OS 8.1. System 7 also needs System Enabler 356.");
	separator();
	int preset = cpu_throttle(l->throttle_mhz, "Approximate speed for 68k and PowerPC apps after startup. F12 overrides it until restart.", label);
	if (preset >= 0)
		launch(u, UI_LAUNCH_THROTTLE, 0, (int)cpu_presets[preset].mhz);
	const float gap = floorf((width - 3 * (BOX + 7) - ImGui::CalcTextSize("JIT Compilation").x -
		ImGui::CalcTextSize("Fast Memory").x - ImGui::CalcTextSize("Loop Optimisation").x) / 2);
	const float second = ImGui::GetCursorPosX() + BOX + 7 + ImGui::CalcTextSize("JIT Compilation").x + gap;
	launch_switch(u, l, UI_SWITCH_FAST_START, "Fast Start", "Shorten startup waits until the Finder is ready.");
	ImGui::SameLine(second);
	launch_switch(u, l, UI_SWITCH_IDLE_SLEEP, "Idle Sleep", "Reduce host CPU use while Mac OS is idle.");
	launch_switch(u, l, UI_SWITCH_JIT, "JIT Compilation", "Translate PowerPC code for faster execution. Turn off to troubleshoot with the slower interpreter.");
	ImGui::SameLine(second);
	const bool jit = l->on[UI_SWITCH_JIT];
	ImGui::BeginDisabled(!jit);
#ifdef __HAIKU__
	ImGui::BeginDisabled();
	bool no_fast_memory = false;
	checkbox("Fast Memory", &no_fast_memory);
	ImGui::EndDisabled();
	tip("Haiku checks each memory access directly.");
#else
	launch_switch(u, l, UI_SWITCH_FAST_MEMORY, "Fast Memory", jit ? "Use host memory protection for faster PowerPC loads and stores." : "Requires JIT Compilation.");
#endif
	ImGui::SameLine(0, gap);
#if defined(__aarch64__) && (defined(__APPLE__) || defined(__linux__))
	launch_switch(u, l, UI_SWITCH_LOOP_OPTIMISATION, "Loop Optimisation", jit ? "Speed up table scans and byte copies in apps like StuffIt Expander." : "Requires JIT Compilation.");
#else
	ImGui::BeginDisabled();
	bool unavailable = false;
	checkbox("Loop Optimisation", &unavailable);
	ImGui::EndDisabled();
	tip("Requires an ARM64 host with Blue's PowerPC JIT.");
#endif
	ImGui::EndDisabled();
	separator();
	const bool old_world = l->on[UI_SWITCH_OLD_WORLD];
	const bool was_open = u->advanced;
	if (!old_world) {
		if (l->file_missing[UI_FILE_ROM] || (l->file[UI_FILE_ROM][0] && strcmp(l->file[UI_FILE_ROM], u->file_seen[UI_FILE_ROM])))
			u->advanced = true;
		u->advanced = disclosure("Advanced: ROM and NVRAM files", u->advanced);
	}
	if (old_world || u->advanced) {
		ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8, 4));
		launch_file(u, l, UI_FILE_ROM);
		if (old_world)
			launch_file(u, l, UI_FILE_ENABLER);
		launch_file(u, l, UI_FILE_NVRAM);
		if (!old_world && !was_open)
			ImGui::SetScrollHereY(1.0f);
		ImGui::PopStyleVar();
	} else if (l->file[UI_FILE_ROM][0]) {
		ImGui::TextDisabled("Using a custom startup ROM.");
	}
	ImGui::PopStyleVar();
}

/* A running Mac handles these controls directly. The launcher saves their startup values. */
static void live_switch(struct ui *u, const struct ui_launcher *l, enum ui_launch_switch which, bool value,
			enum ui_action action, const char *label, const char *why)
{
	if (!l->running) {
		launch_switch(u, l, which, label, why);
		return;
	}
	if (checkbox(label, &value))
		u->direct = action;
	tip(why);
}

static void launch_display(struct ui *u, const struct ui_state *s, const struct ui_launcher *l)
{
	static const char *const scales[] = { "Auto", "1" TIMES, "2" TIMES, "3" TIMES, "4" TIMES };
	const bool run = l->running;            /* (the window's own: changed as it is, not as it will be) */
	int chosen = launch_radios("Window scale:", scales, 5, run ? (int)s->scale : l->scale, 108);
	if (chosen >= 0 && run)
		u->direct = (enum ui_action)(UI_SCALE + chosen);
	else if (chosen >= 0)
		launch(u, UI_LAUNCH_SCALE, 0, chosen);
	tip("How many of your display's pixels make a Mac pixel. Auto picks the whole number that makes Mac OS about 80 "
	    "pixels to the inch, as a 1999 Mac's screen was");
	static const char integer_why[] = "When the window scales a screen that isn't its own size, keep to whole "
					  "multiples (crisp pixels; there may be a border)";
	static const char bar_why[] = "Lights for the disks, CD-ROMs, floppy drive and network, and the processor's "
				      "speed, below the screen";
	live_switch(u, l, UI_SWITCH_INTEGER_SCALE, s->integer, UI_INTEGER_SCALE, "Whole-number scaling only", integer_why);
	live_switch(u, l, UI_SWITCH_STATUS_BAR, s->status_bar > 0, UI_STATUS_BAR, "Status bar", bar_why);
	separator();
	const bool seamless = run ? s->seamless : l->on[UI_SWITCH_SEAMLESS];
	static const char *const modes[] = { "Mac desktop", "Seamless" };
	static const char *const hints[] = { "Show the Mac's desktop in Blue's window.",
		"Show Mac OS windows on your desktop. Requires Blue Enhancements." };
	for (int k = 0; k < 2; k++) {
		const char *why = run && k ? s->seamless_why_not : nullptr;
		ImGui::BeginDisabled(why && !seamless);
		if (radio(modes[k], modes[k], seamless == k) && seamless != k) {
			if (run)
				u->direct = UI_SEAMLESS;
			else
				launch(u, UI_LAUNCH_SWITCH, UI_SWITCH_SEAMLESS, k != 0);
		}
		ImGui::EndDisabled();
		tip(why ? why : hints[k]);
	}
	ImGui::TextDisabled("%s", hints[seamless]);
	if (l->gpu_disabled)
		return;
	separator();
	launch_switch(u, l, UI_SWITCH_GPU, "3D drawn by the graphics card",
		      l->on[UI_SWITCH_OLD_WORLD] ? "Use the GPU for QuickDraw 3D RAVE. Requires the Mac's QuickDraw 3D extensions." :
		      "Use the GPU for guest 3D and OpenGL when OpenGL 3.3 is available");
	if (run) {
		ImGui::SameLine();
		ImGui::TextDisabled("After restart");
	}
}

static void launch_sound(struct ui *u, const struct ui_state *s, const struct ui_launcher *l)
{
	launch_switch(u, l, UI_SWITCH_SOUND, "Play Mac OS sound", "Play the Mac's sound through your computer");
	if (l->running) {
		ImGui::SameLine();
		ImGui::TextDisabled("After restart");
	}
	separator();
	if (!l->running || s->mic) {
		live_switch(u, l, UI_SWITCH_MIC, s->mic_on, UI_MIC, "Sound input from the microphone",
			    "Allow Mac OS to record from your computer's microphone. When off, Mac OS records silence");
		ImGui::SameLine();
		ImGui::TextDisabled(l->running ? "All Macs, immediately" : "All Macs");
		ImGui::TextDisabled("Blue opens the microphone only while Mac OS records.");
		if (l->running)
			ImGui::Text("Microphone: %s", s->mic);
	} else {
		ImGui::TextDisabled("Microphone input is unavailable in this run.");
	}
}

static void launch_input(struct ui *u, const struct ui_state *s, const struct ui_launcher *l)
{
	launch_switch(u, l, UI_SWITCH_SWAP_OPTION_COMMAND, "Swap Option and Command",
		      "Swap the left pair and the right pair for this Mac. Blue's own shortcuts stay the same.");
	ImGui::TextDisabled("On a PC keyboard, Alt becomes Command and Windows becomes Option.");
	separator();
	const char *names[KEYBOARD_KINDS];
	for (int k = 0; k < KEYBOARD_KINDS; k++)
		names[k] = keyboard_kinds[k].label;
	int kind = dropdown("Keyboard:", "##keyboard", keyboard_index(l->keyboard), names, KEYBOARD_KINDS,
			    "The Apple keyboard Mac OS finds as it starts up");
	if (kind >= 0)
		launch(u, UI_LAUNCH_KEYBOARD, 0, keyboard_kinds[kind].handler);
	if (l->running) {
		ImGui::SameLine();
		ImGui::TextDisabled("After restart");
	}
	ImGui::TextDisabled("International keyboards have one more key, next to the left Shift.");
	separator();
	if (!l->running || s->has_right_click) {
		live_switch(u, l, UI_SWITCH_RIGHT_CLICK, s->right_click, UI_RIGHT_CLICK, "Right button as a Control-click",
			    "Use a right click or two-finger click for Mac OS contextual menus");
		ImGui::SameLine();
		ImGui::TextDisabled("All Macs");
		ImGui::TextDisabled("Turn off to use the second mouse button in games.");
	}
	separator();
	if (!l->running) {
		ImGui::TextUnformatted("Game controllers and mouse capture");
		text_wrapped("Press F12 while the Mac runs to map controller buttons or capture the mouse for games.", page_width());
		return;
	}
	bool captured = s->mouse == UI_MOUSE_CAPTURED;
	ImGui::BeginDisabled(s->mouse == UI_MOUSE_FOLLOWS);
	if (checkbox("Capture the mouse", &captured))
		u->direct = captured ? UI_CAPTURE_MOUSE : UI_RELEASE_MOUSE;
	ImGui::EndDisabled();
	ImGui::SameLine();
	ImGui::TextDisabled("This run only");
	ImGui::TextDisabled("Available when the Mac hides its cursor. Ctrl+Alt (Control-Option) releases it.");
	if (s->pads) {
		separator();
		if (button("Controllers" ELLIPSIS, 0))
			u->direct = UI_PAD_MAPPINGS;
		text_wrapped(s->pads->count ? s->pads->names : "No controllers connected", page_width());
	}
}

/* The box that asks for a port to forward: tcp or udp, the host's port and the Mac's, and who may connect */
static void forward_dialog(struct ui *u, const struct keys *keys)
{
	static const char *const kinds[] = { "TCP", "UDP" };
	begin_box("Blue: forward a port", "Forward a Port");
	ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 4);
	text_wrapped("A connection to a port of your computer goes on to a port of the Mac, so that Mac OS can serve: a "
		     "web server on 80, FTP on 21, file sharing over IP on 548.", 380);
	ImGui::Dummy(ImVec2(0, 6));
	int chosen = launch_radios("Kind:", kinds, 2, (int)u->forward_kind, 150);
	if (chosen >= 0)
		u->forward_kind = (unsigned)chosen;
	ImGui::Dummy(ImVec2(0, 2));
	const float label = 150, field = 80;
	const float x0 = ImGui::GetCursorPosX(), y = ImGui::GetCursorPosY();
	line_text_at(x0, y);
	ImGui::TextUnformatted("Port on your computer:");
	ImGui::SetCursorPos(ImVec2(x0 + label + 8, y));
	text_field("##hostport", u->forward_host, sizeof u->forward_host, field);
	const float y2 = y + BUTTON_HEIGHT + 6;
	line_text_at(x0, y2);
	ImGui::TextUnformatted("Port on the Mac:");
	ImGui::SetCursorPos(ImVec2(x0 + label + 8, y2));
	text_field("##guestport", u->forward_guest, sizeof u->forward_guest, field);
	ImGui::SetCursorPos(ImVec2(x0, y2 + BUTTON_HEIGHT + 8));
	checkbox("Let other computers connect, not only this one", &u->forward_any);
	ImGui::Dummy(ImVec2(0, 6));
	const float width = 86, gap = 12;
	ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 380 - 2 * width - gap);
	if (button("Cancel", width))
		u->dialog = u->DIALOG_NONE;
	ImGui::SameLine(0, gap);
	const bool ok = port_typed(u->forward_host) && port_typed(u->forward_guest);
	ImGui::BeginDisabled(!ok);
	if (button("Add", width, keys) && ok) {
		char text[48];
		snprintf(text, sizeof text, "%s %s%s %s", u->forward_kind ? "udp" : "tcp", u->forward_any ? "0.0.0.0:" : "",
			 u->forward_host, u->forward_guest);
		launch(u, UI_LAUNCH_FORWARD_ADD, 0, 0, text);
		u->dialog = u->DIALOG_NONE;
	}
	ImGui::EndDisabled();
	end_box();
}

/*
 * The machine's name, above the pages: a menu of the machines to go to, and what to do with
 * them (a new one, a copy, another name, or none: asked about in a box). In a run it's only the name.
 */
static void machine_control(struct ui *u, const struct ui_launcher *l, float total)
{
	const float pad = ImGui::GetStyle().WindowPadding.x;
	const float width = 212;
	char shown[UI_MACHINE_NAME + 8];
	if (!l->machines_edit) {
		if (!l->machines)
			return;
		const char *label = fit(shown, sizeof shown, l->machine[0], width, 6);
		ImGui::SameLine(0, 0);
		ImGui::SetCursorPosX(pad + total - ImGui::CalcTextSize(label).x);
		ImGui::TextDisabled("%s", label);
		return;
	}
	ImGui::SameLine(0, 0);
	ImGui::SetCursorPosX(pad + total - width);
	ImGui::SetCursorPosY(ImGui::GetCursorPosY() - 2);
	const ImVec2 at = ImGui::GetCursorScreenPos();
	ImGui::PushID("machine");
	if (button(fit(shown, sizeof shown, l->machine[0], width - 34, 6), width))
		ImGui::OpenPopup("##machines");
	ImDrawList *dl = box_draw_list();                       /* (the pop-up's arrow) */
	dl->AddTriangleFilled(ImVec2(at.x + width - 20, at.y + 7), ImVec2(at.x + width - 10, at.y + 7),
			      ImVec2(at.x + width - 15, at.y + 13), col(INK));
	dl->PopClipRect();
	tip("The Mac to start: choose another, make a new one, or copy, rename or delete this one");
	ImGui::SetNextWindowPos(ImVec2(at.x, at.y + BUTTON_HEIGHT));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 2));
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
	if (ImGui::BeginPopup("##machines", ImGuiWindowFlags_NoNav)) {
		bool chosen = false;
		for (unsigned k = 0; k < l->machines; k++) {
			ImVec2 row;
			ImGui::PushID((int)k);
			const bool hovered = list_row("##machine", width, false, &row);
			ImDrawList *p = ImGui::GetWindowDrawList();
			if (hovered)
				p->AddRectFilled(row, ImVec2(row.x + width, row.y + BROWSE_ROW), ACCENT_LIGHT);
			if (k == 0) {                           /* (the one now: ticked) */
				const ImVec2 t[] = { ImVec2(row.x + 7, row.y + 9), ImVec2(row.x + 10, row.y + 12), ImVec2(row.x + 15, row.y + 5) };
				p->AddPolyline(t, 3, ACCENT, 2.0f);
			}
			char text[UI_MACHINE_NAME + 8];
			p->AddText(snap(ImVec2(row.x + 22, row.y + (BROWSE_ROW - ImGui::GetFontSize()) / 2)), INK,
				   fit(text, sizeof text, l->machine[k], width - 30, 6));
			if (hovered && ImGui::IsMouseClicked(0)) {
				if (k > 0)                      /* (the one that's the machine already: the menu just closes) */
					launch(u, UI_LAUNCH_MACHINE_SWITCH, 0, 0, l->machine[k]);
				chosen = true;
			}
			ImGui::PopID();
		}
		ImGui::Dummy(ImVec2(width, 3));
		const ImVec2 line = ImGui::GetCursorScreenPos();
		ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(line.x + 6, line.y), ImVec2(line.x + width - 6, line.y + hair()),
							  PLATINUM_DARK);
		ImGui::Dummy(ImVec2(width, 3));
		static const struct { const char *label; int dialog; } actions[] = {
			{ "New Machine" ELLIPSIS, 1 }, { "Duplicate" ELLIPSIS, 2 }, { "Rename" ELLIPSIS, 3 }, { "Delete" ELLIPSIS, 4 },
		};
		for (unsigned k = 0; k < 4; k++) {
			ImVec2 row;
			ImGui::PushID(100 + (int)k);
			const bool off = actions[k].dialog == 4 && l->machines < 2;      /* (nothing to be the Mac instead) */
			ImGui::BeginDisabled(off);
			const bool hovered = list_row("##action", width, false, &row);
			if (hovered && !off)
				ImGui::GetWindowDrawList()->AddRectFilled(row, ImVec2(row.x + width, row.y + BROWSE_ROW), ACCENT_LIGHT);
			ImGui::GetWindowDrawList()->AddText(snap(ImVec2(row.x + 22, row.y + (BROWSE_ROW - ImGui::GetFontSize()) / 2)),
							    col(INK), actions[k].label);
			if (hovered && ImGui::IsMouseClicked(0)) {
				u->dialog = (decltype(u->dialog))actions[k].dialog;
				u->dialog_focus = true;
				snprintf(u->dialog_text, sizeof u->dialog_text, "%s",
					 u->dialog == u->DIALOG_NEW ? "" :
					 u->dialog == u->DIALOG_DUPLICATE ? "" : l->machine[0]);
				if (u->dialog == u->DIALOG_DUPLICATE &&
				    snprintf(u->dialog_text, sizeof u->dialog_text, "%s copy", l->machine[0]) >= (int)sizeof u->dialog_text)
					u->dialog_text[sizeof u->dialog_text - 1] = '\0';      /* (a long name's copy is cut short) */
				chosen = true;
			}
			ImGui::EndDisabled();
			ImGui::PopID();
		}
		if (chosen)
			ImGui::CloseCurrentPopup();
		ImGui::EndPopup();
	}
	ImGui::PopStyleVar(2);
	ImGui::PopID();
}

/* The box that asks for a machine's name (new, a copy, another), or whether to delete it */
static void machine_dialog(struct ui *u, const struct ui_launcher *l, const struct keys *keys)
{
	static const struct {
		const char *title, *ok;
	} text[] = { { "", "" }, { "New Machine", "Create" }, { "Duplicate Machine", "Duplicate" },
		     { "Rename Machine", "Rename" }, { "Delete Machine", "Delete" } };
	const bool ask = u->dialog != u->DIALOG_DELETE;
	begin_box("Blue: machine", text[u->dialog].title);
	ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 4);
	char shown[UI_MACHINE_NAME + 8], message[200];
	bool go = false;
	if (ask) {
		snprintf(message, sizeof message, u->dialog == u->DIALOG_NEW ? "Name of the new machine, which has no drives yet:" :
			 u->dialog == u->DIALOG_DUPLICATE ? "Name of the copy of \"%s\" (with its settings and its own Mac OS settings):" :
			 "The name of \"%s\":", fit(shown, sizeof shown, l->machine[0], 240, 6));
		text_wrapped(message, 340);
		const bool focus = u->dialog_focus;
		u->dialog_focus = false;
		go = text_field("##machine", u->dialog_text, sizeof u->dialog_text, 340, focus, true);
	} else {
		snprintf(message, sizeof message, "Delete \"%s\"? Its disk images and other files aren't deleted, and another "
			 "machine is the Mac to start.", fit(shown, sizeof shown, l->machine[0], 240, 6));
		text_wrapped(message, 340);
	}
	ImGui::Dummy(ImVec2(0, 6));
	const float width = 96, gap = 12;
	ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 340 - 2 * width - gap);
	const int which = u->dialog;                    /* (Cancel ends the box after it's drawn: the OK button's label is this one's) */
	const bool cancel = button("Cancel", width);
	ImGui::SameLine(0, gap);
	ImGui::BeginDisabled(ask && !u->dialog_text[0]);
	go |= button(text[which].ok, width, keys);
	ImGui::EndDisabled();
	if (cancel) {
		u->dialog = u->DIALOG_NONE;
	} else if (go && (!ask || u->dialog_text[0])) {
		static const enum ui_launch_what what[] = { UI_LAUNCH_QUIT, UI_LAUNCH_MACHINE_NEW, UI_LAUNCH_MACHINE_DUPLICATE,
							    UI_LAUNCH_MACHINE_RENAME, UI_LAUNCH_MACHINE_DELETE };
		launch(u, what[which], 0, 0, ask ? u->dialog_text : nullptr);
		u->dialog = u->DIALOG_NONE;
	}
	end_box();
}

/* Little 20-point control panel icons. Draw at the window's density, like the buttons. */
static void page_icon(ImDrawList *dl, ImVec2 at, page which)
{
	const ImU32 glass = IM_COL32(141, 232, 251, 255), deep = IM_COL32(0, 87, 132, 255);
	const ImU32 green = IM_COL32(117, 229, 71, 255), amber = IM_COL32(255, 186, 49, 255);
	auto p = [at](float x, float y) { return ImVec2(at.x + x, at.y + y); };
	auto rect = [&](float x, float y, float w, float h, ImU32 color) {
		dl->AddRectFilled(p(x, y), p(x+w, y+h), col(color));
	};
	auto shell = [&](float x, float y, float w, float h, float r, ImU32 top, ImU32 bottom) {
		dl->AddRectFilled(p(x, y), p(x+w, y+h), col(INK), r);
		gradient(dl, p(x+1, y+1), p(x+w-1, y+h-1), top, bottom, r-1);
	};
	switch (which) {
	case DRIVES:
		shell(1, 3, 18, 14, 3, WHITE, PLATINUM_MID);
		shell(1, 10, 18, 7, 2, PLATINUM_LIGHT, PLATINUM_DARK);
		rect(4, 12, 9, 2, INK);
		rect(15, 13, 2, 2, green);
		break;
	case STARTUP:
	case DISPLAY:
		shell(5, 14, 10, 5, 2, PLATINUM_DARK, WHITE);
		shell(1, 1, 18, 16, which == STARTUP ? 6 : 2, WHITE, which == STARTUP ? ACCENT : PLATINUM_DARK);
		shell(3, 3, 14, 11, 3, which == STARTUP ? WHITE : glass, which == STARTUP ? glass : deep);
		if (which == STARTUP) {
			rect(7, 6, 1, 2, INK);
			rect(12, 6, 1, 2, INK);
			rect(8, 10, 4, 1, INK);
			rect(7, 9, 1, 1, INK);
			rect(12, 9, 1, 1, INK);
		} else {
			rect(5, 5, 7, 1, WHITE);
			rect(5, 6, 1, 3, WHITE);
		}
		rect(13, 14, 2, 1, green);
		break;
	case SOUND:
		shell(3, 1, 14, 18, 3, PLATINUM_LIGHT, PLATINUM_DARKER);
		dl->AddCircleFilled(p(10, 5), 2, col(INK));
		dl->AddCircleFilled(p(10, 12), 5, col(INK));
		dl->AddCircleFilled(p(10, 12), 4, col(MUTED));
		dl->AddCircleFilled(p(10, 12), 2, col(amber));
		break;
	case INPUT:
		dl->AddBezierCubic(p(10, 6), p(8, -2), p(16, 7), p(16, 0), col(MUTED), 1.5f);
		shell(3, 4, 14, 15, 7, glass, deep);
		shell(4, 4, 12, 8, 4, WHITE, PLATINUM_MID);
		rect(8, 14, 4, 1, glass);
		break;
	case NETWORK:
		rect(9, 4, 2, 6, MUTED);
		rect(4, 9, 12, 2, MUTED);
		for (int i = 4; i <= 15; i += 11) {
			rect(i, 11, 2, 4, MUTED);
			shell(i-3, 13, 8, 6, 1, glass, deep);
		}
		shell(6, 1, 9, 7, 1, WHITE, ACCENT);
		break;
	case USB_SERIAL:
		rect(9, 14, 3, 6, MUTED);
		shell(5, 1, 11, 9, 1, WHITE, PLATINUM_DARK);
		rect(7, 3, 2, 2, MUTED);
		rect(12, 3, 2, 2, MUTED);
		shell(3, 7, 15, 10, 3, glass, deep);
		for (int y = 10; y <= 14; y += 2)
			rect(7, y, 7, 1, HIGHLIGHT);
		break;
	case MODEM:
		shell(3, 6, 14, 12, 3, PLATINUM_LIGHT, PLATINUM_DARK);
		for (int y = 10; y <= 14; y += 2)
			for (int x = 6; x <= 12; x += 3)
				rect(x, y, 2, 1, INK);
		shell(1, 2, 18, 5, 2, glass, deep);
		shell(0, 4, 6, 5, 2, glass, deep);
		shell(14, 4, 6, 5, 2, glass, deep);
		break;
	case PAGE_COUNT: break;
	}
}

static const char *const pages[PAGE_COUNT] = {
	"Drives", "Mac & Startup", "Display", "Sound", "Input", "Network", "USB & Serial", "Modem"
};

/* Only the selection is a Tab stop. Up and Down move the selection within the list. */
static void sidebar(struct ui *u, const struct ui_launcher *l, float width, float row)
{
	ImDrawList *dl = ImGui::GetWindowDrawList();
	const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + width, a.y + PAGE_COUNT * row + 4);
	dl->AddRectFilled(a, b, col(WHITE));
	bevel(dl, a, b, col(PLATINUM_DARK), col(WHITE), 0);
	dl->AddRect(ImVec2(a.x+1, a.y+1), ImVec2(b.x-1, b.y-1), col(INK));
	const bool compact = width < 100;
	ImGui::BeginGroup();
	for (int k = 0; k < PAGE_COUNT; k++) {
		const ImVec2 pos(a.x + 2, a.y + 2 + k * row), end(b.x - 2, pos.y + row);
		ImGui::SetCursorScreenPos(pos);
		ImGui::PushItemFlag(ImGuiItemFlags_NoTabStop, u->launch_page != k);
		const bool pressed = ImGui::InvisibleButton(pages[k], ImVec2(width - 4, row), ImGuiButtonFlags_EnableNav);
		ImGui::PopItemFlag();
		const bool focused = ImGui::IsItemFocused() && ImGui::GetIO().NavVisible;
		if (pressed || focused)
			u->launch_page = (page)k;
		const bool selected = u->launch_page == k;
		if (selected)
			gradient(dl, pos, end, ACCENT, HIGHLIGHT, 0);
		else if (ImGui::IsItemHovered())
			dl->AddRectFilled(pos, end, col(ACCENT_LIGHT));
		page_icon(dl, snap(ImVec2(pos.x + 6, pos.y + (row - 20) / 2)), (page)k);
		if (compact)
			tip(pages[k]);
		else
			dl->AddText(snap(ImVec2(pos.x+32, pos.y+(row-FONT)/2)), col(selected ? WHITE : INK), pages[k]);
		if ((k == STARTUP && (l->file_missing[UI_FILE_ROM] || l->file_missing[UI_FILE_ENABLER])) ||
		    (k == MODEM && l->file_missing[UI_FILE_PHONEBOOK]))
			dl->AddCircleFilled(ImVec2(end.x-6, pos.y+row/2), 3, MISSING);
		if (focused)
			dl->AddRect(ImVec2(pos.x+2, pos.y+2), ImVec2(end.x-2, end.y-2), WHITE);
	}
	ImGui::EndGroup();
}

static float launcher_pages(struct ui *u, const struct ui_state *s, const struct ui_launcher *l)
{
	const ImVec2 display = ImGui::GetIO().DisplaySize;
	const float total = fminf(698, fmaxf(420, display.x - 44)), side = total >= 560 ? 136 : 36;
	const float row = floorf(fmaxf(24, fminf(39, (display.y - 184) / PAGE_COUNT)));
	const float top = ImGui::GetCursorPosY(), pad = ImGui::GetStyle().WindowPadding.x;
	if (void *tex = icon(u)) {
		const ImVec2 a = snap(ImGui::GetCursorScreenPos());
		ImGui::GetWindowDrawList()->AddImage((ImTextureID)(intptr_t)tex, a, ImVec2(a.x + ICON, a.y + ICON));
	}
	line_text_at(pad + 42, top + 6);
	ImGui::TextUnformatted(!l->running ? "Choose a Mac to start" : l->pending ? "Restart required" : "Mac settings");
	machine_control(u, l, total);
	ImGui::SetCursorPos(ImVec2(pad, top + ICON + 2));
	separator();
	ImGui::PushID("categories");
	sidebar(u, l, side, row);
	ImGui::PopID();
	ImGui::SameLine(0, 10);
	ImGui::SetCursorPosY(ImGui::GetCursorPosY() - 2);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(4, 4));
	const float pane = total - side - 10;
	if (pane < MIN_PANE)
		ImGui::SetNextWindowContentSize(ImVec2(MIN_PANE - 8, 0));
	ImGui::BeginChild(pages[u->launch_page], ImVec2(pane, row * PAGE_COUNT + 4),
			  ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_NavFlattened,
			  pane < MIN_PANE ? ImGuiWindowFlags_HorizontalScrollbar : 0);
	ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(HIGHLIGHT), "%s", pages[u->launch_page]);
	if (l->running) {
		static const char *const scope[PAGE_COUNT] = {
			"After restart", "After restart", "Changes immediately, except 3D", "",
			"Changes immediately", "Port forwarding changes immediately", "USB changes immediately", "After restart"
		};
		ImGui::SameLine();
		const char *note = scope[u->launch_page];
		if (u->launch_page == USB_SERIAL && l->usb_disabled)
			note = "After restart";
		if (u->launch_page == DISPLAY && l->gpu_disabled)
			note = "Changes immediately";
		ImGui::TextDisabled("%s", note);
	}
	separator();
	if (u->launch_page != USB_SERIAL)
		u->devices_shown = false;
	switch (u->launch_page) {
	case DRIVES: launch_drives(u, l); break;
	case STARTUP: launch_startup(u, l); break;
	case DISPLAY: launch_display(u, s, l); break;
	case SOUND: launch_sound(u, s, l); break;
	case INPUT: launch_input(u, s, l); break;
	case NETWORK: launch_network(u, l); break;
	case USB_SERIAL: launch_usb(u, l); break;
	case MODEM: launch_modem(u, s, l); break;
	case PAGE_COUNT: break;
	}
	ImGui::EndChild();
	ImGui::PopStyleVar();
	return total;
}

static void launcher_box(struct ui *u, const struct ui_state *s, const struct ui_launcher *l, const struct keys *keys)
{
	const struct keys none = { false, false };
	const bool run = l->running;
	/* (a prompt is in front of the launcher; the menu, and so Settings with it, is in front of a prompt) */
	const bool behind = s->prompt != nullptr && !run;

	/* (under a box that's over it, a click on it doesn't bring it up over that box) */
	const bool covered = behind || u->new_disk || u->resizing || u->dialog != u->DIALOG_NONE || u->about || browsing(s);
	begin_box(run ? "Blue: settings" : "Blue: launcher", run ? "Settings" : "Blue",
		  covered ? ImGuiWindowFlags_NoBringToFrontOnFocus : 0);
	ImGui::BeginDisabled(covered);
	tips_off = covered;
	const float total = launcher_pages(u, s, l);
	separator();
	if (run && l->armed && l->can_start) {
		text_wrapped("The Mac will restart with these settings when Mac OS shuts down.", total);
	} else if (run && !l->pending && l->can_start) {
		ImGui::TextUnformatted("Done returns to the pause menu.");
	} else {
		ImGui::PushStyleColor(ImGuiCol_Text, l->can_start ? INK : MISSING);
		text_wrapped(l->status, total);
		ImGui::PopStyleColor();
	}
	if (run && l->news[0])
		text_wrapped(l->news, total);
	ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + total);
	ImGui::TextDisabled("%s", l->kept);
	ImGui::PopTextWrapPos();
	if (ImGui::GetIO().DisplaySize.y >= 420)
		ImGui::Dummy(ImVec2(0, 6));
	if (run) {
		const float done = 92, now = 110, after = 170;
		if (button("Done", done, covered ? nullptr : keys))
			u->settings_open = false;
		ImGui::SameLine();
		ImGui::SetCursorPosX(ImGui::GetCursorPosX() + total - done - now - after -
				     3 * ImGui::GetStyle().ItemSpacing.x);
		ImGui::BeginDisabled(!l->pending || !l->can_start);
		if (button("Restart Now" ELLIPSIS, now))
			u->confirm = UI_LAUNCH;
		tip(!l->pending ? "Nothing chosen needs a restart" : !l->can_start ? l->status :
		    "Restarts the Mac straight away, with what's chosen: work not saved in Mac OS is lost");
		ImGui::SameLine();
		if (button("Shut Down and Apply", after))
			launch(u, UI_LAUNCH_APPLY_SHUTDOWN);
		tip(!l->pending ? "Nothing chosen needs a restart" : !l->can_start ? l->status :
		    "Recommended: let applications ask to save your work before the Mac restarts with these settings");
		ImGui::EndDisabled();
	} else {
		const float width = 92;
		const float pad = ImGui::GetStyle().WindowPadding.x, about = 116;
		if (button("Quit", width))
			launch(u, UI_LAUNCH_QUIT);
		ImGui::SameLine(0, 0);
		ImGui::SetCursorPosX(pad + (total - about) / 2);
		if (button("About Blue" ELLIPSIS, about))
			u->about = true;
		ImGui::SameLine(0, 0);
		ImGui::SetCursorPosX(pad + total - width);
		ImGui::BeginDisabled(!l->can_start);
		if (button("Start", width, l->can_start && !covered ? keys : &none))
			launch(u, UI_LAUNCH_START);
		ImGui::EndDisabled();
		tip(l->can_start ? "Starts the Mac up" : l->status);
	}
	ImGui::EndDisabled();
	tips_off = false;
	end_box(!covered);
	if (u->new_disk)
		launch_new_disk(u, behind ? &none : keys);
	if (u->resizing)
		launch_resize(u, l, behind ? &none : keys);
}

/* Only an explicit click or Space on the destructive button discards work. Return cancels. */
static enum ui_action confirm_power(struct ui *u, const struct ui_state *s, const struct keys *keys)
{
	backdrop(s);
	const bool off = u->confirm == UI_TURN_OFF, apply = u->confirm == UI_LAUNCH;
	begin_box("Blue: power", off ? "Turn Off" : "Restart");
	ImGui::TextUnformatted(off ? "Turn off the Mac immediately?" :
			       apply ? "Restart the Mac now with these settings?" : "Restart the Mac immediately?");
	text_wrapped("Mac OS won't shut down first. Unsaved work will be lost.", 360);
	separator();
	enum ui_action action = UI_NONE;
	if (button("Cancel", 96, keys))
		u->confirm = UI_NONE;
	ImGui::SetItemDefaultFocus();
	ImGui::SameLine(0, 20);
	if (button(off ? "Turn Off" : "Restart Now", 116)) {
		action = u->confirm;
		if (action == UI_LAUNCH)
			u->launch = { UI_LAUNCH_APPLY, 0, 0, "" };
		u->confirm = UI_NONE;
	}
	end_box();
	return action;
}

/* ---- the status bar ---------------------------------------------------------------- */

/* A speed in millions of instructions a second, as a clock's (one instruction a cycle) */
static void format_speed(char *out, size_t size, uint32_t mhz)
{
	if (!mhz)
		snprintf(out, size, " ");
	else if (mhz < 1000)
		snprintf(out, size, "%u MHz", (unsigned)mhz);
	else
		snprintf(out, size, "%.2f GHz", mhz / 1000.0);
}

/* A rate, in bytes a second (or bits, for networks), in thousands and so on */
static void format_rate(char *out, size_t size, uint64_t bytes, bool bits)
{
	static const char *const byte_units[] = { "B/s", "KB/s", "MB/s", "GB/s" };
	static const char *const bit_units[] = { "bps", "kbps", "Mbps", "Gbps" };
	double v = (double)bytes * (bits ? 8 : 1);
	int u = 0;
	for (; u < 3 && v >= 999.5; u++)
		v /= 1000;
	snprintf(out, size, u && v < 9.95 ? "%.1f %s" : "%.0f %s", v, (bits ? bit_units : byte_units)[u]);
}

#define BAR_TEXT 12.0f                  /* the status bar's text size, at its largest */
#define BAR_TEXT_MIN 10.0f              /* ... and its smallest, in narrow windows */

/* (on Platinum: lights as an LED's, the arrows' colours darker to read on it) */
static const ImU32 bar_label = INK, bar_dim = IM_COL32(0x8C, 0x8C, 0x8C, 0xFF), bar_quiet = MUTED;
static const ImU32 bar_off = IM_COL32(0xC4, 0xC4, 0xC4, 0xFF), bar_green = IM_COL32(0x2B, 0xD1, 0x48, 0xFF);
static const ImU32 bar_amber = IM_COL32(0xF5, 0xA6, 0x23, 0xFF), bar_blue = ACCENT;
static const ImU32 arrow_green = IM_COL32(0x1C, 0x9A, 0x37, 0xFF), arrow_amber = IM_COL32(0xC8, 0x80, 0x00, 0xFF);
static const ImU32 arrow_idle = IM_COL32(0xA8, 0xA8, 0xA8, 0xFF);
#define BAR_NAP 0.7f                    /* (napping, the processor's light goes this far towards blue: softly) */

/* Text in a slot as wide as the widest of `widest` (so that what follows stays put); returns its width */
static float bar_text(ImDrawList *dl, ImFont *font, float size, float x, float mid, ImU32 col, const char *text,
		      const char *const *widest)
{
	if (dl)
		dl->AddText(font, size, snap(ImVec2(x, mid - size / 2)), col, text);
	float w = font->CalcTextSizeA(size, FLT_MAX, 0, text).x;
	for (; widest && *widest; widest++) {
		float v = font->CalcTextSizeA(size, FLT_MAX, 0, *widest).x;
		w = v > w ? v : w;
	}
	return w;
}

/* The text's size at k times its largest (in whole units: each size is rasterized anew) */
static float bar_size(float k)
{
	return floorf(BAR_TEXT * k + 0.25f);
}

/* A rate after an arrow (down: read or received, green while it's going; up: written or sent, amber); returns its width */
static float bar_rate(ImDrawList *dl, ImFont *font, float k, float x, float mid, uint64_t bytes, bool out, bool bits)
{
	if (dl) {
		ImU32 col = !bytes ? arrow_idle : out ? arrow_amber : arrow_green;
		float cx = x + 3.5f * k, w = 3.5f * k, h = 3 * k;
		/* (clockwise, for Dear ImGui's anti-aliasing) */
		if (out)
			dl->AddTriangleFilled(ImVec2(cx, mid - h), ImVec2(cx + w, mid + h), ImVec2(cx - w, mid + h), col);
		else
			dl->AddTriangleFilled(ImVec2(cx - w, mid - h), ImVec2(cx + w, mid - h), ImVec2(cx, mid + h), col);
	}
	char text[32];
	format_rate(text, sizeof text, bytes, bits);
	float w = 7 * k + 4 * k;
	return w + bar_text(dl, font, bar_size(k), x + w, mid, bytes ? bar_label : bar_dim, text, nullptr);
}

/* ... and the widest one */
static float bar_rate_widest(ImFont *font, float k)
{
	static const char *const widest[] = { "000 KB/s", "0.0 MB/s", "000 kbps", "0.0 Mbps", nullptr };
	return 7 * k + 4 * k + bar_text(nullptr, font, bar_size(k), 0, 0, 0, "", widest);
}

/* A light: a round LED, rimmed, with a gleam; a glow around it as it's lit */
static void bar_light(ImDrawList *dl, const ImVec2 &centre, float k, ImU32 c, ImU32 glow, float lit)
{
	const float r = 4.5f * k;
	if (lit > 0)
		dl->AddCircleFilled(centre, 8 * k, (glow & ~IM_COL32_A_MASK) | (ImU32)(0x48 * lit) << IM_COL32_A_SHIFT);
	dl->AddCircleFilled(centre, r + hair(), mix(c, BLACK, 0.45f));
	dl->AddCircleFilled(centre, r, c);
	dl->AddCircleFilled(ImVec2(centre.x - 1.4f * k, centre.y - 1.4f * k), 1.6f * k, IM_COL32(0xFF, 0xFF, 0xFF, 0x90));
}

/*
 * Lays out (and draws, with a draw list) the status bar's contents from x
 * at k times their largest size, with brief names or not; returns their
 * width.
 */
static float bar_contents(const struct ui_state *s, ImDrawList *dl, ImFont *font, float x, float mid, float k,
			  bool brief)
{
	static const char *const names[UI_LEDS] = { "CPU", "Disk", "CD-ROM", "Floppy", "Network", "Microphone" };
	static const char *const brief_names[UI_LEDS] = { "CPU", "Disk", "CD", "FD", "Net", "Mic" };
	static const char *const widest_speed[] = { "000 MHz", "00.00 GHz", nullptr };
	const float x0 = x, size = bar_size(k);
	for (int n = 0; n < UI_LEDS; n++) {
		const struct ui_light *l = &s->bar.light[n];
		if (l->hidden)
			continue;
		if (n)
			x += 20 * k;
		if (dl) {
			/* (off, then softly blue as much as it naps, then lit as much as it's busy) */
			const float t = l->level / 255.0f, nap = l->nap / 255.0f * BAR_NAP;
			const ImU32 on = l->write ? bar_amber : bar_green;
			const ImU32 c = mix(mix(bar_off, bar_blue, nap), on, t);
			bar_light(dl, ImVec2(snap(x + 5 * k), mid), k, c, t >= nap ? on : bar_blue, t > nap ? t : nap);
		}
		x += 17 * k;
		x += bar_text(dl, font, size, x, mid, l->absent ? bar_dim : bar_label, (brief ? brief_names : names)[n],
			      nullptr);
		if (l->absent || n == UI_LED_MIC)
			continue;
		x += 8 * k;
		if (n == UI_LED_CPU) {
			char speed[32];
			format_speed(speed, sizeof speed, s->bar.mhz);
			x += bar_text(dl, font, size, x, mid, bar_quiet, speed, widest_speed);
			continue;
		}
		/* (each rate as wide as it is; the pair takes the room the widest would, so that what follows stays put) */
		const float from = x;
		float room = bar_rate_widest(font, k);
		x += bar_rate(dl, font, k, x, mid, s->bar.in[n], false, n == UI_LED_NET);
		if (n != UI_LED_CDROM) {
			x += 7 * k;
			x += bar_rate(dl, font, k, x, mid, s->bar.out[n], true, n == UI_LED_NET);
			room = 2 * room + 7 * k;
		}
		x = x - from > room ? x : from + room;
	}
	return x - x0;
}

/*
 * The status bar, along the bottom of the window, Platinum as a Mac OS 9
 * window's edge: a light for each device (green, or amber while written
 * to; dimmed if there's no such device, or no disk in the floppy drive,
 * whose light is there only with one), with what it reads and writes a
 * second, and the processor's lit as brightly as it's busy (Bondi Blue as
 * it naps), with its speed alongside; the microphone's is there, amber,
 * only while it's open. In narrow windows, the hint goes,
 * then the names are shortened, then it's all made smaller.
 */
static void status_bar(const struct ui_state *s)
{
	const ImGuiViewport *vp = ImGui::GetMainViewport();
	ImDrawList *dl = ImGui::GetBackgroundDrawList();
	ImFont *font = ImGui::GetFont();
	const float left = vp->Pos.x + 12, right = vp->Pos.x + vp->Size.x - 12, bottom = vp->Pos.y + vp->Size.y;
	const float top = bottom - s->status_bar, mid = snap(top + 1 + (s->status_bar - 1) / 2), h = hair();
	gradient(dl, ImVec2(vp->Pos.x, top), ImVec2(vp->Pos.x + vp->Size.x, bottom), PLATINUM_LIGHT, PLATINUM, 0);
	dl->AddRectFilled(ImVec2(vp->Pos.x, top), ImVec2(vp->Pos.x + vp->Size.x, top + h), PLATINUM_DARKER);
	dl->AddRectFilled(ImVec2(vp->Pos.x, top + h), ImVec2(vp->Pos.x + vp->Size.x, top + 2 * h), WHITE);

	float k = 1;
	bool brief = bar_contents(s, nullptr, font, left, mid, 1, false) > right - left;
	if (brief) {
		/* (twice: text doesn't quite shrink in proportion) */
		for (int pass = 0; pass < 2; pass++) {
			float w = bar_contents(s, nullptr, font, left, mid, k, true);
			if (w > right - left)
				k *= (right - left) / w;
		}
		k = k < BAR_TEXT_MIN / BAR_TEXT ? BAR_TEXT_MIN / BAR_TEXT : k;
	}
	float end = left + bar_contents(s, dl, font, left, mid, k, brief);
	const char *hint = "F12: menu";
	float w = font->CalcTextSizeA(BAR_TEXT, FLT_MAX, 0, hint).x;
	if (right - w >= end + 20)
		dl->AddText(font, BAR_TEXT, snap(ImVec2(right - w, mid - BAR_TEXT / 2)), bar_quiet, hint);
}

enum ui_action ui_draw(struct ui *u, const struct ui_state *s, int w, int h, float pixels, double seconds)
{
	frame_has_bounds = false;
	ImGui::SetCurrentContext(u->imgui);
	ImGuiIO &io = ImGui::GetIO();
	io.DisplaySize = ImVec2((float)w, (float)h);
	io.DisplayFramebufferScale = ImVec2(pixels, pixels);
	io.DeltaTime = seconds > 0 && seconds < 1 ? (float)seconds : 1.0f / 60;
	const bool was_typing = io.WantTextInput;       /* (a field was being edited: Esc ended that) */
	ImGui::NewFrame();
	/* (Return is for the box in front: the menu, over a prompt, the file browser over that) */
	const bool browse = browsing(s);
	const struct keys none = { false, false }, enter = { u->enter, u->enter_held };
	const struct keys *front = &enter, *behind = browse || u->dialog != u->DIALOG_NONE || u->about ? &none : &enter;
	u->enter = false;
	if (u->escape && !was_typing) {         /* (Esc closes the box in front) */
		if (browse && u->new_folder)
			u->new_folder = false;
		else if (browse)
			browser_cancel(s->browser);
		else if (u->dialog != u->DIALOG_NONE)
			u->dialog = u->DIALOG_NONE;
		else if (u->about)
			u->about = false;
		else if (u->new_disk)
			u->new_disk = false;
		else if (u->resizing)
			u->resizing = false;
		else if (u->confirm != UI_NONE)
			u->confirm = UI_NONE;
		else if (u->mappings)
			u->mappings = false;
		else if (u->usb_open)
			u->usb_open = false;
		else if (!ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup))
			u->settings_open = false;
	}
	u->escape = false;
	if (!s->menu && !s->launcher)
		u->about = false;
	u->modal = browse || u->new_disk || u->resizing || u->dialog != u->DIALOG_NONE || u->about;
	if (!browse)
		u->browser_seen = nullptr;
	if (s->status_bar > 0)
		status_bar(s);
	/* (the launcher is the window's whole: a prompt over it, which has Return then) */
	if (s->launcher) {
		u->mappings = false;
		u->capture = -1;
		launcher_box(u, s, s->launcher, s->prompt ? &none : behind);
		enum ui_action action = s->prompt ? prompt(u, s, &enter) : UI_NONE;
		if (u->dialog == u->DIALOG_FORWARD && !browse)
			forward_dialog(u, s->prompt ? &none : front);
		else if (u->dialog != u->DIALOG_NONE && !browse)
			machine_dialog(u, s->launcher, s->prompt ? &none : front);
		if (u->about && !browse)
			about_box(u, s->prompt ? &none : front);
		if (browse)
			browser_box(u, s, s->prompt ? &none : front);
		if (u->launched) {
			u->launched = false;
			action = UI_LAUNCH;
		}
		ImGui::Render();
		u->typing = io.WantTextInput;
		u->has_bounds = frame_has_bounds;
		if (frame_has_bounds)
			u->bounds = (struct ui_rect){ (int)floorf(frame_x0), (int)floorf(frame_y0),
						      (int)ceilf(frame_x1) - (int)floorf(frame_x0),
						      (int)ceilf(frame_y1) - (int)floorf(frame_y0) };
		render(u, ImGui::GetDrawData());
		return action;
	}
	if (!s->menu || !s->settings)
		u->settings_open = false;
	if (!s->menu || !s->usb)
		u->usb_open = false;
	if (!s->menu || (u->confirm == UI_LAUNCH && !u->settings_open))
		u->confirm = UI_NONE;
	if (!u->settings_open) {
		u->new_disk = false;
		u->resizing = false;
		u->dialog = u->DIALOG_NONE;
		u->devices_shown = false;       /* (list the host's devices again when USB & Serial next opens) */
	}
	enum ui_action action = s->prompt ? prompt(u, s, s->menu ? &none : &enter) : UI_NONE;
	if (!s->menu || !s->pads) {
		u->mappings = false;
		u->capture = -1;
	}
	if (s->menu && u->confirm != UI_NONE) {
		action = confirm_power(u, s, front);
	} else if (s->menu && u->mappings) {
		action = mappings(u, s, u->capture >= 0 ? &none : &enter);
	} else if (s->menu && u->settings_open) {
		backdrop(s);
		launcher_box(u, s, s->settings, behind);
		if (u->dialog == u->DIALOG_FORWARD && !browse)
			forward_dialog(u, front);
		if (u->launched) {
			u->launched = false;
			action = UI_LAUNCH;
		} else if (u->direct != UI_NONE) {
			action = u->direct;
		}
		u->direct = UI_NONE;
	} else if (s->menu) {
		action = menu(u, s, behind);
	}
	if (action == UI_PAD_MAPPINGS) {
		u->mappings = true;
		u->edited = false;
		action = UI_NONE;
	}
	if (u->about && s->menu && !browse)
		about_box(u, front);
	if (browse && s->menu)
		browser_box(u, s, front);
	ImGui::Render();
	u->typing = io.WantTextInput;
	u->has_bounds = frame_has_bounds;
	if (frame_has_bounds)
		u->bounds = (struct ui_rect){ (int)floorf(frame_x0), (int)floorf(frame_y0),
					      (int)ceilf(frame_x1) - (int)floorf(frame_x0),
					      (int)ceilf(frame_y1) - (int)floorf(frame_y0) };
	render(u, ImGui::GetDrawData());
	return action;
}

bool ui_bounds(const struct ui *u, struct ui_rect *out)
{
	if (!u || !u->has_bounds)
		return false;
	*out = u->bounds;
	return true;
}
