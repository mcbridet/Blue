/*
 * The window's menu, prompts and launcher (ui.h), drawn by Dear ImGui with
 * SDL's software renderer into a surface: no window or display needed, only
 * SDL2 (found as Blue finds it; the tests skip without it). Each scene is
 * drawn a few times (Dear ImGui sizes a box in its first frames) and the
 * result looked at: that something was drawn, where the buttons are. With
 * BLUE_TEST_UI_SHOTS=DIR each scene is also saved there as a PNG, to look at.
 */
#include <dlfcn.h>
#include <stdint.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <sys/stat.h>
#include <unistd.h>

#include "../src/browser.h"
#include "../src/hostlib.h"
#include "../src/png.h"
#include "../src/say.h"
#include "../src/ui.h"
#include "test.h"

/* (SDL2's values) */
#define SDL_PIXELFORMAT_ARGB8888 0x16362004u
#define SDL_PIXELFORMAT_RGB24 0x17101803u

struct sdl {
	void *lib;
	int (*Init)(uint32_t flags);
	void (*Quit)(void);
	void *(*CreateRGBSurfaceWithFormat)(uint32_t flags, int w, int h, int depth, uint32_t format);
	void (*FreeSurface)(void *surface);
	void *(*CreateSoftwareRenderer)(void *surface);
	void (*DestroyRenderer)(void *renderer);
	int (*SetRenderDrawColor)(void *renderer, uint8_t r, uint8_t g, uint8_t b, uint8_t a);
	int (*RenderClear)(void *renderer);
	int (*RenderReadPixels)(void *renderer, const void *rect, uint32_t format, void *pixels, int pitch);
	struct ui_renderer ui;
};

static bool load(struct sdl *s)
{
	memset(s, 0, sizeof *s);
	s->lib = hostlib_open(HOSTLIB_SDL2);
	if (!s->lib)
		return false;
#define SYM(field, name) (*(void **)&s->field = dlsym(s->lib, name))
	bool ok = SYM(Init, "SDL_Init") && SYM(Quit, "SDL_Quit") &&
		  SYM(CreateRGBSurfaceWithFormat, "SDL_CreateRGBSurfaceWithFormat") && SYM(FreeSurface, "SDL_FreeSurface") &&
		  SYM(CreateSoftwareRenderer, "SDL_CreateSoftwareRenderer") && SYM(DestroyRenderer, "SDL_DestroyRenderer") &&
		  SYM(SetRenderDrawColor, "SDL_SetRenderDrawColor") && SYM(RenderClear, "SDL_RenderClear") &&
		  SYM(RenderReadPixels, "SDL_RenderReadPixels");
	SYM(ui.SetTextureScaleMode, "SDL_SetTextureScaleMode");
	ok = ok && SYM(ui.CreateTexture, "SDL_CreateTexture") && SYM(ui.DestroyTexture, "SDL_DestroyTexture") &&
	     SYM(ui.UpdateTexture, "SDL_UpdateTexture") && SYM(ui.SetTextureBlendMode, "SDL_SetTextureBlendMode") &&
	     SYM(ui.RenderSetScale, "SDL_RenderSetScale") && SYM(ui.RenderSetClipRect, "SDL_RenderSetClipRect") &&
	     SYM(ui.RenderGeometryRaw, "SDL_RenderGeometryRaw");
#undef SYM
	return ok;
}

/* A surface w x h units at `pixels` each, with a renderer for it and a ui drawing on that */
struct scene {
	struct sdl sdl;
	void *surface, *renderer;
	struct ui *ui;
	int w, h;               /* in units */
	float pixels;
	uint8_t *rgb;           /* what was drawn: width * pixels by height * pixels */
};

static bool scene_open(struct scene *c, int w, int h, float pixels)
{
	memset(c, 0, sizeof *c);
	if (!load(&c->sdl))
		return false;
	c->w = w;
	c->h = h;
	c->pixels = pixels;
	int pw = (int)(w * pixels), ph = (int)(h * pixels);
	c->sdl.Init(0);
	c->surface = c->sdl.CreateRGBSurfaceWithFormat(0, pw, ph, 32, SDL_PIXELFORMAT_ARGB8888);
	c->renderer = c->surface ? c->sdl.CreateSoftwareRenderer(c->surface) : NULL;
	if (!c->renderer)
		return false;
	c->sdl.ui.renderer = c->renderer;
	c->ui = ui_open(&c->sdl.ui);
	c->rgb = malloc((size_t)pw * ph * 3);
	return c->ui && c->rgb;
}

static void scene_close(struct scene *c)
{
	ui_close(c->ui);
	if (c->renderer)
		c->sdl.DestroyRenderer(c->renderer);
	if (c->surface)
		c->sdl.FreeSurface(c->surface);
	free(c->rgb);
	if (c->sdl.Quit)
		c->sdl.Quit();
	if (c->sdl.lib)
		dlclose(c->sdl.lib);
}

/* Draws a state over a backdrop, `frames` times (the last is what's kept); the action the last gave */
static enum ui_action scene_draw(struct scene *c, const struct ui_state *s, unsigned frames)
{
	enum ui_action action = UI_NONE;
	for (unsigned k = 0; k < frames; k++) {
		c->sdl.SetRenderDrawColor(c->renderer, 0x5F, 0x7F, 0x9F, 0xFF);     /* (a desktop's blue) */
		c->sdl.RenderClear(c->renderer);
		action = ui_draw(c->ui, s, c->w, c->h, c->pixels, 1.0 / 60);
	}
	c->sdl.RenderReadPixels(c->renderer, NULL, SDL_PIXELFORMAT_RGB24, c->rgb, (int)(c->w * c->pixels) * 3);
	return action;
}

/* A click at (x, y): the first action it gave (the mouse goes there, a frame later it goes down, then up) */
static enum ui_action click(struct scene *c, const struct ui_state *s, int x, int y)
{
	enum ui_action got = UI_NONE;
	ui_mouse_move(c->ui, (float)x, (float)y);
	scene_draw(c, s, 2);
	ui_mouse_button(c->ui, 0, true);
	for (unsigned k = 0; k < 3; k++) {
		enum ui_action a = scene_draw(c, s, 1);
		got = got == UI_NONE ? a : got;
	}
	ui_mouse_button(c->ui, 0, false);
	for (unsigned k = 0; k < 3; k++) {
		enum ui_action a = scene_draw(c, s, 1);
		got = got == UI_NONE ? a : got;
	}
	return got;
}

/* The pixels that aren't the backdrop's (0x5F7F9F) in what was drawn */
static unsigned drawn_pixels(const struct scene *c)
{
	unsigned n = 0;
	size_t total = (size_t)(c->w * c->pixels) * (size_t)(c->h * c->pixels);
	for (size_t k = 0; k < total; k++)
		n += c->rgb[3 * k] != 0x5F || c->rgb[3 * k + 1] != 0x7F || c->rgb[3 * k + 2] != 0x9F;
	return n;
}

/* A pixel of what was drawn (its red: Platinum's greys are all it needs), at 1x */
static int grey(const struct scene *c, int x, int y)
{
	return c->rgb[3 * ((size_t)y * (size_t)c->w + (size_t)x)];
}

/* The right frame of the box in the window's middle: the last pure black pixel of a row (the shadow's not black) */
static int box_right(const struct scene *c)
{
	int x = c->w - 1;
	while (x > 0 && grey(c, x, 150) != 0)
		x--;
	return x;
}

/* BLUE_TEST_UI_SHOTS=DIR: the scene as DIR/name.png */
static void shot(const struct scene *c, const char *name)
{
	const char *dir = getenv("BLUE_TEST_UI_SHOTS");
	if (!dir || !dir[0])
		return;
	char path[600];
	snprintf(path, sizeof path, "%s/%s.png", dir, name);
	if (png_write_rgb(path, c->rgb, (unsigned)(c->w * c->pixels), (unsigned)(c->h * c->pixels)))
		fprintf(stderr, "ui: cannot write %s\n", path);
}

/* The menu over the guest's screen, and a prompt, as they are in the window */
static void test_menu(struct scene *c)
{
	struct ui_state s = { .menu = true, .status_bar = UI_STATUS_BAR_HEIGHT, .scale_auto = 2 };
	scene_draw(c, &s, 4);
	CHECK(drawn_pixels(c) > 5000);          /* (the menu's box, and the status bar) */
	shot(c, "menu");
	const int right = box_right(c);
	CHECK(right > 400 && right < 639 && grey(c, right - 8, 150) == 0xDD);   /* (it fits: there's no scroll bar) */
	struct ui_rect ub;
	CHECK(ui_bounds(c->ui, &ub) && ub.w > 300 && ub.h > 200);
	s = (struct ui_state){ .prompt = "Mac OS is still running. Shut it down before Blue quits?", .prompt_yes = "Shut Down",
			       .prompt_no = "Cancel", .prompt_alt = "Turn Off" };
	scene_draw(c, &s, 4);
	CHECK(drawn_pixels(c) > 5000);
	CHECK(ui_bounds(c->ui, &ub) && ub.w > 250 && ub.h > 80);
	shot(c, "prompt");
}

/* The right button's checkbox: in the menu once a machine says so, as it is, and clicked it's the menu's action */
static void test_menu_right_click(struct scene *c)
{
	struct ui_state s = { .menu = true, .status_bar = UI_STATUS_BAR_HEIGHT, .scale_auto = 2 };
	scene_draw(c, &s, 4);
	CHECK(click(c, &s, 134, 275) != UI_RIGHT_CLICK);        /* (not there: nothing to click) */
	s.has_right_click = true;
	s.right_click = true;
	scene_draw(c, &s, 4);
	shot(c, "menu-right-click");
	CHECK_EQ(click(c, &s, 134, 275), UI_RIGHT_CLICK);       /* (checked: clicking is to turn it off) */
	s.right_click = false;
	scene_draw(c, &s, 4);
	shot(c, "menu-right-click-off");
	CHECK_EQ(click(c, &s, 134, 275), UI_RIGHT_CLICK);       /* (and unchecked, to turn it on) */
}

/* A machine as the launcher shows it, for the scenes */
static void sample_launcher(struct ui_launcher *l)
{
	memset(l, 0, sizeof *l);
	l->drives = 3;
	l->drive[0] = (struct ui_launch_item){ false, false, "Mac OS 9.2.2 Hard Disk.img", "~/Documents/Mac", 2ull << 30,
					       false };
	l->drive[1] = (struct ui_launch_item){ true, false, "Mac OS 9.2.2 Install.iso", "~/Downloads", 0, false };
	l->drive[2] = (struct ui_launch_item){ true, false, "", "", 0, false };
	l->floppies = 2;
	l->floppy[0] = (struct ui_launch_item){ false, false, "Disk 1.img", "~/Floppies", 0, false };
	l->floppy[1] = (struct ui_launch_item){ false, false, "Disk 2.img", "~/Floppies", 0, false };
	l->share = true;
	l->folder = (struct ui_launch_item){ false, false, "Shared", "~/Documents", 0, false };
	l->ram_mb = 128;
	snprintf(l->file[UI_FILE_NVRAM], sizeof l->file[0], "/Users/me/Library/Application Support/Blue/blue.nvram");
	l->scale = 0;
	for (unsigned k = 0; k < UI_SWITCHES; k++)
		l->on[k] = true;
	l->on[UI_SWITCH_INTEGER_SCALE] = false;
	l->on[UI_SWITCH_SEAMLESS] = false;
	l->on[UI_SWITCH_SWAP_OPTION_COMMAND] = false;
	l->on[UI_SWITCH_SKIP_LAUNCHER] = false;
	l->on[UI_SWITCH_G4] = false;
	l->on[UI_SWITCH_OLD_WORLD] = false;
	l->can_start = true;
	snprintf(l->status, sizeof l->status,
		 "Starts up from \"Macintosh HD:System Folder:Mac OS ROM\", on drive 1 (Mac OS ROM 10.2f1).");
	snprintf(l->kept, sizeof l->kept, "Kept in ~/Library/Application Support/Blue/settings.ini");
}

