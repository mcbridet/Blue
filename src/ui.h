/*
 * The window's menu (F12), prompts and status bar, made with Dear ImGui
 * (third_party/imgui) and drawn as Mac OS 8's Platinum, in Chicago (font.h),
 * with the SDL2 renderer display.c loads at run time: this takes the SDL
 * functions it draws with from there, so it needs none at build time either.
 */
#ifndef BLUE_UI_H
#define BLUE_UI_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#include "drive_slots.h"
#include "pad.h"
#include "keyboard.h"
#include "throttle.h"

struct ui;
struct browser;

struct ui_rect {                        /* (an SDL_Rect) */
	int x, y, w, h;
};

/* The SDL2 renderer and the functions (SDL 2.0.18 and later) the menu draws with */
struct ui_renderer {
	void *renderer;
	void *(*CreateTexture)(void *renderer, uint32_t format, int access, int w, int h);
	void (*DestroyTexture)(void *texture);
	int (*UpdateTexture)(void *texture, const struct ui_rect *rect, const void *pixels, int pitch);
	int (*SetTextureBlendMode)(void *texture, int mode);
	int (*SetTextureScaleMode)(void *texture, int mode);
	int (*RenderSetScale)(void *renderer, float x, float y);
	int (*RenderSetClipRect)(void *renderer, const struct ui_rect *rect);
	int (*RenderGeometryRaw)(void *renderer, void *texture, const float *xy, int xy_stride, const void *color,
				 int color_stride, const float *uv, int uv_stride, int vertices, const void *indices,
				 int count, int index_size);
	/* the host's clipboard, for the text fields' copy and paste (any may be NULL: they have a clipboard of their own then) */
	char *(*GetClipboardText)(void);
	int (*SetClipboardText)(const char *text);
	void (*Free)(void *memory);
};

enum ui_key { UI_KEY_TAB, UI_KEY_LEFT, UI_KEY_RIGHT, UI_KEY_UP, UI_KEY_DOWN, UI_KEY_SPACE, UI_KEY_ENTER,
	      /* (for text fields, and the file browser) */
	      UI_KEY_ESCAPE, UI_KEY_BACKSPACE, UI_KEY_DELETE, UI_KEY_HOME, UI_KEY_END, UI_KEY_PAGE_UP, UI_KEY_PAGE_DOWN,
	      UI_KEY_A, UI_KEY_C, UI_KEY_V, UI_KEY_X };

#define UI_DRIVES (DRIVE_SLOTS + 1)     /* CD-ROM drives plus the floppy drive */
#define UI_USB_PORTS 2                  /* the Mac's USB ports */
#define UI_USB_DEVICES 12               /* the host's USB devices listed */
#define UI_SCALES 5                     /* the window's scales: Auto, 1x to 4x */

/* What the user chose in the menu (or a prompt's buttons) */
enum ui_action { UI_NONE, UI_RESUME, UI_RESTART, UI_SHUT_DOWN, UI_SCREENSHOT, UI_FULLSCREEN, UI_STATUS_BAR,
		 UI_CAPTURE_MOUSE, UI_RELEASE_MOUSE, UI_TURN_OFF, UI_PROMPT_YES, UI_PROMPT_NO,
		 UI_PROMPT_ALT,                 /* (a prompt's third button, on the left: Don't Ask Again) */
		 UI_INSTALL_TOOLS,              /* (the offer to install the guest tools, asked for) */
		 UI_SHARE_REFRESH,              /* (the shared folder's volume put away, written back, offered again) */
		 UI_PADS,                       /* (game controllers as the keyboard and mouse, or not) */
		 UI_MIC,                        /* (sound input from the host's microphone, or silence) */
		 UI_RIGHT_CLICK,                /* (the host's right button as a Control-click, or nothing) */
		 UI_PAD_EDIT,                   /* (a change to a mapping of them: ui_pad_edit()) */
		 UI_PAD_MAPPINGS,               /* (the menu's own: its mappings shown) */
		 UI_MODEM_HANG_UP,              /* (the modem's call ended) */
		 UI_EJECT,                      /* (+ the drive's number in the menu's list) */
		 UI_EJECT_LAST = UI_EJECT + UI_DRIVES - 1,
		 UI_INSERT,                     /* (likewise: an image chosen with the host's file chooser) */
		 UI_INSERT_LAST = UI_INSERT + UI_DRIVES - 1,
		 UI_SCALE,                      /* (+ the scale chosen: 0 Auto, else display pixels to a screen pixel) */
		 UI_SCALE_LAST = UI_SCALE + UI_SCALES - 1,
		 UI_USB_REFRESH,                /* (the host's USB devices listed again) */
		 UI_USB_DISCONNECT,             /* (+ the Mac's port: 0 or 1) */
		 UI_USB_DISCONNECT_LAST = UI_USB_DISCONNECT + UI_USB_PORTS - 1,
		 UI_USB_CONNECT,                /* (+ the host's device's number in the menu's list) */
		 UI_USB_CONNECT_LAST = UI_USB_CONNECT + UI_USB_DEVICES - 1,
		 UI_LAUNCH,                     /* (the launcher's, or the menu's Settings: ui_launch_event() says what) */
		 UI_INTEGER_SCALE,              /* (whole-number scaling only, or not: the window's) */
		 UI_SEAMLESS,                   /* (seamless mode: Mac OS's windows among the host's) */
		 UI_SHOW_DESKTOP,               /* (... with the Mac's desktop shown in place, for its icons) */
		 UI_THROTTLE, UI_THROTTLE_LAST = UI_THROTTLE + CPU_PRESETS - 1 };