/* A launcher's ports forwarded, the modem's address and USB devices, as the Devices page shows them */
static void add_devices(struct ui_launcher *l)
{
	l->forwards = 2;
	l->forward[0] = (struct ui_launch_forward){ false, "127.0.0.1", 8080, 80 };
	l->forward[1] = (struct ui_launch_forward){ true, "0.0.0.0", 5000, 5001 };
	snprintf(l->modem_listen, sizeof l->modem_listen, "2323");
	snprintf(l->serial, sizeof l->serial, "/dev/cu.usbserial-1410");
	l->usbs = 4;
	l->usb[0] = (struct ui_launch_usb){ "046d:c077", "Logitech USB Receiver", "046d:c077, low speed", "", true, true, false, false };
	l->usb[1] = (struct ui_launch_usb){ "0781:5581", "SanDisk Ultra", "0781:5581, full speed", "", true, false, false, true };
	l->usb[2] = (struct ui_launch_usb){ "1234:5678", "Fast Disk", "1234:5678, high speed",
					    "Both USB ports are taken", true, false, false, false };
	l->usb[3] = (struct ui_launch_usb){ "05ac:0221", "Apple Keyboard", "", "", false, true, false, false };
	l->usbs_saved = 2;
	snprintf(l->net_info, sizeof l->net_info,
		 "Mac OS gets 10.0.2.15 by DHCP. It sees your computer as 10.0.2.2, and 10.0.2.3 answers DNS.");
}

static void devices_launcher(struct ui_launcher *l)
{
	sample_launcher(l);
	l->machines = 2;
	snprintf(l->machine[0], sizeof l->machine[0], "Mac OS 9.2.2");
	snprintf(l->machine[1], sizeof l->machine[1], "Mac OS 8.6");
	l->machines_edit = true;
	add_devices(l);
}

/* What a click in the launcher did: the action and the event (what, index, value); none if it did nothing */
struct did {
	enum ui_action action;
	struct ui_launch_event e;
};

static struct did click_launcher(struct scene *c, const struct ui_state *s, int x, int y)
{
	struct did d = { click(c, s, x, y), { UI_LAUNCH_QUIT, -1, -1, "" } };
	if (d.action == UI_LAUNCH)
		ui_launch_event(c->ui, &d.e);
	return d;
}

/* Evaluate the click only once, including when it opens another page or dialog. */
static bool DID(struct did d, enum ui_launch_what what, int index, int value)
{
	return d.action == UI_LAUNCH && d.e.what == what && d.e.index == index && d.e.value == value;
}

/* A double click, a key pressed and let go, text typed */
static void double_click(struct scene *c, const struct ui_state *s, int x, int y)
{
	ui_mouse_move(c->ui, (float)x, (float)y);
	scene_draw(c, s, 2);
	for (unsigned k = 0; k < 2; k++) {
		ui_mouse_button(c->ui, 0, true);
		scene_draw(c, s, 1);
		ui_mouse_button(c->ui, 0, false);
		scene_draw(c, s, 1);
	}
	scene_draw(c, s, 2);
}

static void press(struct scene *c, const struct ui_state *s, enum ui_key key)
{
	ui_key(c->ui, key, true);
	scene_draw(c, s, 1);
	ui_key(c->ui, key, false);
	scene_draw(c, s, 2);
}

static void type(struct scene *c, const struct ui_state *s, const char *text)
{
	ui_text(c->ui, text);
	scene_draw(c, s, 2);
}

/* Return in the field being edited, and what that did in the launcher */
static struct did commit(struct scene *c, const struct ui_state *s)
{
	struct did d = { UI_NONE, { UI_LAUNCH_QUIT, -1, -1, "" } };
	ui_key(c->ui, UI_KEY_ENTER, true);
	d.action = scene_draw(c, s, 1);
	if (d.action == UI_LAUNCH)
		ui_launch_event(c->ui, &d.e);
	ui_key(c->ui, UI_KEY_ENTER, false);
	scene_draw(c, s, 2);
	return d;
}

/*
 * The launcher: both pages, what each control does when clicked (the places are from the
 * pictures: the PNGs with BLUE_TEST_UI_SHOTS), an image that's gone, no way to start, no room
 * for another drive, the New Disk box, and a prompt over it all
 */