/* What becomes of the mouse after the menu */
enum ui_mouse {
	UI_MOUSE_FOLLOWS,               /* the Mac's cursor shows: it follows the pointer */
	UI_MOUSE_CAPTURED,              /* the Mac hides its cursor: the pointer is captured */
	UI_MOUSE_RELEASED,              /* ... but the user let it go */
};

/* The drives with removable media, as the menu shows them */
struct ui_drive {
	char name[24];                  /* "Floppy drive", "CD-ROM drive 2" */
	char in[64];                    /* the image in it ("": it's empty) */
	bool locked;                    /* ... read-only (CDs always are: not said) */
	bool in_use;                    /* ... mounted in Mac OS, which is then the one to eject it */
};

struct ui_drives {
	unsigned count;
	struct ui_drive drive[UI_DRIVES];
	char next[200];                 /* the floppy images that go in as Mac OS ejects the one in ("": none) */
	/* the shared folder's volume, if Mac OS can put it away during the run ("": none) */
	char share[64];                 /* its name */
	char share_why_not[240];        /* why Refresh is disabled ("": it isn't) */
	bool share_changed;             /* the folder has changed on the host since the volume was made */
};

/* The game controllers, as the menu shows them */
struct ui_usb_device {
	char name[96];                  /* the maker's and product's names, or its IDs */
	char about[64];                 /* "05ac:0201, full speed" */
	char why_not[200];              /* why it can't be connected ("": it can) */
	bool password;                  /* macOS's own driver has it: taking it asks for an administrator's password */
};

struct ui_usb {
	char port[UI_USB_PORTS][112];   /* what's plugged into the Mac's ports ("": nothing) */
	unsigned count;                 /* the host's devices (hubs left out) */
	struct ui_usb_device dev[UI_USB_DEVICES];
	char why_none[240];             /* why there are no host devices to take ("": there are) */
};

#define UI_PAD_TYPES (PAD_MAX + 1)
#define UI_PAD_ID 64

struct ui_pad_type {
	char id[UI_PAD_ID];             /* ("": all of them; else a type's, settings.h's) */
	char name[PAD_NAME];            /* "All controllers", or a pad's */
	bool own;                       /* (a type's) it has a mapping of its own, else the one for all */
	struct pad_map map;             /* the mapping it has */
};

struct ui_pads {
	unsigned count;                 /* connected */
	char names[200];                /* ... their names */
	bool on;                        /* mapped to the keyboard and mouse (the menu's checkbox) */
	char mapping[200];              /* ... how ("as an AppleJack, by marathon.ppc's mapping") */
	/* Blue's mappings, for all of them and for the types plugged in, and where they're kept (or why not) */
	unsigned types;
	struct ui_pad_type type[UI_PAD_TYPES];
	char kept[1100];
};