static void test_launcher_window(struct scene *c)
{
	struct ui_launcher l;
	struct ui_state s = { .launcher = &l };
	sample_launcher(&l);
	scene_draw(c, &s, 4);
	CHECK(drawn_pixels(c) > 20000);
	shot(c, "launcher-drives");

	/* the Drives page: its buttons */
	CHECK(click(c, &s, 180, 194) == UI_NONE);                             /* first: can't go up */
	CHECK(DID(click_launcher(c, &s, 204, 194), UI_LAUNCH_MOVE_DRIVE, 0, 1));
	CHECK(DID(click_launcher(c, &s, 180, 220), UI_LAUNCH_MOVE_DRIVE, 1, -1));
	CHECK(click(c, &s, 204, 246) == UI_NONE);                             /* last: can't go down */
	CHECK(DID(click_launcher(c, &s, 210, 273), UI_LAUNCH_ADD_DISK, 0, 0));              /* Add Disk... */
	CHECK(DID(click_launcher(c, &s, 300, 273), UI_LAUNCH_ADD_CDROM, 0, 0));             /* Add CD... */
	CHECK(DID(click_launcher(c, &s, 420, 273), UI_LAUNCH_ADD_EMPTY_CDROM, 0, 0));       /* Empty CD-ROM Drive */
	CHECK(DID(click_launcher(c, &s, 465, 195), UI_LAUNCH_CHANGE, 0, 0));                /* drive 1's Change... */
	CHECK(DID(click_launcher(c, &s, 465, 247), UI_LAUNCH_CHANGE, 2, 0));                /* the empty drive's Insert... */
	CHECK(DID(click_launcher(c, &s, 625, 221), UI_LAUNCH_REMOVE, 1, 0));                /* drive 2's Remove */
	CHECK(DID(click_launcher(c, &s, 540, 315), UI_LAUNCH_ADD_FLOPPY, 0, 0));
	CHECK(DID(click_launcher(c, &s, 625, 315), UI_LAUNCH_REMOVE_FLOPPIES, 0, 0));
	CHECK(DID(click_launcher(c, &s, 540, 341), UI_LAUNCH_SHARE, 0, 0));
	CHECK(DID(click_launcher(c, &s, 625, 341), UI_LAUNCH_REMOVE_SHARE, 0, 0));
	CHECK(DID(click_launcher(c, &s, 62, 524), UI_LAUNCH_QUIT, 0, 0));
	CHECK(DID(click_launcher(c, &s, 628, 524), UI_LAUNCH_START, 0, 0));
	/* drive 1's Resize...: its box, the size typed in it (twice what it is, to begin with), and Return */
	CHECK(click_launcher(c, &s, 550, 195).action == UI_NONE);
	scene_draw(c, &s, 3);
	shot(c, "launcher-resize");
	CHECK(click_launcher(c, &s, 628, 524).action == UI_NONE);                   /* (the launcher waits meanwhile) */
	struct did resized = commit(c, &s);
	CHECK(DID(resized, UI_LAUNCH_RESIZE, 0, 4096));
	CHECK(click_launcher(c, &s, 550, 221).action == UI_NONE);                   /* (a CD's drive has none) */
	scene_draw(c, &s, 2);
	CHECK(DID(click_launcher(c, &s, 628, 524), UI_LAUNCH_START, 0, 0));

	/* Choose Mac & Startup. The arrow keys change pages. */
	CHECK(click(c, &s, 80, 150) == UI_NONE);
	press(c, &s, UI_KEY_DOWN);
	scene_draw(c, &s, 3);
	shot(c, "launcher-startup");
	CHECK(DID(click_launcher(c, &s, 438, 175), UI_LAUNCH_RAM, 0, 256));
	CHECK(DID(click_launcher(c, &s, 410, 199), UI_LAUNCH_SWITCH, UI_SWITCH_G4, 1));
	CHECK(DID(click_launcher(c, &s, 180, 239), UI_LAUNCH_SWITCH, UI_SWITCH_NVRAM, 0));
	CHECK(DID(click_launcher(c, &s, 180, 263), UI_LAUNCH_SWITCH, UI_SWITCH_SKIP_LAUNCHER, 1));
	CHECK(DID(click_launcher(c, &s, 180, 287), UI_LAUNCH_SWITCH, UI_SWITCH_OLD_WORLD, 1));
	CHECK(DID(click_launcher(c, &s, 180, 351), UI_LAUNCH_SWITCH, UI_SWITCH_FAST_START, 0));
	CHECK(DID(click_launcher(c, &s, 375, 351), UI_LAUNCH_SWITCH, UI_SWITCH_IDLE_SLEEP, 0));
	CHECK(DID(click_launcher(c, &s, 180, 375), UI_LAUNCH_SWITCH, UI_SWITCH_JIT, 0));
	l.on[UI_SWITCH_JIT] = false;
	scene_draw(c, &s, 3);
	shot(c, "launcher-interpreter");
	CHECK(click_launcher(c, &s, 375, 375).action == UI_NONE);
	CHECK(click_launcher(c, &s, 550, 375).action == UI_NONE);
	CHECK(DID(click_launcher(c, &s, 180, 375), UI_LAUNCH_SWITCH, UI_SWITCH_JIT, 1));
	l.on[UI_SWITCH_JIT] = true;
	scene_draw(c, &s, 3);
#ifdef __HAIKU__
	CHECK(click_launcher(c, &s, 375, 375).action == UI_NONE);
#else
	CHECK(DID(click_launcher(c, &s, 375, 375), UI_LAUNCH_SWITCH, UI_SWITCH_FAST_MEMORY, 0));
#endif
#if defined(__aarch64__) && (defined(__APPLE__) || defined(__linux__))
	CHECK(DID(click_launcher(c, &s, 550, 375), UI_LAUNCH_SWITCH, UI_SWITCH_LOOP_OPTIMISATION, 0));
#else
	CHECK(click_launcher(c, &s, 550, 375).action == UI_NONE);
#endif
	CHECK(click(c, &s, 400, 327) == UI_NONE);
	scene_draw(c, &s, 4);
	shot(c, "launcher-clock");
	CHECK(DID(click_launcher(c, &s, 395, 390), UI_LAUNCH_THROTTLE, 0, 16));
	CHECK(click(c, &s, 80, 230) == UI_NONE);
	scene_draw(c, &s, 3);
	shot(c, "launcher-display");
	CHECK(DID(click_launcher(c, &s, 391, 175), UI_LAUNCH_SCALE, 0, 2));
	CHECK(DID(click_launcher(c, &s, 180, 200), UI_LAUNCH_SWITCH, UI_SWITCH_INTEGER_SCALE, 1));
	CHECK(DID(click_launcher(c, &s, 180, 288), UI_LAUNCH_SWITCH, UI_SWITCH_SEAMLESS, 1));
	l.on[UI_SWITCH_SEAMLESS] = true;
	scene_draw(c, &s, 3);
	CHECK(DID(click_launcher(c, &s, 180, 264), UI_LAUNCH_SWITCH, UI_SWITCH_SEAMLESS, 0));
	l.on[UI_SWITCH_SEAMLESS] = false;
	l.on[UI_SWITCH_OLD_WORLD] = true;
	scene_draw(c, &s, 3);
	CHECK(DID(click_launcher(c, &s, 180, 344), UI_LAUNCH_SWITCH, UI_SWITCH_GPU, 0));
	l.gpu_disabled = true;
	scene_draw(c, &s, 3);
	CHECK(click_launcher(c, &s, 180, 344).action == UI_NONE);
	l.gpu_disabled = false;
	l.on[UI_SWITCH_OLD_WORLD] = false;
	CHECK(click(c, &s, 80, 346) == UI_NONE);
	CHECK(DID(click_launcher(c, &s, 180, 175), UI_LAUNCH_SWITCH, UI_SWITCH_NET, 0));
	CHECK(click(c, &s, 80, 307) == UI_NONE);
	CHECK(DID(click_launcher(c, &s, 180, 175), UI_LAUNCH_SWITCH, UI_SWITCH_SWAP_OPTION_COMMAND, 1));
	CHECK(DID(click_launcher(c, &s, 180, 292), UI_LAUNCH_SWITCH, UI_SWITCH_RIGHT_CLICK, 0));
	CHECK(click(c, &s, 400, 233) == UI_NONE);
	scene_draw(c, &s, 4);
	shot(c, "launcher-keyboard");
	CHECK(DID(click_launcher(c, &s, 400, 290), UI_LAUNCH_KEYBOARD, 0, 5));
	CHECK(click(c, &s, 80, 268) == UI_NONE);
	shot(c, "launcher-sound");
	CHECK(DID(click_launcher(c, &s, 180, 215), UI_LAUNCH_SWITCH, UI_SWITCH_MIC, 0));
	CHECK(click(c, &s, 80, 424) == UI_NONE);
	shot(c, "launcher-modem");
	CHECK(DID(click_launcher(c, &s, 520, 216), UI_LAUNCH_CHOOSE_FILE, UI_FILE_PHONEBOOK, 0));
	CHECK(click(c, &s, 80, 190) == UI_NONE);
	l.on[UI_SWITCH_OLD_WORLD] = true;
	l.on[UI_SWITCH_G4] = true;
	l.can_start = false;
	snprintf(l.status, sizeof l.status, "Old World Mode needs a startup ROM. Choose patched Mac OS ROM 1.7.1.");
	snprintf(l.enabler_hint, sizeof l.enabler_hint, "System 7.5.3: use System.Enabler.356_patched_75x76x.bin");
	scene_draw(c, &s, 3);
	shot(c, "launcher-old-world");
	CHECK(DID(click_launcher(c, &s, 300, 199), UI_LAUNCH_SWITCH, UI_SWITCH_G4, 0));
	ui_mouse_wheel(c->ui, 0, -30);
	scene_draw(c, &s, 6);
	shot(c, "launcher-old-world-files");
	CHECK(DID(click_launcher(c, &s, 520, 294), UI_LAUNCH_CHOOSE_FILE, UI_FILE_ROM, 0));
	CHECK(DID(click_launcher(c, &s, 520, 342), UI_LAUNCH_CHOOSE_FILE, UI_FILE_ENABLER, 0));
	CHECK(DID(click_launcher(c, &s, 520, 409), UI_LAUNCH_CHOOSE_FILE, UI_FILE_NVRAM, 0));
	snprintf(l.file[UI_FILE_ROM], sizeof l.file[0], "/ROMs/Mac.OS.ROM_1.7.1_patched.bin");
	snprintf(l.file[UI_FILE_ENABLER], sizeof l.file[0], "/Other Folder/System.Enabler.356_patched_71x.bin");
	snprintf(l.status, sizeof l.status, "This enabler doesn't match System 7.5.3. Choose System.Enabler.356_patched_75x76x.bin.");
	scene_draw(c, &s, 2);
	shot(c, "launcher-enabler-mismatch");
	struct did cleared_enabler = click_launcher(c, &s, 620, 342);
	CHECK(DID(cleared_enabler, UI_LAUNCH_SET_FILE, UI_FILE_ENABLER, 0) && !cleared_enabler.e.text[0]);
	sample_launcher(&l);
	scene_draw(c, &s, 3);
	CHECK(click(c, &s, 180, 414) == UI_NONE);
	scene_draw(c, &s, 4);
	shot(c, "launcher-files");
	CHECK(DID(click_launcher(c, &s, 520, 334), UI_LAUNCH_CHOOSE_FILE, UI_FILE_ROM, 0));
	CHECK(DID(click_launcher(c, &s, 520, 394), UI_LAUNCH_CHOOSE_FILE, UI_FILE_NVRAM, 0));
	CHECK(click_launcher(c, &s, 620, 334).action == UI_NONE);
	struct did cleared = click_launcher(c, &s, 620, 394);
	CHECK(DID(cleared, UI_LAUNCH_SET_FILE, UI_FILE_NVRAM, 0) && !cleared.e.text[0]);
	/* a path typed in a field, and Return: that's what's set */
	CHECK(click_launcher(c, &s, 350, 350).action == UI_NONE);
	scene_draw(c, &s, 2);
	type(c, &s, "/some/rom");
	struct did typed = commit(c, &s);
	CHECK(DID(typed, UI_LAUNCH_SET_FILE, UI_FILE_ROM, 0) && !strcmp(typed.e.text, "/some/rom"));
	/* one that isn't there is said, in red */
	snprintf(l.file[UI_FILE_ROM], sizeof l.file[0], "/Users/me/ROMs/Mac OS ROM");
	l.file_missing[UI_FILE_ROM] = true;
	scene_draw(c, &s, 3);
	shot(c, "launcher-files-missing");
	l.file[UI_FILE_ROM][0] = '\0';
	l.file_missing[UI_FILE_ROM] = false;
	CHECK(click(c, &s, 180, 300) == UI_NONE); /* close Advanced */
	scene_draw(c, &s, 2);
	CHECK(click_launcher(c, &s, 80, 151).action == UI_NONE);                    /* (Drives again) */
	ui_mouse_move(c->ui, 0, 0);

	/* an image that's gone, a name too long for its line, no room for another drive */
	l.drive[1].missing = true;
	snprintf(l.drive[0].name, sizeof l.drive[0].name, "A disk image with a rather long name, which has to be \xC3\xA9shortened.img");
	l.drives = UI_LAUNCH_DRIVES;
	l.drives_full = true;
	for (unsigned k = 3; k < l.drives; k++)
		l.drive[k] = (struct ui_launch_item){ true, false, "", "", 0, false };
	l.share = false;
	scene_draw(c, &s, 4);
	shot(c, "launcher-full");
	CHECK(DID(click_launcher(c, &s, 180, 376), UI_LAUNCH_MOVE_DRIVE, 7, -1));
	CHECK(click_launcher(c, &s, 210, 403).action == UI_NONE);                   /* (Add Disk..., disabled) */

	/* nothing to start from: Start does nothing, and says why */
	sample_launcher(&l);
	l.drives = 0;
	l.can_start = false;
	snprintf(l.status, sizeof l.status, "Nothing to start up from: add a disk with Mac OS on it, or a Mac OS CD.");
	scene_draw(c, &s, 4);
	shot(c, "launcher-empty");
	CHECK(click_launcher(c, &s, 628, 524).action == UI_NONE);

	/* New Disk...: a box over it, its size, and Create... */
	sample_launcher(&l);
	CHECK(click_launcher(c, &s, 550, 273).action == UI_NONE);
	scene_draw(c, &s, 3);
	shot(c, "launcher-new-disk");
	CHECK(click_launcher(c, &s, 628, 524).action == UI_NONE);                   /* (the launcher waits meanwhile) */
	struct did made = commit(c, &s);
	CHECK(DID(made, UI_LAUNCH_NEW_DISK, 1, 2048));                              /* (2 GB, Mac OS Extended) */
	l.on[UI_SWITCH_OLD_WORLD] = true;
	CHECK(click_launcher(c, &s, 550, 273).action == UI_NONE);
	scene_draw(c, &s, 3);
	CHECK(DID(commit(c, &s), UI_LAUNCH_NEW_DISK, 0, 500));                     /* (500 MB, Mac OS Standard) */

	/* a prompt over the launcher: its buttons, not the launcher's */
	s.prompt = "This computer has no file chooser: drop the image on the window instead.";
	s.prompt_yes = "OK";
	sample_launcher(&l);
	scene_draw(c, &s, 4);
	shot(c, "launcher-prompt");
	CHECK(click_launcher(c, &s, 628, 524).action == UI_NONE);
}

/* The menu's Settings: in a run, the machine to change, with what needs a restart apart from what's the window's own */
static void test_settings_box(struct scene *c)
{
	struct ui_launcher l;
	struct ui_state s = { .menu = true, .status_bar = UI_STATUS_BAR_HEIGHT, .settings = &l, .scale_auto = 2 };
	sample_launcher(&l);
	l.running = true;
	snprintf(l.kept, sizeof l.kept, "Kept in ~/Library/Application Support/Blue/settings.ini");
	scene_draw(c, &s, 4);
	shot(c, "menu-settings");
	s.throttle_mhz = 16;
	scene_draw(c, &s, 3);
	CHECK(click(c, &s, 330, 282) == UI_NONE);
	scene_draw(c, &s, 4);
	shot(c, "menu-clock");
	CHECK(click(c, &s, 330, 418) == (enum ui_action)(UI_THROTTLE + cpu_preset_index(60)));
	s.throttle_mhz = 0;
	CHECK(click(c, &s, 500, 194) == UI_NONE);               /* Settings... */
	scene_draw(c, &s, 3);
	shot(c, "settings-drives");
	CHECK(DID(click_launcher(c, &s, 180, 220), UI_LAUNCH_MOVE_DRIVE, 1, -1));

	/* something chosen that needs a restart: the way to it, and what the last thing done said */
	l.pending = true;
	snprintf(l.status, sizeof l.status, "Starts up from \"Macintosh HD:System Folder:Mac OS ROM\", on drive 1 (Mac OS ROM 10.2f1).");
	snprintf(l.news, sizeof l.news, "The Mac has eight drives: take one away first.");
	scene_draw(c, &s, 4);
	shot(c, "settings-pending");
	CHECK(click(c, &s, 80, 180) == UI_NONE);               /* Mac & Startup */
	scene_draw(c, &s, 3);
	shot(c, "settings-settings");
	/* The guide's picture: changing to a G4 with 256 MB needs a restart. */
	char said[sizeof l.news];
	memcpy(said, l.news, sizeof said);
	l.ram_mb = 256;
	l.on[UI_SWITCH_G4] = true;
	l.news[0] = '\0';
	s.has_right_click = s.right_click = true;               /* (a Mac that's running has its microphone and button: shown) */
	s.mic = "not in use";
	s.mic_on = true;
	scene_draw(c, &s, 3);
	shot(c, "docs-settings");
	l.on[UI_SWITCH_G4] = false;
	s.has_right_click = s.right_click = false;
	s.mic = NULL;
	l.ram_mb = 128;
	memcpy(l.news, said, sizeof said);
	scene_draw(c, &s, 3);

	/* The live switches go to the window; restart settings go to the machine. */
	CHECK(DID(click_launcher(c, &s, 438, 166), UI_LAUNCH_RAM, 0, 256));
	CHECK(DID(click_launcher(c, &s, 410, 190), UI_LAUNCH_SWITCH, UI_SWITCH_G4, 1));
	CHECK(DID(click_launcher(c, &s, 180, 230), UI_LAUNCH_SWITCH, UI_SWITCH_NVRAM, 0));
	CHECK(DID(click_launcher(c, &s, 180, 342), UI_LAUNCH_SWITCH, UI_SWITCH_FAST_START, 0));
	CHECK(DID(click_launcher(c, &s, 375, 342), UI_LAUNCH_SWITCH, UI_SWITCH_IDLE_SLEEP, 0));
	CHECK(DID(click_launcher(c, &s, 180, 366), UI_LAUNCH_SWITCH, UI_SWITCH_JIT, 0));
	CHECK(click(c, &s, 80, 220) == UI_NONE);
	CHECK(click(c, &s, 391, 166) == (enum ui_action)(UI_SCALE + 2));
	CHECK(click(c, &s, 180, 190) == UI_INTEGER_SCALE);
	CHECK(click(c, &s, 180, 214) == UI_STATUS_BAR);
	CHECK(click(c, &s, 180, 278) == UI_SEAMLESS);
	s.seamless = true;
	scene_draw(c, &s, 3);
	CHECK(click(c, &s, 180, 254) == UI_SEAMLESS);      /* back to the Mac desktop */
	s.seamless = false;
	CHECK(click(c, &s, 80, 337) == UI_NONE);
	CHECK(DID(click_launcher(c, &s, 180, 166), UI_LAUNCH_SWITCH, UI_SWITCH_NET, 0));
	CHECK(click(c, &s, 80, 298) == UI_NONE);
	CHECK(DID(click_launcher(c, &s, 180, 166), UI_LAUNCH_SWITCH, UI_SWITCH_SWAP_OPTION_COMMAND, 1));
	l.on[UI_SWITCH_SWAP_OPTION_COMMAND] = true;
	CHECK(click(c, &s, 180, 283) != UI_RIGHT_CLICK);
	s.has_right_click = s.right_click = true;
	scene_draw(c, &s, 3);
	shot(c, "settings-input");
	CHECK(DID(click_launcher(c, &s, 180, 166), UI_LAUNCH_SWITCH, UI_SWITCH_SWAP_OPTION_COMMAND, 0));
	CHECK(click(c, &s, 180, 283) == UI_RIGHT_CLICK);
	CHECK(click(c, &s, 80, 259) == UI_NONE);
	CHECK(click(c, &s, 180, 206) != UI_MIC);
	s.mic = "not in use";
	s.mic_on = true;
	scene_draw(c, &s, 3);
	CHECK(click(c, &s, 180, 206) == UI_MIC);
	s.has_right_click = s.right_click = false;
	s.mic = NULL;
	scene_draw(c, &s, 3);

	/* Immediate restart requires confirmation. Return and Esc both cancel it. */
	CHECK(click(c, &s, 440, 533) == UI_NONE);
	scene_draw(c, &s, 4);
	shot(c, "settings-restart");
	CHECK(commit(c, &s).action == UI_NONE);
	CHECK(click(c, &s, 440, 533) == UI_NONE);
	press(c, &s, UI_KEY_ESCAPE);
	CHECK(click(c, &s, 440, 533) == UI_NONE);
	CHECK(DID(click_launcher(c, &s, 370, 338), UI_LAUNCH_APPLY, 0, 0));
	CHECK(DID(click_launcher(c, &s, 580, 533), UI_LAUNCH_APPLY_SHUTDOWN, 0, 0));
	l.pending = false;
	scene_draw(c, &s, 3);
	CHECK(click_launcher(c, &s, 440, 533).action == UI_NONE);
	l.pending = true;
	l.can_start = false;
	scene_draw(c, &s, 3);
	shot(c, "settings-cannot");
	CHECK(click_launcher(c, &s, 580, 533).action == UI_NONE);
	l.can_start = true;
	l.armed = true;
	scene_draw(c, &s, 3);
	shot(c, "settings-armed");
	CHECK(click(c, &s, 68, 533) == UI_NONE);
	scene_draw(c, &s, 3);
	CHECK(click(c, &s, 200, 194) == UI_RESUME);
	CHECK(click(c, &s, 500, 194) == UI_NONE);
	CHECK(click(c, &s, 80, 180) == UI_NONE);
	CHECK(DID(click_launcher(c, &s, 438, 166), UI_LAUNCH_RAM, 0, 256));

	/* a menu that's closed takes Settings with it; one without Settings has no button */
	s.menu = false;
	scene_draw(c, &s, 2);
	s.menu = true;
	scene_draw(c, &s, 3);
	shot(c, "menu-again");
	s.settings = NULL;
	scene_draw(c, &s, 3);
	shot(c, "menu-no-settings");
}

/* The menu as the README shows it: a Mac that's running, with its floppy and CD-ROM drives, and Settings */
static void test_menu_docs(struct scene *c)
{
	struct ui_launcher l;
	struct ui_drives drives = { .count = 2 };
	snprintf(drives.drive[0].name, sizeof drives.drive[0].name, "Floppy drive");
	snprintf(drives.drive[1].name, sizeof drives.drive[1].name, "CD-ROM drive");
	sample_launcher(&l);
	l.running = true;
	struct ui_usb usb = { .count = 1, .dev = { { "SanDisk Ultra", "0781:5581, high speed", "", false } } };
	struct ui_pads pads = { .types = 1, .on = true };
	snprintf(pads.type[0].name, sizeof pads.type[0].name, "All controllers");
	struct ui_state s = { .menu = true, .status_bar = 1, .settings = &l, .drives = &drives,
			      .usb = &usb, .pads = &pads, .mic = "not in use", .mic_on = true,
			      .tools = true, .tools_why_not = "Blue's guest tools are installed already", .scale = 2,
			      .scale_auto = 1, .has_right_click = true, .right_click = true };
	s.menu = false;                                         /* (the menu closed, as it was left open to Settings) */
	scene_draw(c, &s, 2);
	s.menu = true;
	scene_draw(c, &s, 4);
	CHECK(drawn_pixels(c) > 5000);
	shot(c, "menu-docs");
	CHECK_EQ(click(c, &s, 350, 138), UI_SCREENSHOT);
	CHECK_EQ(click(c, &s, 140, 378), UI_MIC);
	CHECK_EQ(click(c, &s, 190, 354), UI_NONE);
	scene_draw(c, &s, 4);
	shot(c, "menu-usb");
	struct ui_rect box;
	CHECK(ui_bounds(c->ui, &box) && ui_wants_keys(c->ui));
	CHECK_EQ(click(c, &s, box.x + 50, box.y + 123), UI_USB_REFRESH);
	CHECK_EQ(click(c, &s, box.x + 50, box.y + 149), UI_USB_CONNECT);
	press(c, &s, UI_KEY_ESCAPE);
	CHECK(!ui_wants_keys(c->ui));
	CHECK_EQ(click(c, &s, 350, 354), UI_NONE);
	scene_draw(c, &s, 4);
	shot(c, "menu-controllers");
	CHECK(ui_bounds(c->ui, &box) && ui_wants_keys(c->ui));
	CHECK_EQ(click(c, &s, box.x + 30, box.y + 54), UI_PADS);
	CHECK_EQ(commit(c, &s).action, UI_NONE);
	CHECK(!ui_wants_keys(c->ui));
	CHECK_EQ(click(c, &s, 195, 462), UI_SHUT_DOWN);
	CHECK_EQ(click(c, &s, 350, 462), UI_NONE);
	CHECK_EQ(commit(c, &s).action, UI_NONE);       /* Return cancels rather than losing work */
	CHECK_EQ(click(c, &s, 350, 462), UI_NONE);
	CHECK_EQ(click(c, &s, 370, 338), UI_RESTART);
	CHECK_EQ(click(c, &s, 510, 462), UI_NONE);
	CHECK_EQ(click(c, &s, 370, 338), UI_TURN_OFF);
}

/*
 * A prompt waits (the guest tools' say) as the menu is opened over it: Settings, in front of it as the menu is, can
 * be used (the launcher's box is behind a prompt, which is in front of it)
 */
static void test_settings_prompt(struct scene *c)
{
	struct ui_launcher l;
	struct ui_state s = { .menu = true, .status_bar = UI_STATUS_BAR_HEIGHT, .settings = &l, .scale_auto = 2,
			      .prompt = "Blue's guest tools need updating.", .prompt_yes = "Update and Restart",
			      .prompt_no = "Not Now" };
	sample_launcher(&l);
	l.running = true;
	s.menu = false;                                         /* (the prompt first, then F12) */
	scene_draw(c, &s, 3);
	s.menu = true;
	scene_draw(c, &s, 3);
	CHECK(click(c, &s, 500, 194) == UI_NONE);               /* Settings... */
	scene_draw(c, &s, 3);
	shot(c, "settings-over-prompt");
	CHECK(click(c, &s, 80, 190) == UI_NONE);
	CHECK(DID(click_launcher(c, &s, 438, 175), UI_LAUNCH_RAM, 0, 256));
	CHECK(click(c, &s, 80, 229) == UI_NONE);
	CHECK(click(c, &s, 391, 175) == (enum ui_action)(UI_SCALE + 2));
	l.pending = true;
	l.ram_mb = 256;
	scene_draw(c, &s, 3);
	shot(c, "settings-over-prompt-pending");
	CHECK(DID(click_launcher(c, &s, 580, 524), UI_LAUNCH_APPLY_SHUTDOWN, 0, 0));
}

/*
 * The pointer rests on Settings long enough for its tooltip to show: the box that opens has no trace of it, as
 * what's drawn is the same as when the pointer was only passing (and no tooltip was shown)
 */
static void test_settings_tooltip(struct scene *c)
{
	struct ui_launcher l;
	struct ui_state s = { .menu = true, .status_bar = UI_STATUS_BAR_HEIGHT, .settings = &l, .scale_auto = 2 };
	sample_launcher(&l);
	l.running = true;
	const size_t bytes = (size_t)(c->w * c->pixels) * (size_t)(c->h * c->pixels) * 3;
	uint8_t *rested = malloc(bytes);
	if (!rested) {
		CHECK(!"malloc");
		return;
	}
	scene_draw(c, &s, 3);
	ui_mouse_move(c->ui, 500, 194);
	scene_draw(c, &s, 90);
	shot(c, "tooltip-hover");
	CHECK(click(c, &s, 500, 194) == UI_NONE);
	scene_draw(c, &s, 90);
	memcpy(rested, c->rgb, bytes);
	shot(c, "tooltip-after");
	/* (Done: back in the menu, from where the pointer goes to Settings and clicks, as passing by) */
	CHECK(click(c, &s, 68, 524) == UI_NONE);
	scene_draw(c, &s, 3);
	CHECK(memcmp(rested, c->rgb, bytes) != 0);              /* (it is the menu that's shown) */
	CHECK(click(c, &s, 500, 194) == UI_NONE);
	scene_draw(c, &s, 90);
	CHECK(memcmp(rested, c->rgb, bytes) == 0);
	free(rested);
}