/* A change to a mapping (UI_PAD_EDIT): to the type with this id, ui_pad_type's */
enum ui_pad_change {
	UI_PAD_SET,                     /* a control does `action` */
	UI_PAD_STICK,                   /* a stick (`control`: 0 left, 1 right) is `mode` (PAD_STICK_*) */
	UI_PAD_OWN,                     /* the type has a mapping of its own (`mode` 1: the one for all, copied) or not */
	UI_PAD_RESTORE,                 /* the mapping is Blue's default */
};

struct ui_pad_edit {
	char id[UI_PAD_ID];
	enum ui_pad_change change;
	unsigned control, mode;
	struct pad_switch action;
};

/*
 * The launcher: the window before there's a Mac, where the machine to start
 * is chosen. It shows an ui_launcher, and what's done in it comes back as
 * UI_LAUNCH, with a ui_launch_event(): the chosen file, folder or place
 * for a new disk (the host's chooser) comes with it from the window.
 */
#define UI_LAUNCH_DRIVES DRIVE_SLOTS
#define UI_LAUNCH_FLOPPIES 16           /* (NK_MAX_FLOPPIES) */

enum ui_launch_what {
	UI_LAUNCH_QUIT,
	UI_LAUNCH_START,
	UI_LAUNCH_ADD_DISK,             /* a disk image, to choose */
	UI_LAUNCH_ADD_CDROM,            /* a CD image, to choose */
	UI_LAUNCH_ADD_EMPTY_CDROM,
	UI_LAUNCH_CHANGE,               /* index: another image for that drive, to choose */
	UI_LAUNCH_REMOVE,               /* index: that drive */
	UI_LAUNCH_ADD_FLOPPY,           /* a floppy image, to choose */
	UI_LAUNCH_REMOVE_FLOPPIES,
	UI_LAUNCH_SHARE,                /* a folder to share, to choose */
	UI_LAUNCH_REMOVE_SHARE,
	UI_LAUNCH_RAM,                  /* value: megabytes */
	UI_LAUNCH_THROTTLE,            /* value: nominal MHz, 0 for Unlimited */
	UI_LAUNCH_KEYBOARD,             /* value: the keyboard's handler ID (keyboard.h) */
	UI_LAUNCH_SCALE,                /* value: 0 for Auto, else 1 to 4 */
	UI_LAUNCH_SWITCH,               /* index: which (ui_launch_switch), value: 1 (on) or 0 */
	UI_LAUNCH_NEW_DISK,             /* value: its size in megabytes, index: 1 for HFS+ (else HFS); where it goes is to choose */
	UI_LAUNCH_RESIZE,               /* index: that drive's image, made bigger; value: its new size in megabytes */
	UI_LAUNCH_APPLY,                /* (Settings in a run) restart now, with the machine chosen */
	UI_LAUNCH_APPLY_SHUTDOWN,       /* ... or when Mac OS has shut down, which it's asked to */
	UI_LAUNCH_CHOOSE_FILE,          /* index: which file (ui_launch_file): to choose */
	UI_LAUNCH_SET_FILE,             /* index: which; text: its path, typed ("": none) */
	UI_LAUNCH_MACHINE_SWITCH,       /* text: the name of the machine to be the one chosen */
	UI_LAUNCH_MACHINE_NEW,          /* text: the name of a machine with nothing in it yet, which is then the one chosen */
	UI_LAUNCH_MACHINE_DUPLICATE,    /* text: the name of a copy of the one chosen, which it then is */
	UI_LAUNCH_MACHINE_RENAME,       /* text: the one chosen's new name */
	UI_LAUNCH_MACHINE_DELETE,       /* the one chosen, with no image of its taken away; another is the one chosen */
	UI_LAUNCH_FORWARD_ADD,          /* text: "PROTO [ADDRESS:]HOSTPORT GUESTPORT": a host port for the Mac to serve on */
	UI_LAUNCH_FORWARD_REMOVE,       /* index: that forwarded port */
	UI_LAUNCH_MODEM_LISTEN,         /* text: "[ADDRESS:]PORT" the modem answers calls on ("": none) */
	UI_LAUNCH_USB_SET,              /* text: a device's spec (a row's), value: 1 to connect it at startup, 0 not to */
	UI_LAUNCH_USB_REFRESH,          /* the host's USB devices, listed again (and its serial devices) */
	UI_LAUNCH_SERIAL,               /* text: the host device the Mac's serial port is on, or "pty" ("": the Mac has none) */
	UI_LAUNCH_MOVE_DRIVE,           /* index: drive to move in startup order; value: -1 up, +1 down */
};

/* Paths on Mac & Startup and Modem */
enum ui_launch_file { UI_FILE_ROM, UI_FILE_NVRAM, UI_FILE_PHONEBOOK, UI_FILE_ENABLER, UI_FILES };

#define UI_LAUNCH_FORWARDS 16           /* (SETTINGS_FORWARDS) */
#define UI_LAUNCH_USBS 16               /* the devices USB & Serial lists: the host's, and the Mac's that aren't plugged in */
#define UI_LAUNCH_LISTEN 64             /* (SETTINGS_LISTEN) */
#define UI_LAUNCH_SERIALS 12            /* the host's serial devices USB & Serial offers */
#define UI_LAUNCH_SERIAL_PATH 256       /* (SERIAL_PATH) */
#define UI_MACHINES 16                  /* (SETTINGS_MACHINES) */
#define UI_MACHINE_NAME 64              /* (SETTINGS_NAME) */
#define UI_RECENT_KINDS 4               /* (SETTINGS_RECENTS) */
#define UI_RECENTS 8                    /* (SETTINGS_RECENT) */
#define UI_RECENT_PATH 512              /* (a longer path isn't offered again) */

enum ui_launch_switch {
	UI_SWITCH_INTEGER_SCALE, UI_SWITCH_STATUS_BAR, UI_SWITCH_SEAMLESS, UI_SWITCH_NET,
	UI_SWITCH_SWAP_OPTION_COMMAND,
	UI_SWITCH_MODEM,
	UI_SWITCH_SOUND, UI_SWITCH_GPU, UI_SWITCH_NVRAM,
	UI_SWITCH_MIC, UI_SWITCH_RIGHT_CLICK,   /* (the settings file's, for every machine: not a machine's lines) */
	UI_SWITCH_SKIP_LAUNCHER,
	UI_SWITCH_OLD_WORLD,
	UI_SWITCH_G4,
	UI_SWITCH_BOOT_FLOPPY,
	UI_SWITCH_FAST_START, UI_SWITCH_IDLE_SLEEP, UI_SWITCH_JIT, UI_SWITCH_FAST_MEMORY, UI_SWITCH_LOOP_OPTIMISATION,
	UI_SWITCHES
};

#define UI_LAUNCH_TEXT 1024             /* the longest text of an event: a path */

struct ui_launch_event {
	enum ui_launch_what what;
	int index, value;
	char text[UI_LAUNCH_TEXT];      /* (UI_LAUNCH_SET_FILE's) */
};

/* A drive's, a floppy's or the shared folder's image: where it is, and whether it's there */
struct ui_launch_item {
	bool cdrom;
	bool missing;                   /* the file isn't there */
	char name[96];                  /* its name ("": an empty CD-ROM drive) */
	char where[160];                /* the folder it's in */
	uint64_t size;                  /* (a disk drive's) the image's size in bytes, 0 if unknown */
	bool busy;                      /* (in a run) the Mac has it: it can't be resized now */
};

/* A host port forwarded to the Mac's */
struct ui_launch_forward {
	bool udp;
	char address[16];               /* "127.0.0.1" (this computer only), "0.0.0.0" (every address) or another */
	unsigned host_port, guest_port;
};

/* A USB device in USB & Serial's list: one of the host's, or one the Mac connects at startup that isn't plugged in */
struct ui_launch_usb {
	char spec[24];                  /* what it's set by (VID:PID, or where it's plugged in, as the machine has it) */
	char name[96];
	char about[64];                 /* "046d:c077, full speed" ("": not plugged in) */
	char why_not[200];              /* why it can't be chosen ("": it can) */
	bool present;                   /* it's plugged in to the host */
	bool saved;                     /* the Mac connects it at startup */
	bool connected;                 /* it's on one of the Mac's ports now (a run's) */
	bool password;                  /* macOS's own driver has it: it asks for an administrator's password */
};