/* The machines: the button for them in the launcher, its menu, and the boxes that ask about one */
static void test_machines_box(struct scene *c)
{
	struct ui_launcher l;
	sample_launcher(&l);
	l.machines = 3;
	snprintf(l.file[UI_FILE_NVRAM], sizeof l.file[0], "/Users/me/Library/Application Support/Blue/Mac OS 9.2.2.nvram");
	snprintf(l.machine[0], sizeof l.machine[0], "Mac OS 9.2.2");
	snprintf(l.machine[1], sizeof l.machine[1], "Mac OS 8.5");
	snprintf(l.machine[2], sizeof l.machine[2], "Mac OS 8.6");
	l.machines_edit = true;
	struct ui_state s = { .launcher = &l };
	/* (the launcher's pages with the machine's button, as the README shows them) */
	CHECK(click_launcher(c, &s, 80, 151).action == UI_NONE);
	scene_draw(c, &s, 4);
	shot(c, "docs-launcher-drives");
	CHECK(click_launcher(c, &s, 80, 190).action == UI_NONE);
	scene_draw(c, &s, 4);
	shot(c, "docs-launcher-settings");
	CHECK(click_launcher(c, &s, 80, 229).action == UI_NONE);
	scene_draw(c, &s, 4);
	shot(c, "docs-launcher-display");
	CHECK(click_launcher(c, &s, 80, 385).action == UI_LAUNCH);                              /* Devices (it asks for the USB devices) */
	add_devices(&l);
	scene_draw(c, &s, 4);
	shot(c, "docs-launcher-devices");
	CHECK(click_launcher(c, &s, 80, 229).action == UI_NONE);
	CHECK(click_launcher(c, &s, 80, 190).action == UI_NONE);
	scene_draw(c, &s, 4);
	shot(c, "launcher-machines");
	ui_mouse_move(c->ui, 600, 98);
	scene_draw(c, &s, 2);
	ui_mouse_button(c->ui, 0, true);
	scene_draw(c, &s, 2);
	ui_mouse_button(c->ui, 0, false);
	scene_draw(c, &s, 4);
	shot(c, "launcher-machines-menu");
	/* the menu is open: another machine is gone to; the one that's the machine already isn't */
	struct did did = click_launcher(c, &s, 520, 137);
	CHECK(DID(did, UI_LAUNCH_MACHINE_SWITCH, 0, 0) && !strcmp(did.e.text, "Mac OS 8.5"));
	scene_draw(c, &s, 3);
	CHECK(click(c, &s, 510, 98) == UI_NONE);
	scene_draw(c, &s, 3);
	CHECK(click_launcher(c, &s, 520, 119).action == UI_NONE);
	scene_draw(c, &s, 3);
	/* New Machine...: a name typed, and Return */
	CHECK(click(c, &s, 510, 98) == UI_NONE);
	scene_draw(c, &s, 3);
	CHECK(click(c, &s, 520, 179) == UI_NONE);
	scene_draw(c, &s, 4);
	shot(c, "machine-new");
	type(c, &s, "Fresh");
	did = commit(c, &s);
	CHECK(DID(did, UI_LAUNCH_MACHINE_NEW, 0, 0) && !strcmp(did.e.text, "Fresh"));
	scene_draw(c, &s, 3);
	/* Duplicate...: the name is "NAME copy" to begin with */
	CHECK(click(c, &s, 510, 98) == UI_NONE);
	scene_draw(c, &s, 3);
	CHECK(click(c, &s, 520, 197) == UI_NONE);
	scene_draw(c, &s, 4);
	did = commit(c, &s);
	CHECK(DID(did, UI_LAUNCH_MACHINE_DUPLICATE, 0, 0) && !strcmp(did.e.text, "Mac OS 9.2.2 copy"));
	scene_draw(c, &s, 3);
	/* Rename...: Esc leaves it; again, a name typed over the old one (which is selected) */
	CHECK(click(c, &s, 510, 98) == UI_NONE);
	scene_draw(c, &s, 3);
	CHECK(click(c, &s, 520, 215) == UI_NONE);
	scene_draw(c, &s, 4);
	shot(c, "machine-rename");
	press(c, &s, UI_KEY_ESCAPE);                                            /* (the field first ...) */
	press(c, &s, UI_KEY_ESCAPE);                                            /* (... then the box) */
	CHECK(!ui_wants_keys(c->ui));
	/* Cancel ends any of the four, with nothing done (it once left the box's OK button with no label, which asserts) */
	static const struct { int row, cancel; } cancels[] = { { 179, 343 }, { 197, 343 }, { 215, 337 }, { 233, 339 } };
	for (unsigned k = 0; k < 4; k++) {
		CHECK(click(c, &s, 510, 98) == UI_NONE);
		scene_draw(c, &s, 3);
		CHECK(click(c, &s, 520, cancels[k].row) == UI_NONE);
		scene_draw(c, &s, 4);
		CHECK(click(c, &s, 364, cancels[k].cancel) == UI_NONE);
		scene_draw(c, &s, 3);
		CHECK(!ui_wants_keys(c->ui));
	}
	CHECK(click(c, &s, 510, 98) == UI_NONE);
	scene_draw(c, &s, 3);
	CHECK(click(c, &s, 520, 215) == UI_NONE);
	scene_draw(c, &s, 4);
	type(c, &s, "Nine");
	did = commit(c, &s);
	CHECK(DID(did, UI_LAUNCH_MACHINE_RENAME, 0, 0) && !strcmp(did.e.text, "Nine"));
	scene_draw(c, &s, 3);
	/* Delete...: asked, and Return is Delete */
	CHECK(click(c, &s, 510, 98) == UI_NONE);
	scene_draw(c, &s, 3);
	CHECK(click(c, &s, 520, 233) == UI_NONE);
	scene_draw(c, &s, 4);
	shot(c, "machine-delete");
	did = commit(c, &s);
	CHECK(DID(did, UI_LAUNCH_MACHINE_DELETE, 0, 0));
	scene_draw(c, &s, 3);
	/* no name, no Create: Return does nothing in an empty field */
	CHECK(click(c, &s, 510, 98) == UI_NONE);
	scene_draw(c, &s, 3);
	CHECK(click(c, &s, 520, 179) == UI_NONE);
	scene_draw(c, &s, 4);
	did = commit(c, &s);
	CHECK(did.action == UI_NONE);
	press(c, &s, UI_KEY_ESCAPE);
	press(c, &s, UI_KEY_ESCAPE);
	/* the only machine can't be deleted */
	l.machines = 1;
	scene_draw(c, &s, 3);
	CHECK(click(c, &s, 510, 98) == UI_NONE);
	scene_draw(c, &s, 3);
	scene_draw(c, &s, 3);
	shot(c, "machine-only");
	CHECK(click(c, &s, 520, 197) == UI_NONE);                       /* (Delete, off: where it is with one machine) */
	scene_draw(c, &s, 4);
	CHECK(!ui_wants_keys(c->ui));                                   /* (nothing was asked) */
	/* in a run, they're not changed: there's only the name (and not even that, with the one) */
	l.machines = 3;
	l.machines_edit = false;
	l.running = true;
	scene_draw(c, &s, 4);
	shot(c, "machines-run");
	l.machines = 1;
	scene_draw(c, &s, 2);
}

/* USB & Serial lists the host's devices again each time Settings opens on it. */
static void test_devices_in_run(struct scene *c)
{
	struct ui_launcher l;
	devices_launcher(&l);
	l.running = true;
	l.machines_edit = false;                                /* (the machine isn't chosen in a run) */
	struct ui_state s = { .menu = true, .status_bar = UI_STATUS_BAR_HEIGHT, .settings = &l, .scale_auto = 2 };
	scene_draw(c, &s, 4);
	CHECK(click(c, &s, 500, 194) == UI_NONE);               /* Settings... */
	scene_draw(c, &s, 3);
	struct did did = click_launcher(c, &s, 80, 385);       /* Devices */
	CHECK(did.action == UI_LAUNCH && did.e.what == UI_LAUNCH_USB_REFRESH);
	scene_draw(c, &s, 4);
	shot(c, "settings-devices");
	CHECK(click(c, &s, 80, 346) == UI_NONE);
	/* Add... over Settings: the box in front, Esc closes it */
	did = click_launcher(c, &s, 608, 216);
	CHECK(did.action == UI_NONE);
	scene_draw(c, &s, 4);
	CHECK(ui_wants_keys(c->ui));
	shot(c, "settings-forward-dialog");
	press(c, &s, UI_KEY_ESCAPE);
	CHECK(ui_wants_keys(c->ui));     /* Settings is still open */
	/* ... the box adds a port as it does in the launcher */
	CHECK(click_launcher(c, &s, 608, 216).action == UI_NONE);
	scene_draw(c, &s, 4);
	did = commit(c, &s);
	CHECK(DID(did, UI_LAUNCH_FORWARD_ADD, 0, 0) && !strcmp(did.e.text, "tcp 8080 80"));
	scene_draw(c, &s, 3);
	CHECK(DID(click_launcher(c, &s, 80, 385), UI_LAUNCH_USB_REFRESH, 0, 0));
	/* Done and Settings... again: the page is there, and lists the devices again as it comes up */
	CHECK(click(c, &s, 68, 524) == UI_NONE);
	scene_draw(c, &s, 3);
	CHECK(click(c, &s, 200, 194) == UI_RESUME);             /* (Done closed Settings) */
	scene_draw(c, &s, 3);
	did = click_launcher(c, &s, 500, 194);
	CHECK(did.action == UI_LAUNCH && did.e.what == UI_LAUNCH_USB_REFRESH);
}

/* About: from the menu and the launcher, closed by OK, Return or Esc */
static void test_about_box(struct scene *c)
{
	struct ui_launcher l;
	sample_launcher(&l);
	l.running = true;
	struct ui_state s = { .menu = true, .status_bar = UI_STATUS_BAR_HEIGHT, .settings = &l, .scale_auto = 2 };
	scene_draw(c, &s, 2);
	s.menu = false;
	scene_draw(c, &s, 2);
	s.menu = true;
	scene_draw(c, &s, 4);
	shot(c, "menu-about-button");
	CHECK(!ui_wants_keys(c->ui));
	CHECK(click(c, &s, 200, 364) == UI_NONE);                               /* About Blue... */
	scene_draw(c, &s, 4);
	shot(c, "menu-about");
	CHECK(ui_wants_keys(c->ui));
	press(c, &s, UI_KEY_ESCAPE);                                            /* (the menu stays) */
	CHECK(!ui_wants_keys(c->ui));
	s.menu = false;
	scene_draw(c, &s, 2);
	l.running = false;
	l.machines = 1;
	struct ui_state launcher = { .launcher = &l };
	scene_draw(c, &launcher, 4);
	CHECK(click(c, &launcher, 350, 524) == UI_NONE);                        /* About Blue... */
	scene_draw(c, &launcher, 4);
	shot(c, "about");
	CHECK(ui_wants_keys(c->ui));
	press(c, &launcher, UI_KEY_ESCAPE);
	CHECK(!ui_wants_keys(c->ui));
	CHECK(click(c, &launcher, 350, 524) == UI_NONE);
	scene_draw(c, &launcher, 4);
	CHECK(ui_wants_keys(c->ui));
	struct did quit = click_launcher(c, &launcher, 62, 524);               /* (the launcher is dimmed behind it: and stays there) */
	CHECK(quit.action == UI_NONE);
	scene_draw(c, &launcher, 3);
	CHECK(click(c, &launcher, 493, 388) == UI_NONE);                        /* OK */
	scene_draw(c, &launcher, 3);
	CHECK(!ui_wants_keys(c->ui));
	/* Return is OK */
	CHECK(click(c, &launcher, 350, 524) == UI_NONE);
	scene_draw(c, &launcher, 4);
	press(c, &launcher, UI_KEY_ENTER);
	CHECK(!ui_wants_keys(c->ui));
	CHECK(DID(click_launcher(c, &launcher, 628, 524), UI_LAUNCH_START, 0, 0));      /* (and the launcher works again) */
}

/* ---- Network, Modem and USB & Serial ---- */