struct ui_launcher {
	unsigned drives;
	struct ui_launch_item drive[UI_LAUNCH_DRIVES];
	bool drives_full;               /* no room for another (the shared folder takes one) */
	unsigned floppies;
	struct ui_launch_item floppy[UI_LAUNCH_FLOPPIES];
	bool share;                     /* a folder is shared: */
	struct ui_launch_item folder;
	unsigned ram_mb;
	unsigned throttle_mhz;
	uint8_t keyboard;               /* its handler ID (keyboard.h) */
	int scale;                      /* 0: Auto, else 1 to 4 */
	bool on[UI_SWITCHES];
	bool can_start;
	char status[400];               /* what the Mac starts up from, or why it can't */
	char kept[400];                 /* where the machine is kept, or why it isn't */
	char disks[512];                /* the folder Blue puts new disks in ("": none) */
	/* the machines there are: the one chosen first, then the others by name */
	unsigned machines;
	char machine[UI_MACHINES][UI_MACHINE_NAME];
	bool machines_edit;             /* ... they can be changed between, made, renamed and deleted (not in a run) */
	/* what was used lately that's still there, the newest first, for the file browser (settings.h's kinds: disks, CDs, floppies, folders) */
	unsigned recents[UI_RECENT_KINDS];
	char recent[UI_RECENT_KINDS][UI_RECENTS][UI_RECENT_PATH];
	/* Network, Modem and USB & Serial: the ports forwarded, the modem's address, the USB devices, and how the network is */
	unsigned forwards;
	struct ui_launch_forward forward[UI_LAUNCH_FORWARDS];
	char modem_listen[UI_LAUNCH_LISTEN];    /* "[ADDRESS:]PORT" calls come in on ("": none) */
	char serial[UI_LAUNCH_SERIAL_PATH];     /* the host device the Mac's serial port is on, or "pty" ("": none) */
	unsigned serials;                       /* the host's serial devices that can be chosen (as last listed) */
	char serial_name[UI_LAUNCH_SERIALS][UI_LAUNCH_SERIAL_PATH];
	char serial_info[300];                  /* in a run: what the port is on, or why it has no device ("": nothing to say) */
	bool serial_problem;                    /* ... it has no device it should have (shown as a problem) */
	unsigned usbs;
	struct ui_launch_usb usb[UI_LAUNCH_USBS];
	unsigned usbs_saved;            /* ... how many the Mac connects at startup (it has two ports) */
	bool usb_disabled;              /* system without USB: keep serial settings available */
	bool gpu_disabled;              /* no RAVE support on the selected startup disk */
	char usb_why[240];              /* why there are no host devices to list ("": there may be) */
	char net_info[400];             /* the Mac's network, in words */
	bool net_problem;               /* ... and it isn't working, or off (shown as a problem) */
	char file[UI_FILES][UI_LAUNCH_TEXT];    /* the paths ("": none) */
	char enabler_hint[128];         /* what the selected startup system needs */
	bool file_missing[UI_FILES];    /* ... one that isn't there (a keep for NVRAM needn't be) */
	/* Settings, in a run: */
	bool running;                   /* it's that (the window's scale, whole-number scaling and status bar are the run's own) */
	bool pending;                   /* what's chosen needs a restart to apply */
	bool armed;                     /* ... which waits for Mac OS to shut down */
	char news[400];                 /* what the last thing done said ("": nothing) */
};

/* What was done in it (after ui_draw() gave UI_LAUNCH) */
void ui_launch_event(const struct ui *u, struct ui_launch_event *out);

/* The status bar's lights (the microphone's only while it's open) */
enum ui_led { UI_LED_CPU, UI_LED_DISK, UI_LED_CDROM, UI_LED_FLOPPY, UI_LED_NET, UI_LED_MIC, UI_LEDS };

struct ui_light {
	uint8_t level;                  /* how brightly it's lit: 0 (off) to 255 */
	uint8_t nap;                    /* ... and softly blue, the processor's while it naps: 0 to 255 */
	bool write;                     /* amber (written to) rather than green */
	bool absent;                    /* there's no such device: it's dimmed */
	bool hidden;                    /* ... not even shown (the floppy drive's, without one) */
};

/* What the status bar shows */
struct ui_status {
	struct ui_light light[UI_LEDS];
	uint32_t mhz;                   /* the processor's speed (millions of instructions a second): 0 not known */
	/* bytes a second each device read (or received) and wrote (or sent); a CD-ROM's only reads */
	uint64_t in[UI_LEDS], out[UI_LEDS];
};