static void test_devices_box(struct scene *c)
{
	struct ui_launcher l;
	devices_launcher(&l);
	struct ui_state s = { .launcher = &l };
	scene_draw(c, &s, 4);
	struct did did = click_launcher(c, &s, 80, 385);
	CHECK(did.action == UI_LAUNCH && did.e.what == UI_LAUNCH_USB_REFRESH);               /* (the page asks for the host's devices) */
	scene_draw(c, &s, 4);
	shot(c, "launcher-devices");
	CHECK(click(c, &s, 80, 346) == UI_NONE);
	scene_draw(c, &s, 4);
	shot(c, "launcher-network");
	/* Add...: the box over the page, Add as it is, the Return that does it too, Cancel and Esc */
	CHECK(click_launcher(c, &s, 608, 216).action == UI_NONE);
	scene_draw(c, &s, 4);
	shot(c, "forward-dialog");
	CHECK(ui_wants_keys(c->ui));
	did = click_launcher(c, &s, 497, 399);
	CHECK(DID(did, UI_LAUNCH_FORWARD_ADD, 0, 0) && !strcmp(did.e.text, "tcp 8080 80"));
	scene_draw(c, &s, 3);
	CHECK(!ui_wants_keys(c->ui));
	CHECK(click_launcher(c, &s, 608, 216).action == UI_NONE);
	scene_draw(c, &s, 4);
	did = commit(c, &s);
	CHECK(DID(did, UI_LAUNCH_FORWARD_ADD, 0, 0) && !strcmp(did.e.text, "tcp 8080 80"));
	CHECK(click_launcher(c, &s, 608, 216).action == UI_NONE);
	scene_draw(c, &s, 4);
	CHECK(click_launcher(c, &s, 400, 399).action == UI_NONE);                               /* Cancel */
	scene_draw(c, &s, 3);
	CHECK(!ui_wants_keys(c->ui));
	CHECK(click_launcher(c, &s, 608, 216).action == UI_NONE);
	scene_draw(c, &s, 4);
	press(c, &s, UI_KEY_ESCAPE);                                                            /* (the box, which has no field) */
	CHECK(!ui_wants_keys(c->ui));
	/* ... UDP, other ports (typed over the others'), for every computer */
	CHECK(click_launcher(c, &s, 608, 216).action == UI_NONE);
	scene_draw(c, &s, 4);
	CHECK(click_launcher(c, &s, 370, 276).action == UI_NONE);                               /* UDP */
	CHECK(click_launcher(c, &s, 380, 310).action == UI_NONE);
	scene_draw(c, &s, 2);
	press(c, &s, UI_KEY_END);
	for (unsigned k = 0; k < 6; k++)
		press(c, &s, UI_KEY_BACKSPACE);
	CHECK(click_launcher(c, &s, 500, 399).action == UI_NONE);                               /* (no port: Add is off) */
	scene_draw(c, &s, 3);
	CHECK(ui_wants_keys(c->ui));
	CHECK(click_launcher(c, &s, 380, 310).action == UI_NONE);                               /* (the click took the keys off the field) */
	scene_draw(c, &s, 2);
	type(c, &s, "9000");
	CHECK(click_launcher(c, &s, 380, 336).action == UI_NONE);
	scene_draw(c, &s, 2);
	press(c, &s, UI_KEY_END);
	press(c, &s, UI_KEY_BACKSPACE);
	press(c, &s, UI_KEY_BACKSPACE);
	type(c, &s, "90");
	CHECK(click_launcher(c, &s, 200, 363).action == UI_NONE);                               /* Let other computers connect */
	scene_draw(c, &s, 3);
	shot(c, "forward-dialog-filled");
	did = click_launcher(c, &s, 497, 399);
	CHECK(DID(did, UI_LAUNCH_FORWARD_ADD, 0, 0) && !strcmp(did.e.text, "udp 0.0.0.0:9000 90"));
	scene_draw(c, &s, 3);
	/* a port that isn't one can't be added: letters are typed but the button stays off */
	CHECK(click_launcher(c, &s, 608, 216).action == UI_NONE);
	scene_draw(c, &s, 4);
	CHECK(click_launcher(c, &s, 380, 310).action == UI_NONE);
	scene_draw(c, &s, 2);
	press(c, &s, UI_KEY_END);
	type(c, &s, "x");
	CHECK(click_launcher(c, &s, 500, 399).action == UI_NONE);
	scene_draw(c, &s, 3);
	press(c, &s, UI_KEY_ESCAPE);
	press(c, &s, UI_KEY_ESCAPE);
	CHECK(!ui_wants_keys(c->ui));

	/* the list: a port taken away by its Remove (the buttons of its row) */
	did = click_launcher(c, &s, 615, 241);
	CHECK(DID(did, UI_LAUNCH_FORWARD_REMOVE, 0, 0));
	did = click_launcher(c, &s, 615, 262);
	CHECK(DID(did, UI_LAUNCH_FORWARD_REMOVE, 1, 0));
	CHECK(click(c, &s, 80, 424) == UI_NONE);
	/* the modem's address: typed after what's there, Return says it, leaving the field does too */
	CHECK(click_launcher(c, &s, 400, 304).action == UI_NONE);
	scene_draw(c, &s, 2);
	press(c, &s, UI_KEY_END);
	type(c, &s, "5");
	did = commit(c, &s);
	CHECK(DID(did, UI_LAUNCH_MODEM_LISTEN, 0, 0) && !strcmp(did.e.text, "23235"));
	scene_draw(c, &s, 3);
	CHECK(DID(click_launcher(c, &s, 80, 385), UI_LAUNCH_USB_REFRESH, 0, 0));
	/* the Mac's serial port: a device typed, or one chosen from what the host has */
	snprintf(l.serial_name[0], sizeof l.serial_name[0], "/dev/cu.usbserial-1410");
	snprintf(l.serial_name[1], sizeof l.serial_name[1], "/dev/cu.Keyspan-2");
	l.serials = 2;
	scene_draw(c, &s, 3);
	CHECK(click_launcher(c, &s, 400, 329).action == UI_NONE);
	scene_draw(c, &s, 2);
	press(c, &s, UI_KEY_END);
	type(c, &s, "2");
	did = commit(c, &s);
	CHECK(DID(did, UI_LAUNCH_SERIAL, 0, 0) && !strcmp(did.e.text, "/dev/cu.usbserial-14102"));
	scene_draw(c, &s, 3);
	CHECK(click_launcher(c, &s, 610, 329).action == UI_NONE);               /* (Choose...) */
	scene_draw(c, &s, 4);
	shot(c, "launcher-devices-serial");
	did = click_launcher(c, &s, 500, 367);                                  /* (a pseudo-terminal) */
	CHECK(DID(did, UI_LAUNCH_SERIAL, 0, 0) && !strcmp(did.e.text, "pty"));
	scene_draw(c, &s, 3);
	CHECK(click_launcher(c, &s, 610, 329).action == UI_NONE);
	scene_draw(c, &s, 4);
	did = click_launcher(c, &s, 500, 385);                                  /* (a device of the host's) */
	CHECK(DID(did, UI_LAUNCH_SERIAL, 0, 0) && !strcmp(did.e.text, "/dev/cu.usbserial-1410"));
	scene_draw(c, &s, 3);
	CHECK(click_launcher(c, &s, 610, 329).action == UI_NONE);
	scene_draw(c, &s, 4);
	did = click_launcher(c, &s, 500, 349);                                  /* (none) */
	CHECK(DID(did, UI_LAUNCH_SERIAL, 0, 0) && !strcmp(did.e.text, ""));
	scene_draw(c, &s, 3);
	/* the machine has another: the field follows it, and the list ticks it */
	snprintf(l.serial, sizeof l.serial, "/dev/cu.Keyspan-2");
	scene_draw(c, &s, 4);
	CHECK(click_launcher(c, &s, 610, 329).action == UI_NONE);
	scene_draw(c, &s, 4);
	shot(c, "launcher-devices-serial-set");
	press(c, &s, UI_KEY_ESCAPE);
	scene_draw(c, &s, 3);
	snprintf(l.serial, sizeof l.serial, "/dev/cu.usbserial-1410");
	/* USB: Refresh, a device ticked or not by clicking its row, one that can't be, and one that's gone */
	did = click_launcher(c, &s, 610, 175);
	CHECK(DID(did, UI_LAUNCH_USB_REFRESH, 0, 0));
	did = click_launcher(c, &s, 200, 200);
	CHECK(DID(did, UI_LAUNCH_USB_SET, 0, 0) && !strcmp(did.e.text, "046d:c077"));            /* (it was ticked: off) */
	did = click_launcher(c, &s, 200, 218);
	CHECK(DID(did, UI_LAUNCH_USB_SET, 0, 1) && !strcmp(did.e.text, "0781:5581"));
	did = click_launcher(c, &s, 200, 236);
	CHECK(did.action == UI_NONE);                                                           /* (no free port) */
	did = click_launcher(c, &s, 200, 254);
	CHECK(DID(did, UI_LAUNCH_USB_SET, 0, 0) && !strcmp(did.e.text, "05ac:0221"));
	/* A stale device list can't attach anything on System 7. */
	l.usb_disabled = true;
	l.on[UI_SWITCH_OLD_WORLD] = true;
	scene_draw(c, &s, 4);
	shot(c, "launcher-devices-old-world");
	CHECK(click_launcher(c, &s, 200, 200).action == UI_NONE);
	CHECK(click_launcher(c, &s, 610, 236).action == UI_NONE);
	scene_draw(c, &s, 4);
	did = click_launcher(c, &s, 500, 292);
	CHECK(DID(did, UI_LAUNCH_SERIAL, 0, 0) && !strcmp(did.e.text, "imagewriter"));
	l.usb_disabled = false;
	scene_draw(c, &s, 4);
	shot(c, "launcher-devices-81");
	did = click_launcher(c, &s, 200, 236);
	CHECK(DID(did, UI_LAUNCH_USB_SET, 0, 1) && !strcmp(did.e.text, "0781:5581"));
	l.on[UI_SWITCH_OLD_WORLD] = false;
	scene_draw(c, &s, 4);
	/* a device that's ticked can be unticked when two are chosen (the others can't be ticked, and say why) */
	l.usb[1].why_not[0] = '\0';
	snprintf(l.usb[2].why_not, sizeof l.usb[2].why_not, "The Mac has two USB ports, and two devices are chosen already");
	scene_draw(c, &s, 4);
	CHECK(click_launcher(c, &s, 200, 236).action == UI_NONE);
	/* none: it says why, or that there are none */
	l.usbs = 0;
	snprintf(l.usb_why, sizeof l.usb_why, "libusb-1.0 isn't installed");
	scene_draw(c, &s, 4);
	shot(c, "launcher-devices-no-usb");
	/* the network off or without libslirp is said in red; no ports forwarded says none */
	CHECK(click(c, &s, 80, 346) == UI_NONE);
	l.forwards = 0;
	l.net_problem = true;
	snprintf(l.net_info, sizeof l.net_info, "The network is off for this Mac (Settings): nothing is behind its Ethernet.");
	scene_draw(c, &s, 4);
	shot(c, "launcher-devices-none");
	/* the page asks for the devices once as it comes up, and again when it's come up after another page */
	CHECK(click_launcher(c, &s, 80, 151).action == UI_NONE);                                /* Drives */
	scene_draw(c, &s, 3);
	did = click_launcher(c, &s, 80, 385);
	CHECK(did.action == UI_LAUNCH && did.e.what == UI_LAUNCH_USB_REFRESH);
	scene_draw(c, &s, 3);
	CHECK(click_launcher(c, &s, 80, 151).action == UI_NONE);
}

/* ---- the file browser, over the launcher ---- */

static char tree[512];

static void rmdir_tree(void)
{
	char cmd[700];
	snprintf(cmd, sizeof cmd, "rm -rf '%s'", tree);
	if (system(cmd))
		CHECK(!"rm");
}

static void tree_file(const char *name, size_t size)
{
	char path[700];
	snprintf(path, sizeof path, "%s/%s", tree, name);
	FILE *f = fopen(path, "w");
	if (f) {
		for (size_t k = 0; k < size; k++)
			fputc('x', f);
		fclose(f);
	}
}

static void tree_dir(const char *name)
{
	char path[700];
	snprintf(path, sizeof path, "%s/%s", tree, name);
	mkdir(path, 0755);
}

/* The browser for files, folders and saves, drawn and used with the mouse and the keyboard */
static void test_browser_box(struct scene *c)
{
	snprintf(tree, sizeof tree, "%s/blue-uibrowser-XXXXXX", getenv("TMPDIR") && getenv("TMPDIR")[0] ? getenv("TMPDIR") : "/tmp");
	if (!mkdtemp(tree)) {
		CHECK(!"mkdtemp");
		return;
	}
	char real[PATH_MAX];                                            /* (realpath() wants PATH_MAX) */
	if (realpath(tree, real))
		say(tree, sizeof tree, "%s", real);
	setenv("HOME", tree, 1);
	tree_dir("Disks");
	tree_dir("Disks/Old disks");
	tree_dir("Desktop");
	tree_dir("Documents");
	tree_file("Disks/Mac OS 9.2.2 Hard Disk.img", 2147483648u > 100000 ? 123456789 : 0);
	tree_file("Disks/Mac OS 9 Install.iso", 650000000);
	tree_file("Disks/Notes.txt", 812);
	tree_file("Disks/Disk 1.img", 1474560);
	tree_file("Disks/.hidden", 1);
	tree_file("Disks/Old disks/System 7.img", 1000000);
	char start[600], recent1[600], recent2[600];
	snprintf(start, sizeof start, "%s/Disks", tree);
	snprintf(recent1, sizeof recent1, "%s/Disks/Disk 1.img", tree);
	snprintf(recent2, sizeof recent2, "%s/Disks/Mac OS 9 Install.iso", tree);
	const char *recent[] = { recent1, recent2 };
	struct ui_launcher l;
	sample_launcher(&l);
	struct browser_request rq = { .kind = BROWSER_FILE, .message = "Choose a disk image to add to the Mac", .button = "Choose",
				      .start = start, .place_name = "Disks", .place_path = start, .recent = recent, .recents = 2 };
	struct ui_state s = { .launcher = &l };

	/* the picture the README has: a tidy path, and the places that anyone has */
	struct browser *docs = browser_open(&rq);
	if (docs) {
		snprintf(docs->path_edit, sizeof docs->path_edit, "/Users/me/Disks");
		docs->places = 5;                                               /* (Home, Desktop, Documents, Disks, Computer) */
		docs->place[4] = docs->place[docs->places - 1];
		browser_select(docs, 2);
		s.browser = docs;
		scene_draw(c, &s, 4);
		shot(c, "docs-browser");
		browser_free(docs);
		s.browser = NULL;
		scene_draw(c, &s, 2);
	}

	/* a file clicked is selected, and the button (on now) chooses it */
	struct browser *b = browser_open(&rq);
	CHECK(b != NULL);
	if (!b)
		return;
	s.browser = b;
	scene_draw(c, &s, 4);
	shot(c, "browser-file");
	CHECK(b->selected == -1);
	CHECK(click(c, &s, 568, 443) == UI_NONE && b->state == BROWSER_OPEN);          /* (Choose, off: nothing yet) */
	/* the pointer on a button of the launcher behind (dimmed) shows no tooltip over the browser */
	const size_t bytes = (size_t)(c->w * c->pixels) * (size_t)(c->h * c->pixels) * 3;
	uint8_t *calm = malloc(bytes);
	if (calm) {
		ui_mouse_move(c->ui, 5, 5);
		scene_draw(c, &s, 90);
		memcpy(calm, c->rgb, bytes);
		ui_mouse_move(c->ui, 628, 524);
		scene_draw(c, &s, 90);
		CHECK(memcmp(calm, c->rgb, bytes) == 0);
		ui_mouse_move(c->ui, 5, 5);
		scene_draw(c, &s, 3);
		free(calm);
	}
	/* a click on the launcher behind (dimmed) neither does anything nor brings it up over the browser */
	CHECK(click_launcher(c, &s, 62, 524).action == UI_NONE);
	CHECK(click_launcher(c, &s, 628, 524).action == UI_NONE);
	scene_draw(c, &s, 3);
	CHECK(click(c, &s, 300, 233) == UI_NONE && b->selected == 2);
	scene_draw(c, &s, 2);
	shot(c, "browser-selected");
	CHECK(click(c, &s, 568, 443) == UI_NONE && b->state == BROWSER_CHOSEN);
	char *path = browser_take(b);
	CHECK(path && strstr(path, "Disks/Mac OS 9 Install.iso"));
	free(path);
	browser_free(b);
	s.browser = NULL;
	scene_draw(c, &s, 2);

	/* a folder double-clicked is opened; Up, and the places (Home, Recent), the hidden files, Esc */
	b = browser_open(&rq);
	s.browser = b;
	scene_draw(c, &s, 4);
	double_click(c, &s, 300, 197);
	CHECK(strstr(b->dir, "Disks/Old disks") && b->state == BROWSER_OPEN && b->count == 1);
	CHECK(click(c, &s, 101, 172) == UI_NONE && !strcmp(b->dir + strlen(b->dir) - 5, "Disks"));
	CHECK(b->selected == 0);                                                        /* (the folder it came out of) */
	CHECK(click(c, &s, 100, 215) == UI_NONE && !strcmp(b->dir, tree));            /* Home */
	CHECK(click(c, &s, 100, 269) == UI_NONE && strstr(b->dir, "Disks"));            /* Disks */
	CHECK(click(c, &s, 196, 443) == UI_NONE && b->show_hidden && b->count == 6);
	CHECK(click(c, &s, 196, 443) == UI_NONE && !b->show_hidden && b->count == 5);
	CHECK(click(c, &s, 100, 197) == UI_NONE && b->recent_view && b->count == 2);   /* Recent */
	scene_draw(c, &s, 2);
	shot(c, "browser-recent");
	double_click(c, &s, 300, 197);                                                  /* (a file of Recent: chosen at once) */
	CHECK(b->state == BROWSER_CHOSEN);
	free(browser_take(b));
	browser_free(b);
	s.browser = NULL;
	scene_draw(c, &s, 2);

	/* the keyboard: moving, typing to find, Return to choose; Esc to cancel; backspace for the folder above */
	b = browser_open(&rq);
	s.browser = b;
	scene_draw(c, &s, 4);
	press(c, &s, UI_KEY_DOWN);
	CHECK(b->selected == 0);
	press(c, &s, UI_KEY_DOWN);
	press(c, &s, UI_KEY_DOWN);
	CHECK(b->selected == 2);
	press(c, &s, UI_KEY_UP);
	CHECK(b->selected == 1);
	type(c, &s, "no");
	CHECK(b->selected == 4 && !strcmp(b->entry[4].name, "Notes.txt"));
	press(c, &s, UI_KEY_HOME);
	CHECK(b->selected == 0);
	press(c, &s, UI_KEY_END);
	CHECK(b->selected == 4);
	press(c, &s, UI_KEY_ENTER);                                                     /* (the default button) */
	CHECK(b->state == BROWSER_CHOSEN);
	path = browser_take(b);
	CHECK(path && strstr(path, "Notes.txt"));
	free(path);
	browser_free(b);
	s.browser = NULL;
	scene_draw(c, &s, 2);
	b = browser_open(&rq);
	s.browser = b;
	scene_draw(c, &s, 4);
	press(c, &s, UI_KEY_BACKSPACE);
	CHECK(!strcmp(b->dir, tree));
	press(c, &s, UI_KEY_ESCAPE);
	CHECK(b->state == BROWSER_CANCELLED);
	browser_free(b);
	s.browser = NULL;
	scene_draw(c, &s, 2);

	/* the path typed: after what's there, then Return */
	b = browser_open(&rq);
	s.browser = b;
	scene_draw(c, &s, 4);
	CHECK(click(c, &s, 400, 172) == UI_NONE);
	scene_draw(c, &s, 2);
	CHECK(ui_wants_keys(c->ui));
	press(c, &s, UI_KEY_END);
	type(c, &s, "/Old disks");
	press(c, &s, UI_KEY_ENTER);
	CHECK(strstr(b->dir, "Disks/Old disks") && b->state == BROWSER_OPEN);
	/* (Return ends the field's editing: Backspace is the browser's again, for the folder above) */
	press(c, &s, UI_KEY_BACKSPACE);
	CHECK(!strcmp(b->dir + strlen(b->dir) - 5, "Disks"));
	/* ... a path that isn't there says so, in red */
	CHECK(click(c, &s, 400, 172) == UI_NONE);
	scene_draw(c, &s, 2);
	press(c, &s, UI_KEY_END);
	type(c, &s, "/nowhere");
	press(c, &s, UI_KEY_ENTER);
	scene_draw(c, &s, 2);
	CHECK(strstr(b->error, "No such file") && strstr(b->error, "nowhere"));
	shot(c, "browser-error");
	/* Esc leaves a field first, and then the browser (the box has moved up for the error: a place in both) */
	CHECK(click(c, &s, 400, 172) == UI_NONE);
	scene_draw(c, &s, 2);
	CHECK(ui_wants_keys(c->ui));
	press(c, &s, UI_KEY_ESCAPE);
	CHECK(b->state == BROWSER_OPEN && ui_wants_keys(c->ui));                       /* (it's a box that Esc closes) */
	press(c, &s, UI_KEY_ESCAPE);
	CHECK(b->state == BROWSER_CANCELLED);
	browser_free(b);
	s.browser = NULL;
	scene_draw(c, &s, 2);
	CHECK(!ui_wants_keys(c->ui));

	/* a save: its name typed in place of the one suggested, chosen; asked about if it's there; a new folder made */
	rq = (struct browser_request){ .kind = BROWSER_SAVE, .message = "Where to put the new disk image", .button = "Create",
				       .name = "Notes.txt", .start = start };
	b = browser_open(&rq);
	s.browser = b;
	scene_draw(c, &s, 4);
	CHECK(!strcmp(b->name, "Notes 2.txt"));
	shot(c, "browser-save");
	CHECK(click(c, &s, 370, 406) == UI_NONE);
	scene_draw(c, &s, 2);
	press(c, &s, UI_KEY_END);
	for (unsigned k = 0; k < 11; k++)
		press(c, &s, UI_KEY_BACKSPACE);
	CHECK(!b->name[0] && !browser_can_choose(b));                                   /* (Create is off without a name) */
	type(c, &s, "My Disk.img");
	CHECK(!strcmp(b->name, "My Disk.img"));
	press(c, &s, UI_KEY_ENTER);
	CHECK(b->state == BROWSER_CHOSEN);
	path = browser_take(b);
	CHECK(path && strstr(path, "Disks/My Disk.img"));
	free(path);
	browser_free(b);
	s.browser = NULL;
	scene_draw(c, &s, 2);

	b = browser_open(&rq);
	s.browser = b;
	scene_draw(c, &s, 4);
	CHECK(click(c, &s, 370, 406) == UI_NONE);
	scene_draw(c, &s, 2);
	press(c, &s, UI_KEY_END);
	for (unsigned k = 0; k < 11; k++)
		press(c, &s, UI_KEY_BACKSPACE);
	type(c, &s, "Notes.txt");
	press(c, &s, UI_KEY_ENTER);
	CHECK(b->state == BROWSER_OPEN && browser_asks_replace(b));
	scene_draw(c, &s, 2);
	shot(c, "browser-replace");
	CHECK(click(c, &s, 567, 457) == UI_NONE && b->state == BROWSER_CHOSEN);        /* (Replace) */
	free(browser_take(b));
	browser_free(b);
	s.browser = NULL;
	scene_draw(c, &s, 2);

	b = browser_open(&rq);
	s.browser = b;
	scene_draw(c, &s, 4);
	CHECK(click(c, &s, 566, 157) == UI_NONE);                                       /* New Folder... */
	scene_draw(c, &s, 3);
	shot(c, "browser-new-folder");
	type(c, &s, "Fresh");
	press(c, &s, UI_KEY_ENTER);
	CHECK(strstr(b->dir, "Disks/Fresh") && b->count == 0);
	char made[700];
	struct stat st;
	snprintf(made, sizeof made, "%s/Disks/Fresh", tree);
	CHECK(stat(made, &st) == 0 && S_ISDIR(st.st_mode));
	/* Esc closes that box, not the browser */
	CHECK(click(c, &s, 566, 157) == UI_NONE);
	scene_draw(c, &s, 3);
	press(c, &s, UI_KEY_ESCAPE);
	press(c, &s, UI_KEY_ESCAPE);
	CHECK(b->state == BROWSER_OPEN);
	press(c, &s, UI_KEY_ESCAPE);
	CHECK(b->state == BROWSER_CANCELLED);
	browser_free(b);
	s.browser = NULL;
	scene_draw(c, &s, 2);

	/* a folder's: files shown but not to be chosen */
	rq = (struct browser_request){ .kind = BROWSER_FOLDER, .message = "Choose a folder to show Mac OS as a disk",
				       .button = "Share", .start = start };
	b = browser_open(&rq);
	s.browser = b;
	scene_draw(c, &s, 4);
	shot(c, "browser-folder");
	CHECK(click(c, &s, 300, 233) == UI_NONE && b->selected == -1);                  /* (a file) */
	CHECK(click(c, &s, 300, 215) == UI_NONE && b->selected == 1);                   /* (a folder: Fresh is the other) */
	CHECK(click(c, &s, 566, 443) == UI_NONE && b->state == BROWSER_CHOSEN);
	path = browser_take(b);
	CHECK(path && strstr(path, "Disks/Old disks"));
	free(path);
	browser_free(b);
	s.browser = NULL;
	scene_draw(c, &s, 2);
	rmdir_tree();
}