/* What's drawn */
struct ui_state {
	bool menu;                      /* the menu is open */
	float status_bar;               /* the status bar's height, at the bottom of the window (0: none) */
	struct ui_status bar;
	/* what the menu shows */
	bool fullscreen;
	unsigned throttle_mhz;
	enum ui_mouse mouse;
	const char *news;               /* (where a screenshot went, say), or NULL */
	/* a question or news over the screen (the guest runs on), or NULL: its buttons (`no`, `alt` may be NULL) */
	const char *prompt, *prompt_yes, *prompt_no, *prompt_alt;
	const struct ui_drives *drives; /* the drives with removable media, or NULL without any */
	const struct ui_pads *pads;     /* the game controllers, or NULL if the window can't have any */
	const char *mic;                /* the microphone: what it's doing ("in use"), or NULL (not shown) */
	bool mic_on;                    /* ... sound input on (the menu's checkbox; off: Mac OS records silence) */
	bool has_right_click;           /* the menu has the right mouse button's checkbox (a machine says so: see display.h) */
	bool right_click;               /* ... the button is a Control-click (off: it does nothing) */
	/* the menu's Install Guest Tools... (`tools`), and why it's disabled (or NULL) */
	bool tools;
	const char *tools_why_not;
	/* the window's scale chosen (0: Auto), and Auto's (display pixels to a screen pixel) */
	unsigned scale, scale_auto;
	/* the modem: what it's doing ("Modem: connected to host:port"; NULL: there's none), with a call to hang up */
	const char *modem;
	bool modem_call;
	const struct ui_usb *usb;       /* USB: the Mac's ports and the host's devices, or NULL (not shown) */
	/* the launcher, in the window's place (no menu, no status bar), or NULL */
	const struct ui_launcher *launcher;
	/* the menu's Settings: the machine the run is of, to change (NULL: none) */
	const struct ui_launcher *settings;
	bool integer;                   /* ... the window scales by whole numbers only */
	/* seamless mode: whether it's chosen, active now, showing the Mac's desktop, or why it can't be chosen */
	bool seamless, seamless_active, show_desktop;
	const char *seamless_why_not;
	/* the file browser, over whatever else is shown (NULL: none): the window's, which ui_draw() uses and changes */
	struct browser *browser;
};

#define UI_STATUS_BAR_HEIGHT 24         /* in the window's units */

struct ui *ui_open(const struct ui_renderer *r);
void ui_close(struct ui *u);

/* Input, in the window's units (points on high-density displays) */
void ui_mouse_move(struct ui *u, float x, float y);
void ui_mouse_button(struct ui *u, int button, bool down);      /* (0: primary) */
void ui_mouse_wheel(struct ui *u, float dx, float dy);
void ui_key(struct ui *u, enum ui_key key, bool down);    /* (Enter: the default button; Space: the focused one) */
void ui_text(struct ui *u, const char *utf8);             /* typed text: for the field being edited */
void ui_modifiers(struct ui *u, bool shift, bool ctrl, bool alt, bool super);

/*
 * Whether keys are the window's boxes' and not the menu's: a text field is being edited, or a box that Esc
 * closes (the file browser, a dialog) is open. (Esc is then the box's, not the menu's close.)
 */
bool ui_wants_keys(const struct ui *u);

/* Whether the menu waits for a key to give a controller's button (any key then: ui_capture_key(), an ADB key's) */
bool ui_capturing(const struct ui *u);
void ui_capture_key(struct ui *u, uint8_t adb_key, bool down);

/* The change UI_PAD_EDIT says was made (after ui_draw()) */
void ui_pad_edit(const struct ui *u, struct ui_pad_edit *out);

/* The bounding box (in window units, shadow included) of the boxes drawn by the last ui_draw(); false if none. */
bool ui_bounds(const struct ui *u, struct ui_rect *out);

/*
 * Draws the status bar, a prompt and the menu (whichever are shown) over what
 * the renderer has drawn so far, in a window of w x h units at `density`
 * pixels each, `seconds` after the last time.
 */
enum ui_action ui_draw(struct ui *u, const struct ui_state *s, int w, int h, float density, double seconds);

#ifdef __cplusplus
}
#endif

#endif