/*
 * Where the scroll bar's thumb is, in a menu in a 640 x 300 window, which is too short for it: the box is 112 to
 * 528 across and the window's height (3 to 297); the bar is the 15 columns from 512, with an arrow at each end (rows
 * 24 to 37, and 283 to 296) and the trough between. The thumb's top is the row after its black line (or the first below
 * the arrow, where it's at the top), read in a column clear of its grip. -1: no thumb, so no bar
 */
#define TROUGH 0xBB
static int bar_thumb(const struct scene *c)
{
	const int x = box_right(c) - 12;
	for (int y = 38; y < 282; y++)
		if (grey(c, x, y) != TROUGH)
			return grey(c, x, y) == 0 ? y + 1 : y;
	return -1;
}

/* A click that's held for `frames` frames (an arrow repeats), and let go */
static void hold(struct scene *c, const struct ui_state *s, int x, int y, unsigned frames)
{
	ui_mouse_move(c->ui, (float)x, (float)y);
	scene_draw(c, s, 2);
	ui_mouse_button(c->ui, 0, true);
	scene_draw(c, s, frames);
	ui_mouse_button(c->ui, 0, false);
	scene_draw(c, s, 3);
}

/*
 * The menu in a window too short for it: it scrolls (the wheel, the keyboard, the scroll bar), and has a
 * scroll bar to say so, which a menu that fits hasn't
 */
static void test_menu_scroll(struct scene *c)
{
	struct ui_state s = { .menu = true, .status_bar = UI_STATUS_BAR_HEIGHT, .scale_auto = 2, .has_right_click = true,
			      .right_click = true };
	struct ui_drives drives = { .count = 3 };
	s.drives = &drives;
	scene_draw(c, &s, 4);
	shot(c, "menu-scroll");
	const int start = bar_thumb(c);
	CHECK_EQ(start, 38);                                    /* (at the top of what's in the box) */
	CHECK(grey(c, 544, 30) == 0 && grey(c, 544, 100) == 0 && grey(c, 559, 100) == 0);       /* (its lines) */

	/* an arrow scrolls a line, and its opposite undoes that; at the top, the up arrow does nothing */
	CHECK(click(c, &s, 552, 30) == UI_NONE);
	CHECK_EQ(bar_thumb(c), start);
	CHECK(click(c, &s, 552, 289) == UI_NONE);
	const int line = bar_thumb(c);
	CHECK(line > start + 8 && line < start + 18);
	shot(c, "menu-scroll-line");
	CHECK(click(c, &s, 552, 30) == UI_NONE);
	CHECK_EQ(bar_thumb(c), start);

	/* held, an arrow goes on (one line, then after a pause a line each time the key repeats) */
	hold(c, &s, 552, 289, 40);
	CHECK(bar_thumb(c) > line + 20);
	hold(c, &s, 552, 289, 120);
	const int end = bar_thumb(c);
	CHECK(end > 100);                                       /* (the end: the thumb's against the arrow) */
	shot(c, "menu-scroll-end");
	CHECK(click(c, &s, 552, 289) == UI_NONE);
	CHECK_EQ(bar_thumb(c), end);                            /* (no further) */

	/* the trough above the thumb is a page up, and below it a page down; both go as far as they can here */
	CHECK(click(c, &s, 552, 60) == UI_NONE);
	CHECK_EQ(bar_thumb(c), start);
	CHECK(click(c, &s, 552, 270) == UI_NONE);
	CHECK_EQ(bar_thumb(c), end);

	/* the thumb follows the pointer, and goes with it as far as it's moved */
	const int grab = end + 20;
	ui_mouse_move(c->ui, 552, (float)grab);
	scene_draw(c, &s, 2);
	ui_mouse_button(c->ui, 0, true);
	scene_draw(c, &s, 2);
	ui_mouse_move(c->ui, 552, (float)(grab - 40));
	scene_draw(c, &s, 3);
	CHECK_EQ(bar_thumb(c), end - 40);
	ui_mouse_move(c->ui, 200, (float)(grab - 40));          /* (off the bar, it's still held) */
	scene_draw(c, &s, 3);
	CHECK_EQ(bar_thumb(c), end - 40);
	ui_mouse_move(c->ui, 552, (float)(grab - 1000));        /* (and no further than the top) */
	scene_draw(c, &s, 3);
	CHECK_EQ(bar_thumb(c), start);
	ui_mouse_button(c->ui, 0, false);
	scene_draw(c, &s, 3);
	shot(c, "menu-scroll-top");

	/* the wheel, over the box, scrolls it, and the thumb says so */
	ui_mouse_move(c->ui, 320, 150);
	ui_mouse_wheel(c->ui, 0, -30);
	scene_draw(c, &s, 6);
	CHECK_EQ(bar_thumb(c), end);
	ui_mouse_wheel(c->ui, 0, 30);
	scene_draw(c, &s, 6);
	CHECK_EQ(bar_thumb(c), start);

	/* About fits even here. The menu behind it ignores clicks on its scroll bar. */
	ui_mouse_wheel(c->ui, 0, -30);
	scene_draw(c, &s, 6);
	CHECK(click(c, &s, 150, 220) == UI_NONE);
	scene_draw(c, &s, 4);
	CHECK(ui_wants_keys(c->ui));
	CHECK(grey(c, 114, 60) == 0 && grey(c, 525, 240) == 0);   /* the About box's frame */
	shot(c, "menu-scroll-about");
	CHECK(click(c, &s, 552, 30) == UI_NONE);
	press(c, &s, UI_KEY_ESCAPE);
	CHECK(!ui_wants_keys(c->ui));
	CHECK_EQ(bar_thumb(c), end);    /* read the thumb once it's no longer dimmed */
	ui_mouse_move(c->ui, 320, 150);
	ui_mouse_wheel(c->ui, 0, 30);
	scene_draw(c, &s, 6);

	/* the keyboard goes down the menu, which scrolls to keep what it's on in sight (under the title bar and above the frame) */
	for (unsigned k = 0; k < 14; k++)
		press(c, &s, UI_KEY_DOWN);
	scene_draw(c, &s, 4);
	CHECK(bar_thumb(c) > start + 20);
	shot(c, "menu-scroll-keys");
	for (unsigned k = 0; k < 8; k++)
		press(c, &s, UI_KEY_UP);
	scene_draw(c, &s, 4);
	shot(c, "menu-scroll-keys-up");
	for (unsigned k = 0; k < 8; k++)
		press(c, &s, UI_KEY_UP);
	scene_draw(c, &s, 4);
	CHECK(bar_thumb(c) < start + 8);                        /* (the first button's ring in sight: not all the way) */
	shot(c, "menu-scroll-keys-top");
}

/* The Settings box is taller than the window too: it has a bar, and the buttons below it are reached by scrolling */
static void test_settings_scroll(struct scene *c)
{
	struct ui_launcher l;
	sample_launcher(&l);
	l.running = true;
	struct ui_state s = { .menu = true, .settings = &l, .scale_auto = 2 };
	scene_draw(c, &s, 4);
	CHECK(click(c, &s, 490, 44) == UI_NONE);               /* Settings... */
	scene_draw(c, &s, 4);
	shot(c, "settings-scroll");
	const int start = bar_thumb(c);
	CHECK_EQ(start, 38);
	ui_mouse_move(c->ui, 320, 150);
	ui_mouse_wheel(c->ui, 0, -60);
	scene_draw(c, &s, 6);
	shot(c, "settings-scroll-end");
	CHECK_EQ(bar_thumb(c), start);    /* the options pane scrolled, leaving the sidebar in place */
	ui_mouse_move(c->ui, 90, 150);
	scene_draw(c, &s, 40);
	ui_mouse_wheel(c->ui, 0, -60);
	scene_draw(c, &s, 6);
	CHECK(bar_thumb(c) > start + 30);
	CHECK(click(c, &s, 96, 274) == UI_NONE);                /* Done, below what the window shows: back to the menu */
	scene_draw(c, &s, 4);
	CHECK_EQ(box_right(c), 559);
}

static void test_compact_launcher(struct scene *c)
{
	struct ui_launcher l;
	devices_launcher(&l);
	struct ui_state s = { .launcher = &l };
	struct ui_rect box;
	scene_draw(c, &s, 4);
	CHECK(ui_bounds(c->ui, &box) && box.x >= 0 && box.x + box.w <= c->w);
	shot(c, "launcher-compact");
	CHECK(click(c, &s, box.x + 30, box.y + 114) == UI_NONE);   /* startup icon */
	scene_draw(c, &s, 3);
	shot(c, "launcher-compact-startup");
	CHECK(DID(click_launcher(c, &s, box.x + 80, box.y + 184), UI_LAUNCH_SWITCH, UI_SWITCH_NVRAM, 0));
}

void test_ui(void)
{
	struct scene c;
	if (!scene_open(&c, 640, 480, 1)) {
		printf("ui: no SDL2 with a software renderer here: skipped\n");
		scene_close(&c);
		return;
	}
	test_menu(&c);
	test_menu_right_click(&c);
	scene_close(&c);
	if (scene_open(&c, 640, 300, 1)) {
		test_menu_scroll(&c);
		test_settings_scroll(&c);
	}
	scene_close(&c);
	if (scene_open(&c, 512, 384, 1))
		test_compact_launcher(&c);
	scene_close(&c);
	/* (BLUE_TEST_UI_PIXELS=2: the launcher's pictures for high-density displays, as the README's) */
	const char *density = getenv("BLUE_TEST_UI_PIXELS");
	if (!scene_open(&c, 700, 600, density && density[0] == '2' ? 2.0f : 1.0f))
		return;
	test_launcher_window(&c);
	test_settings_box(&c);
	test_settings_tooltip(&c);
	test_settings_prompt(&c);
	test_menu_docs(&c);
	test_machines_box(&c);
	test_devices_box(&c);
	test_devices_in_run(&c);
	test_about_box(&c);
	test_browser_box(&c);
	scene_close(&c);
}
