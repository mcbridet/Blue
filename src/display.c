#include "display.h"

#include <dlfcn.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#ifdef __APPLE__
#include <sys/event.h>
#endif

#include "adb.h"
#include "browser.h"
#include "chooser.h"
#include "density.h"
#include "hostlib.h"
#include "icon.h"
#include "menubar.h"
#include "pad.h"
#include "printdialog.h"
#include "seamless_host.h"
#include "wheel.h"
#include "ui.h"

/* The parts of the SDL2 ABI we use (stable across SDL 2.x). */
#define SDL_INIT_VIDEO 0x00000020u
#define SDL_INIT_GAMECONTROLLER 0x00002000u
#define SDL_WINDOWPOS_CENTERED 0x2FFF0000
#define SDL_WINDOWPOS_CENTERED_DISPLAY(k) (0x2FFF0000 | (k))
#define SDL_WINDOW_FULLSCREEN 0x00000001u
#define SDL_WINDOW_HIDDEN 0x00000008u
#define SDL_WINDOW_RESIZABLE 0x00000020u
#define SDL_WINDOW_MAXIMIZED 0x00000080u
#define SDL_WINDOW_INPUT_FOCUS 0x00000200u
#define SDL_WINDOW_ALLOW_HIGHDPI 0x00002000u
#define SDL_WINDOW_FULLSCREEN_DESKTOP 0x00001001u
#define SDL_RENDERER_SOFTWARE 0x00000001u
#define SDL_RENDERER_TARGETTEXTURE 0x00000008u
#define SDL_PIXELFORMAT_ARGB8888 0x16362004u
#define SDL_TEXTUREACCESS_STATIC 0
#define SDL_TEXTUREACCESS_STREAMING 1
#define SDL_TEXTUREACCESS_TARGET 2
#define SDL_BLENDMODE_NONE 0
#define SDL_BLENDMODE_BLEND 1
#define SDL_BLENDFACTOR_ZERO 1
#define SDL_BLENDFACTOR_ONE 2
#define SDL_BLENDFACTOR_ONE_MINUS_SRC_COLOR 4
#define SDL_BLENDFACTOR_ONE_MINUS_DST_COLOR 8
#define SDL_BLENDOPERATION_ADD 1
#define SDL_HINT_NORMAL 1
#define SDL_HINT_OVERRIDE 2
#define SDL_HINT_RENDER_SCALE_QUALITY "SDL_RENDER_SCALE_QUALITY"   /* read when a texture is made */
#define SDL_HINT_WAYLAND_SCALE_TO_DISPLAY "SDL_VIDEO_WAYLAND_SCALE_TO_DISPLAY"
#define SDL_QUIT 0x100u
#define SDL_WINDOWEVENT 0x200u
#define SDL_WINDOWEVENT_SHOWN 1u
#define SDL_WINDOWEVENT_EXPOSED 3u
#define SDL_WINDOWEVENT_MOVED 4u
#define SDL_WINDOWEVENT_RESIZED 5u      /* by the user or the window manager, not by us */
#define SDL_WINDOWEVENT_SIZE_CHANGED 6u /* by anyone */
#define SDL_WINDOWEVENT_ENTER 10u
#define SDL_WINDOWEVENT_LEAVE 11u
#define SDL_WINDOWEVENT_FOCUS_GAINED 12u
#define SDL_WINDOWEVENT_FOCUS_LOST 13u
#define SDL_WINDOWEVENT_DISPLAY_CHANGED 18u     /* (2.0.18) */
#define SDL_KEYDOWN 0x300u
#define SDL_KEYUP 0x301u
#define SDL_TEXTINPUT 0x303u            /* (UTF-8 typed, by the host's keyboard layout and input methods) */
#define KMOD_SHIFT 0x0003u
#define KMOD_CTRL 0x00C0u
#define KMOD_ALT 0x0300u
#define KMOD_GUI 0x0C00u
#define SDL_MOUSEMOTION 0x400u
#define SDL_MOUSEBUTTONDOWN 0x401u
#define SDL_MOUSEBUTTONUP 0x402u
#define SDL_MOUSEWHEEL 0x403u
#define SDL_MOUSEWHEEL_FLIPPED 1u
#define SDL_CONTROLLERAXISMOTION 0x650u
#define SDL_CONTROLLERBUTTONDOWN 0x651u
#define SDL_CONTROLLERBUTTONUP 0x652u
#define SDL_CONTROLLERDEVICEADDED 0x653u        /* (which: the joystick's device index) */
#define SDL_CONTROLLERDEVICEREMOVED 0x654u      /* (which: its instance ID, as in the others) */
#define SDL_JOYSTICK_TYPE_GAMECONTROLLER 1
#define SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS "SDL_GAMECONTROLLER_USE_BUTTON_LABELS"
#define SDL_HINT_AUTO_UPDATE_JOYSTICKS "SDL_AUTO_UPDATE_JOYSTICKS"
#define SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS "SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS"
#define SDL_CONTROLLER_VIRTUAL_BUTTONS 15       /* (A to the D-pad's right: a virtual one's buttons, in SDL's order) */
#define SDL_CLIPBOARDUPDATE 0x900u
#define SDL_RENDER_TARGETS_RESET 0x2000u /* (render targets lost what was drawn in them) */
#define SDL_DROPFILE 0x1000u
#define SDL_DROPTEXT 0x1001u
#define SDL_USEREVENT 0x8000u           /* (ours: a wake-up from the machine's thread) */
#define SDL_SCANCODE_A 4u
#define SDL_SCANCODE_C 6u
#define SDL_SCANCODE_V 25u
#define SDL_SCANCODE_X 27u
#define SDL_SCANCODE_RETURN 40u
#define SDL_SCANCODE_ESCAPE 41u
#define SDL_SCANCODE_BACKSPACE 42u
#define SDL_SCANCODE_TAB 43u
#define SDL_SCANCODE_SPACE 44u
#define SDL_SCANCODE_CAPSLOCK 57u
#define SDL_SCANCODE_F12 69u
#define SDL_SCANCODE_HOME 74u
#define SDL_SCANCODE_PAGEUP 75u
#define SDL_SCANCODE_DELETE 76u
#define SDL_SCANCODE_END 77u
#define SDL_SCANCODE_PAGEDOWN 78u
#define SDL_SCANCODE_RIGHT 79u
#define SDL_SCANCODE_LEFT 80u
#define SDL_SCANCODE_DOWN 81u
#define SDL_SCANCODE_UP 82u
#define SDL_SCANCODE_KP_ENTER 88u
#define SDL_SCANCODE_LCTRL 224u
#define SDL_SCANCODE_LALT 226u
#define SDL_SCANCODE_LGUI 227u
#define SDL_SCANCODE_RCTRL 228u
#define SDL_SCANCODE_RALT 230u
#define SDL_SCANCODE_RGUI 231u
#define SDL_SCANCODE_EJECT 281u

typedef union {
	uint32_t type;
	struct {
		uint32_t type, timestamp, window;
		uint8_t state, repeat, pad2, pad3;
		int32_t scancode, sym;
		uint16_t mod;
		uint32_t unused;
	} key;
	struct {
		uint32_t type, timestamp, window;
		char text[32];
	} text;
	struct {
		uint32_t type, timestamp, window, which, state;
		int32_t x, y, xrel, yrel;
	} motion;
	struct {
		uint32_t type, timestamp, window;
		uint8_t event, pad1, pad2, pad3;
		int32_t data1, data2;
	} window;
	struct {
		uint32_t type, timestamp, window, which;
		uint8_t button, state, clicks, pad;
		int32_t x, y;
	} button;
	struct {
		uint32_t type, timestamp, window, which;
		int32_t x, y;
		uint32_t direction;
		float precise_x, precise_y;     /* (SDL 2.0.18 and later) */
	} wheel;
	struct {
		uint32_t type, timestamp;
		char *file;                     /* (SDL's to free) */
		uint32_t window;
	} drop;
	struct {
		uint32_t type, timestamp;
		int32_t which;
		uint8_t axis, pad1, pad2, pad3;
		int16_t value;
		uint16_t pad4;
	} caxis;
	struct {
		uint32_t type, timestamp;
		int32_t which;
		uint8_t button, state, pad1, pad2;
	} cbutton;
	struct {
		uint32_t type, timestamp;
		int32_t which;
	} cdevice;
	uint8_t padding[56];
} SDL_Event;

typedef struct {
	const char *name;
	uint32_t flags, num_texture_formats, texture_formats[16];
	int max_texture_width, max_texture_height;
} SDL_RendererInfo;

typedef struct {
	int x, y, w, h;
} SDL_Rect;

typedef struct {
	uint8_t major, minor, patch;
} SDL_version;

struct sdl {
	void *lib;
	int (*Init)(uint32_t);
	void (*Quit)(void);
	const char *(*GetError)(void);
	int (*SetHintWithPriority)(const char *, const char *, int);
	void *(*CreateWindow)(const char *, int, int, int, int, uint32_t);
	void (*DestroyWindow)(void *);
	void *(*CreateRenderer)(void *, int, uint32_t);
	void (*DestroyRenderer)(void *);
	int (*GetRendererInfo)(void *, SDL_RendererInfo *);
	int (*GetRendererOutputSize)(void *, int *, int *);
	void *(*CreateTexture)(void *, uint32_t, int, int, int);
	void (*DestroyTexture)(void *);
	int (*SetTextureBlendMode)(void *, int);
	int (*UpdateTexture)(void *, const void *, const void *, int);
	int (*ComposeCustomBlendMode)(int, int, int, int, int, int);    /* (2.0.6; NULL before) */
	int (*SetRenderTarget)(void *, void *);
	int (*SetRenderDrawColor)(void *, uint8_t, uint8_t, uint8_t, uint8_t);
	int (*RenderClear)(void *);
	int (*RenderCopy)(void *, void *, const void *, const void *);
	void (*RenderPresent)(void *);
	int (*PollEvent)(SDL_Event *);
	int (*WaitEventTimeout)(SDL_Event *, int);
	int (*PushEvent)(SDL_Event *);
	int (*ShowCursor)(int);
	int (*SetRelativeMouseMode)(int);
	void (*SetWindowTitle)(void *, const char *);
	int (*SetWindowFullscreen)(void *, uint32_t);
	void (*SetWindowBordered)(void *, int);
	void (*SetWindowResizable)(void *, int);
	void (*SetWindowSize)(void *, int, int);
	void (*GetWindowSize)(void *, int *, int *);
	void (*SetWindowPosition)(void *, int, int);
	void (*GetWindowPosition)(void *, int *, int *);
	void (*MaximizeWindow)(void *);
	void (*RestoreWindow)(void *);
	int (*GL_SetAttribute)(int, int);
	void (*ShowWindow)(void *);
	uint32_t (*GetWindowFlags)(void *);
	int (*GetWindowDisplayIndex)(void *);
	int (*GetDisplayBounds)(int, SDL_Rect *);
	void (*GetVersion)(SDL_version *);
	const char *(*GetCurrentVideoDriver)(void);
	int (*GetDisplayUsableBounds)(int, SDL_Rect *);         /* (these may be missing: before 2.0.5) */
	int (*GetWindowBordersSize)(void *, int *, int *, int *, int *);
	int (*GetDisplayDPI)(int, float *, float *, float *);
	char *(*GetClipboardText)(void);        /* (these may be missing) */
	int (*SetClipboardText)(const char *);
	void (*free)(void *);
	void *(*CreateRGBSurfaceFrom)(void *, int, int, int, int, uint32_t, uint32_t, uint32_t, uint32_t);
	void (*SetWindowIcon)(void *, void *);
	void (*FreeSurface)(void *);
	/* game controllers (none if any of these is missing) */
	int (*InitSubSystem)(uint32_t);
	void *(*GameControllerOpen)(int);
	void (*GameControllerClose)(void *);
	const char *(*GameControllerName)(void *);
	void *(*GameControllerGetJoystick)(void *);
	int32_t (*JoystickInstanceID)(void *);
	struct sdl_guid { uint8_t data[16]; } (*JoystickGetGUID)(void *);
	int32_t (*JoystickGetDeviceInstanceID)(int);
	int (*NumJoysticks)(void);
	void (*GameControllerUpdate)(void);
	/* ... and virtual ones (2.0.14) */
	int (*JoystickAttachVirtual)(int, int, int, int);
	int (*JoystickDetachVirtual)(int);
	int (*JoystickSetVirtualAxis)(void *, int, int16_t);
	int (*JoystickSetVirtualButton)(void *, int, uint8_t);
	void *(*JoystickOpen)(int);
	void (*JoystickClose)(void *);
};

#define QUEUE 1024                      /* events waiting for the machine, at most */
#define OUT 64                          /* ... and gathered meanwhile on the window's thread */
#define BANDS 8                         /* bands of rows uploaded at once ... */
#define BAND_GAP 32u                    /* ... rows fewer than this apart being one */

/* An event for the machine, with what it carries */
struct queued {
	struct display_event ev;
	char *path;                     /* (a dropped file's, to free) */
	unsigned prompt;                /* (a prompt's answer: which prompt it answers) */
};

/*
 * What the machine has handed the window and not yet taken (under
 * host.lock), each with whether it has changed since
 */
#define PRINTS 8                        /* printed jobs waiting for the host's dialog, at most */
struct print_job {
	char pdf[1024];                 /* ("": an alert, whose text is `title`) */
	char title[700];
};

struct handed {
	bool cursor_changed;
	struct display_cursor cursor;
	uint32_t cursor_pixels[DISPLAY_CURSOR_MAX * DISPLAY_CURSOR_MAX];
	bool bar_changed;
	struct ui_status bar;
	bool menu_changed;              /* (opened or closed) */
	bool menu;
	bool info_changed;              /* (what it shows) */
	enum ui_mouse mouse;
	unsigned throttle_mhz;
	char status[480];
	bool has_drives;
	struct ui_drives drives;
	bool tools;
	char tools_why_not[160];
	bool has_pads;
	struct ui_pads pads;
	char mic[96];                   /* ("": not shown) */
	bool mic_on;
	bool has_right_click, right_click;
	char modem[160];                /* ("": no modem) */
	bool modem_call;
	bool has_usb;
	struct ui_usb usb;
	bool has_launcher;              /* the launcher is shown, in the place of the screen (display_launcher_state()) */
	struct ui_launcher launcher;
	bool launcher_changed;
	bool has_settings;              /* the menu's Settings (display_settings_state()) */
	struct ui_launcher settings;
	struct display_pad_request {    /* virtual pads' changes (display_pad_virtual()), in order */
		enum display_pad_op op;
		unsigned n, which;
		int value;
	} pad_requests[64];
	unsigned pad_request_count;
	struct print_job prints[PRINTS];        /* printed jobs for the host's print dialog (display_print()), in order */
	unsigned print_count;
	bool prompt_changed;
	bool prompt;
	unsigned prompt_id;             /* (counts the prompts shown) */
	char prompt_text[2048], prompt_yes[32], prompt_no[32], prompt_alt[32];
	int capture;                    /* capture the pointer (1) or let it go (0); -1: as it is */
	int status_bar;                 /* show the status bar (1) or hide it (0); -1: as it is */
	int follows;                    /* the screen follows the window's size (1) or not (0); -1: as it was */
	int shortcuts;                  /* Command-Q and -H the menu bar's (1) or Mac OS's (0); -1: as they are */
	bool seamless_wanted, seamless_show_desktop;
	int seamless_active, seamless_sent; /* seamless mode active on the window (1) or off (0); -1: as it is */
	char seamless_why_not[160];
	char *clipboard;                /* text for the host's clipboard (to free), or NULL */
	bool clipboard_asked;           /* the host's clipboard wanted (display_clipboard()) ... */
	bool clipboard_answered;        /* ... and here it is: */
	char *clipboard_text;
	bool close;                     /* the window is to go (display_close()) */
};

/* What a file is chosen for: the browser opens where the last of its kind was */
enum { BROWSE_DISK, BROWSE_CD, BROWSE_FLOPPY, BROWSE_FOLDER, BROWSE_NEW, BROWSE_FILE, BROWSE_CLASSES };

struct display {
	struct sdl sdl;
	bool integer;                   /* whole multiples only */
	struct ui *ui;                  /* the menu (F12), if this SDL can draw it */

	/* the window's thread's */
	void *window, *renderer;
#ifdef __HAIKU__
	void *backbuffer;
	int back_w, back_h;
	bool clipboard_active;
	unsigned clipboard_count;
	uint64_t clipboard_check_ns;
#endif
	void *texture;                  /* the screen, drawn nearest-neighbour */
	void *scaled;                   /* ... at a whole multiple of its size, drawn filtered */
	unsigned scaled_from, scaled_to;        /* ... rows of it from an older screen */
	unsigned width, height;         /* the screen's size */
	unsigned scaled_by;             /* the multiple `scaled` holds */
	uint32_t *argb;                 /* the screen converted, what the texture is updated from */
	size_t argb_size;               /* (pixels it holds) */
	/* the pointer (Mac OS's hardware cursor), drawn over the screen */
	struct display_cursor cursor;
	uint32_t cursor_pixels[DISPLAY_CURSOR_MAX * DISPLAY_CURSOR_MAX];
	unsigned long cursor_images;    /* ... counts the images copied to cursor_pixels */
	void *cursor_color, *cursor_invert;     /* ... its pixels, and those that invert the screen */
	unsigned long cursor_image;     /* ... the image they hold (of cursor_images) */
	unsigned cursor_scale;          /* ... at this multiple of its size (0: none yet) */
	bool cursor_filtered;
	bool cursor_allow_invert;
	int invert_mode;                /* the blend mode that inverts (-1: none) */
	int max_texture;                /* longest texture side the renderer takes (0: any) */
	bool prescale;                  /* render targets, on a renderer fast enough for them */
	double density;                 /* window pixels per unit, as last looked at (check_display()) */
	unsigned scale_chosen;          /* the scale chosen: display pixels to a screen pixel (0: Auto) */
	unsigned scale;                 /* ... the one in use */
	unsigned scale_auto;            /* ... Auto's, on the display the window is on: */
	int display;                    /* ... which (-1: not known yet) */
	SDL_Rect display_bounds;        /* ... where it is, in units */
	double ppi;                     /* ... its pixels per inch (0: not known) */
	bool recheck;                   /* the window may have gone to another display, or its density changed */
	uint64_t checked_ns;            /* ... last looked at */
	bool compat;                    /* SDL 2 is sdl2-compat (on SDL 3), whose displays have no physical size */
	bool precise_wheel;             /* ... has the wheel's movements in parts of a line (2.0.18 and later) */
	bool follows;                   /* the screen follows the window's size (display_follow()) */
	bool caps_lock;
	bool ctrl[2], alt[2];           /* (left and right) held, for the release key */
	atomic_bool swap_option_command;
	atomic_bool iso_keyboard;
	bool chord_swapped;             /* keep the mapping until all four physical keys are up */
	bool option[2], gui[2];         /* physical Alt and GUI, independently on each side */
	bool guest_modifier[3];         /* presses delivered to ADB: left Option, right Option, shared Command */
	atomic_uchar held[16];          /* the keys down now, by ADB code (bit n of 128): display_key_held() tells the machine's thread */
	bool menu;                      /* the menu's open: input goes to it */
	double menu_time;               /* (when it was last drawn, in seconds) */
	enum ui_mouse menu_mouse;       /* what it shows */
	unsigned throttle_mhz;
	char menu_status[480];
	bool has_drives;                /* ... drives with removable media: */
	struct ui_drives drives;
	struct print_job print_queue[PRINTS];   /* the window's thread's: printed jobs waiting their turn at the dialog */
	unsigned print_queued;
	bool print_up;                  /* ... one is up */
	bool prompt;                    /* a question or news is shown (display_prompt()): input goes to it */
	unsigned prompt_id;
	char prompt_text[2048], prompt_yes[32], prompt_no[32], prompt_alt[32];
	bool tools;                     /* the menu has Install Guest Tools... (display_tools_state()), */
	char tools_why_not[160];        /* ... enabled unless this says why not */
	bool has_pads;                  /* ... and the game controllers (display_pads_state()) */
	struct ui_pads pads;
	char mic[96];                   /* ... and the microphone (display_mic_state()) */
	bool mic_on;
	bool has_right_click, right_click;      /* ... and whether the right button is a Control-click (display_right_click_state()) */
	char modem[160];                /* ... and the modem (display_modem_state(); "": none) */
	bool modem_call;
	bool has_usb;                   /* ... and USB (display_usb_state()) */
	struct ui_usb usb;
	bool has_launcher;              /* the launcher (display_launcher_state()): input goes to it */
	struct ui_launcher launcher;
	bool has_settings;              /* the menu's Settings */
	struct ui_launcher settings;
	/* game controllers (with SDL's support for them: `pads_on`), by Blue's number for them */
	bool pads_on;
	struct {
		void *controller;       /* (NULL: none) */
		int32_t id;             /* its joystick's instance ID */
	} pad[PAD_MAX];
	struct {                        /* ... and the virtual ones, display_pad_virtual()'s n */
		void *joystick;         /* (NULL: none) */
		int32_t id;
	} virtual_pad[PAD_MAX];
	bool fullscreen;
	bool whole_screen;              /* (no window system, SDL's KMS/DRM: the window is the screen, at its own mode) */
	bool seamless_supported, seamless_wayland;
	bool seamless_wanted, seamless_active, seamless_show_desktop;
	char seamless_why_not[160];
	bool has_saved_rect;
	int saved_x, saved_y, saved_w, saved_h;
	bool has_mask, was_masked;
	bool pointer_inside, mac_inside;
	struct seamless_rect rects[SEAMLESS_MAX_RECTS];
	unsigned nrects;
	uint64_t rects_gen;
	bool rects_accept_all;
	bool status_bar;                /* shown, below the screen (only with the menu's SDL) */
	struct ui_status bar;           /* what it shows */
	bool captured;                  /* the pointer is captured (display_capture_mouse()) */
	bool stale;                     /* the window is to be drawn again */
	enum ui_action choice;          /* chosen in the menu or a prompt as it was drawn */
	struct chooser *chooser;        /* the host's file chooser (BLUE_CHOOSER=host), open for a drive's Insert... */
	struct browser *browser;        /* ... or Blue's own file browser, which is what's used otherwise */
	unsigned browse_class;          /* ... (the browser's) what for: BROWSE_DISK and the rest */
	char browse_dir[BROWSE_CLASSES][BROWSER_PATH];  /* ... and where each kind was last chosen from */
	unsigned chooser_drive;         /* ... the menu's drive k */
	bool chooser_launch;            /* ... or for the launcher: */
	struct ui_launch_event chooser_event;   /* ... what it's for */
	struct queued out[OUT];         /* events for the machine, not yet queued */
	unsigned nout;
	struct display_times times;     /* (BLUE_WINDOW_PROFILE) */

	/* shared with the machine's thread, under host.lock */
	atomic_bool woken;              /* a wake-up is on its way to the window's thread */
	bool waiting;                   /* the machine's waits for input (see input_wait()) ... */
	int kq;                         /* ... in this kqueue, on macOS */
	struct queued queue[QUEUE];     /* events for the machine */
	unsigned head, count;
	struct display_frame frame;     /* the screen (see display_frame_begin()) */
	unsigned frame_w, frame_h, frame_bpp;
	size_t frame_rb, frame_bytes, frame_rows;      /* (and what's allocated) */
	bool frame_masked, frame_accept_all;
	uint64_t *frame_mask;
	size_t frame_mask_words, frame_mask_cap;
	struct seamless_rect frame_rects[SEAMLESS_MAX_RECTS];
	unsigned frame_nrects;
	uint64_t frame_rects_gen;
	bool frame_ended;               /* ... it has changed since the window took it */
	uint64_t frame_end_ns;          /* ... when it was last handed over */
	struct handed in;
	struct display_times times_out; /* (the window's thread's, as of its last turn) */
	bool times_read;                /* ... read since: its latency_max_ns starts again */

	/* the machine's */
	char drop[1024];                /* the file last dropped on the window */
};

/*
 * The thread running the window (the main one, in display_main()) and the
 * machine's: what they wait for, under its lock
 */
static struct {
	pthread_mutex_t lock;
	pthread_cond_t cond;            /* signalled when anything below or in the display's shared part changes */
	bool running;                   /* display_main() runs the window's thread */
	bool done;                      /* the machine's thread is over */
	bool opening;                   /* display_open() asks for a window: */
	const char *title;
	unsigned width, height;
	bool integer;
	unsigned scale;
	bool opened;                    /* ... answered: */
	struct display *d;              /* the window, or NULL */
	bool closed;                    /* display_close() was answered */
} host = { .lock = PTHREAD_MUTEX_INITIALIZER };

static char failure[256] = "not known";         /* why display_open() opened no window */

const char *display_failure(void)
{
	return failure;
}

/*
 * SIGINT and SIGTERM end a window's run at once, as they always have: SDL
 * would make them SDL_QUIT, which now asks the user first, so the window
 * has handlers of its own while it's open (put in place before SDL's would
 * be: SDL leaves those it finds alone, as it does SIG_IGN, a background
 * job's), and passes them on as DISPLAY_EVENT_QUIT.
 */
static volatile sig_atomic_t signalled;
static const int caught_signals[2] = { SIGINT, SIGTERM };
static bool caught[2];

static void on_signal(int sig)
{
	(void)sig;
	signalled = 1;
}

static void catch_signals(bool on)
{
	for (int k = 0; k < 2; k++) {
		struct sigaction old, sa;
		memset(&sa, 0, sizeof sa);
		sigemptyset(&sa.sa_mask);
		sa.sa_flags = SA_RESTART;
		if (on && sigaction(caught_signals[k], NULL, &old) == 0 && !(old.sa_flags & SA_SIGINFO) &&
		    old.sa_handler == SIG_DFL) {
			sa.sa_handler = on_signal;
			caught[k] = sigaction(caught_signals[k], &sa, NULL) == 0;
		} else if (!on && caught[k]) {
			sa.sa_handler = SIG_DFL;
			sigaction(caught_signals[k], &sa, NULL);
			caught[k] = false;
		}
	}
}

static uint64_t clock_ns(clockid_t clock)
{
	struct timespec ts;
	clock_gettime(clock, &ts);
	return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}

/* A part's time, from `from` and `cpu_from` (clock_ns()'s), to now; returns the clock now */
static uint64_t timed(struct display *d, unsigned part, uint64_t from, uint64_t *cpu_from)
{
	uint64_t now = clock_ns(CLOCK_MONOTONIC), cpu = clock_ns(CLOCK_THREAD_CPUTIME_ID);
	d->times.ns[part] += now - from;
	d->times.cpu_ns[part] += cpu - *cpu_from;
	*cpu_from = cpu;
	return now;
}

/*
 * The machine's thread waits for input (display_wait()) at most `ns`
 * nanoseconds; then the window's thread, queueing some, signals it
 * (signal_input()). It waits to time the guest's naps, so on time: on
 * macOS a sleep or a condition variable's wait for a thread not in front
 * came 15-25% late (16 ms became 19), and a kqueue timer that may not be
 * put off comes within 0.05 ms, so it waits in a kqueue there (for the
 * timer, or the signal).
 */
static void input_wait(struct display *d, uint64_t ns)
{
#ifdef __APPLE__
	struct kevent timer, got;
	EV_SET(&timer, 2, EVFILT_TIMER, EV_ADD | EV_ONESHOT, NOTE_NSECONDS | NOTE_CRITICAL, (intptr_t)ns, NULL);
	d->waiting = true;
	pthread_mutex_unlock(&host.lock);
	if (d->kq >= 0)
		kevent(d->kq, &timer, 1, &got, 1, NULL);
	pthread_mutex_lock(&host.lock);
	d->waiting = false;
#else
	(void)d;
	uint64_t at = clock_ns(CLOCK_MONOTONIC) + ns;   /* (host.cond is on the monotonic clock) */
	struct timespec abs = { (time_t)(at / 1000000000u), (long)(at % 1000000000u) };
	pthread_cond_timedwait(&host.cond, &host.lock, &abs);
#endif
}

/* (host.lock held) */
static void signal_input(struct display *d)
{
#ifdef __APPLE__
	if (d->waiting && d->kq >= 0) {
		struct kevent e;
		EV_SET(&e, 1, EVFILT_USER, 0, NOTE_TRIGGER, 0, NULL);
		kevent(d->kq, &e, 1, NULL, 0, NULL);
	}
#else
	(void)d;
#endif
	pthread_cond_broadcast(&host.cond);
}

/*
 * Wakes the window's thread, which waits for SDL's events, with one of its
 * own. (The window stays while the machine's thread is in the functions
 * below, other than display_close(): it goes only when that thread is done
 * or asks it to, and they wake it with host.lock held.)
 */
static void wake(struct display *d)
{
	if (atomic_exchange(&d->woken, true))
		return;
	SDL_Event e;
	memset(&e, 0, sizeof e);
	e.type = SDL_USEREVENT;
	d->sdl.PushEvent(&e);
}

void display_times(struct display *d, struct display_times *t)
{
	pthread_mutex_lock(&host.lock);
	*t = d->times_out;
	d->times_read = true;
	pthread_mutex_unlock(&host.lock);
}

/* The status bar's height in the window's units (0: hidden) */
static int bar_units(const struct display *d)
{
	return d->status_bar && !d->seamless_active ? UI_STATUS_BAR_HEIGHT : 0;
}

/* ... and in its pixels, in a window wh units and ph pixels high */
static int bar_pixels(const struct display *d, int wh, int ph)
{
	return wh > 0 ? (int)lround((double)bar_units(d) * ph / wh) : 0;
}

static void emit(struct display *d, const struct display_event *ev, char *path, unsigned prompt);

/* The menu's renderer: SDL 2.0.18's functions (if there are none, there's no menu) */
static struct ui *open_menu(struct display *d)
{
	struct ui_renderer r = { .renderer = d->renderer };
#define SYM(field, name) (*(void **)&r.field = dlsym(d->sdl.lib, name))
	SYM(SetTextureScaleMode, "SDL_SetTextureScaleMode");    /* (2.0.12; filtering by the hint otherwise) */
	SYM(GetClipboardText, "SDL_GetClipboardText");          /* (the text fields' copy and paste: they have their own without) */
	SYM(SetClipboardText, "SDL_SetClipboardText");
	SYM(Free, "SDL_free");
	if (!SYM(CreateTexture, "SDL_CreateTexture") || !SYM(DestroyTexture, "SDL_DestroyTexture") ||
	    !SYM(UpdateTexture, "SDL_UpdateTexture") || !SYM(SetTextureBlendMode, "SDL_SetTextureBlendMode") ||
	    !SYM(RenderSetScale, "SDL_RenderSetScale") || !SYM(RenderSetClipRect, "SDL_RenderSetClipRect") ||
	    !SYM(RenderGeometryRaw, "SDL_RenderGeometryRaw")) {
		fprintf(stderr, "display: SDL is older than 2.0.18: no menu (F12 just pauses)\n");
		return NULL;
	}
#undef SYM
	return ui_open(&r);
}

static bool load_sdl(struct sdl *s)
{
	s->lib = hostlib_open(HOSTLIB_SDL2);
	if (!s->lib)
		return false;

#define SYM(field, name) \
	do { \
		*(void **)&s->field = dlsym(s->lib, name); \
		if (!s->field) \
			return false; \
	} while (0)
	SYM(Init, "SDL_Init");
	SYM(Quit, "SDL_Quit");
	SYM(GetError, "SDL_GetError");
	SYM(SetHintWithPriority, "SDL_SetHintWithPriority");
	SYM(CreateWindow, "SDL_CreateWindow");
	SYM(DestroyWindow, "SDL_DestroyWindow");
	SYM(CreateRenderer, "SDL_CreateRenderer");
	SYM(DestroyRenderer, "SDL_DestroyRenderer");
	SYM(GetRendererInfo, "SDL_GetRendererInfo");
	SYM(GetRendererOutputSize, "SDL_GetRendererOutputSize");
	SYM(CreateTexture, "SDL_CreateTexture");
	SYM(DestroyTexture, "SDL_DestroyTexture");
	SYM(SetTextureBlendMode, "SDL_SetTextureBlendMode");
	SYM(UpdateTexture, "SDL_UpdateTexture");
	SYM(SetRenderTarget, "SDL_SetRenderTarget");
	SYM(SetRenderDrawColor, "SDL_SetRenderDrawColor");
	SYM(RenderClear, "SDL_RenderClear");
	SYM(RenderCopy, "SDL_RenderCopy");
	SYM(RenderPresent, "SDL_RenderPresent");
	SYM(PollEvent, "SDL_PollEvent");
	SYM(WaitEventTimeout, "SDL_WaitEventTimeout");
	SYM(PushEvent, "SDL_PushEvent");
	SYM(ShowCursor, "SDL_ShowCursor");
	SYM(SetRelativeMouseMode, "SDL_SetRelativeMouseMode");
	SYM(SetWindowTitle, "SDL_SetWindowTitle");
	SYM(SetWindowFullscreen, "SDL_SetWindowFullscreen");
	SYM(SetWindowBordered, "SDL_SetWindowBordered");
	SYM(SetWindowSize, "SDL_SetWindowSize");
	SYM(GetWindowSize, "SDL_GetWindowSize");
	SYM(SetWindowPosition, "SDL_SetWindowPosition");
	SYM(GetWindowPosition, "SDL_GetWindowPosition");
	SYM(ShowWindow, "SDL_ShowWindow");
	SYM(GetWindowFlags, "SDL_GetWindowFlags");
	SYM(GetWindowDisplayIndex, "SDL_GetWindowDisplayIndex");
	SYM(GetDisplayBounds, "SDL_GetDisplayBounds");
	SYM(GetVersion, "SDL_GetVersion");
	SYM(GetCurrentVideoDriver, "SDL_GetCurrentVideoDriver");
	SYM(free, "SDL_free");
#undef SYM
	*(void **)&s->GetDisplayUsableBounds = dlsym(s->lib, "SDL_GetDisplayUsableBounds");
	*(void **)&s->SetWindowResizable = dlsym(s->lib, "SDL_SetWindowResizable");
	*(void **)&s->MaximizeWindow = dlsym(s->lib, "SDL_MaximizeWindow");
	*(void **)&s->RestoreWindow = dlsym(s->lib, "SDL_RestoreWindow");
	*(void **)&s->GL_SetAttribute = dlsym(s->lib, "SDL_GL_SetAttribute");
	*(void **)&s->GetWindowBordersSize = dlsym(s->lib, "SDL_GetWindowBordersSize");
	*(void **)&s->GetDisplayDPI = dlsym(s->lib, "SDL_GetDisplayDPI");
	*(void **)&s->ComposeCustomBlendMode = dlsym(s->lib, "SDL_ComposeCustomBlendMode");
	*(void **)&s->GetClipboardText = dlsym(s->lib, "SDL_GetClipboardText");
	*(void **)&s->SetClipboardText = dlsym(s->lib, "SDL_SetClipboardText");
	*(void **)&s->free = dlsym(s->lib, "SDL_free");
	*(void **)&s->CreateRGBSurfaceFrom = dlsym(s->lib, "SDL_CreateRGBSurfaceFrom");
	*(void **)&s->SetWindowIcon = dlsym(s->lib, "SDL_SetWindowIcon");
	*(void **)&s->FreeSurface = dlsym(s->lib, "SDL_FreeSurface");
	*(void **)&s->InitSubSystem = dlsym(s->lib, "SDL_InitSubSystem");
	*(void **)&s->GameControllerOpen = dlsym(s->lib, "SDL_GameControllerOpen");
	*(void **)&s->GameControllerClose = dlsym(s->lib, "SDL_GameControllerClose");
	*(void **)&s->GameControllerName = dlsym(s->lib, "SDL_GameControllerName");
	*(void **)&s->GameControllerGetJoystick = dlsym(s->lib, "SDL_GameControllerGetJoystick");
	*(void **)&s->JoystickInstanceID = dlsym(s->lib, "SDL_JoystickInstanceID");
	*(void **)&s->JoystickGetGUID = dlsym(s->lib, "SDL_JoystickGetGUID");
	*(void **)&s->JoystickGetDeviceInstanceID = dlsym(s->lib, "SDL_JoystickGetDeviceInstanceID");
	*(void **)&s->NumJoysticks = dlsym(s->lib, "SDL_NumJoysticks");
	*(void **)&s->GameControllerUpdate = dlsym(s->lib, "SDL_GameControllerUpdate");
	*(void **)&s->JoystickAttachVirtual = dlsym(s->lib, "SDL_JoystickAttachVirtual");
	*(void **)&s->JoystickDetachVirtual = dlsym(s->lib, "SDL_JoystickDetachVirtual");
	*(void **)&s->JoystickSetVirtualAxis = dlsym(s->lib, "SDL_JoystickSetVirtualAxis");
	*(void **)&s->JoystickSetVirtualButton = dlsym(s->lib, "SDL_JoystickSetVirtualButton");
	*(void **)&s->JoystickOpen = dlsym(s->lib, "SDL_JoystickOpen");
	*(void **)&s->JoystickClose = dlsym(s->lib, "SDL_JoystickClose");
	return true;
}

/* Blue's icon for the window (on macOS, the Dock's too) */
static void set_icon(struct display *d)
{
	struct sdl *s = &d->sdl;
	uint32_t *pixels = malloc(ICON_SIZE * ICON_SIZE * sizeof *pixels);
	if (pixels && s->CreateRGBSurfaceFrom && s->SetWindowIcon && s->FreeSurface && icon_argb(pixels)) {
		void *icon = s->CreateRGBSurfaceFrom(pixels, ICON_SIZE, ICON_SIZE, 32, ICON_SIZE * 4, 0x00FF0000u,
						     0x0000FF00u, 0x000000FFu, 0xFF000000u);
		if (icon) {
			s->SetWindowIcon(d->window, icon);      /* (it keeps a copy) */
			s->FreeSurface(icon);
		}
	}
	free(pixels);
}

struct display_view display_view(unsigned screen_w, unsigned screen_h, int out_w, int out_h, bool integer,
				 unsigned scale)
{
	struct display_view v = { .screen_w = screen_w, .screen_h = screen_h };
	if (!screen_w || !screen_h || out_w <= 0 || out_h <= 0)
		return v;
	unsigned n = (unsigned)out_w / screen_w < (unsigned)out_h / screen_h ? (unsigned)out_w / screen_w
									    : (unsigned)out_h / screen_h;
	int spare_w = out_w - (int)(n * screen_w), spare_h = out_h - (int)(n * screen_h);
	/* (a whole multiple is exact: worth leaving a pixel or two unfilled for, and what rounding left a screen the
	 * window's own at its scale) */
	bool own = n == scale && spare_w < 8 * (int)n && spare_h < (int)n;
	if (n >= 1 && (integer || own || (spare_w < spare_h ? spare_w : spare_h) <= 2)) {
		v.w = (int)(n * screen_w);
		v.h = (int)(n * screen_h);
	} else {
		double s = fmin((double)out_w / screen_w, (double)out_h / screen_h);
		v.w = (int)lround(screen_w * s);
		v.h = (int)lround(screen_h * s);
		v.w = v.w < 1 ? 1 : v.w > out_w ? out_w : v.w;
		v.h = v.h < 1 ? 1 : v.h > out_h ? out_h : v.h;
		v.prescale = (unsigned)ceil(s);
	}
	v.x = (out_w - v.w) / 2;
	v.y = (out_h - v.h) / 2;
	return v;
}

void display_view_point(const struct display_view *v, double px, double py, int *x, int *y)
{
	*x = v->w > 0 ? (int)floor((px - v->x) * v->screen_w / v->w) : 0;
	*y = v->h > 0 ? (int)floor((py - v->y) * v->screen_h / v->h) : 0;
}

#define DENSITY_TARGET 80.0             /* pixels per inch: a 1999 Mac's screen (Auto's aim) */
#define DENSITY_MIN 20.0                /* ... and densities out of reason */
#define DENSITY_MAX 1000.0

unsigned display_auto_scale(double ppi, double backing)
{
	unsigned s = 1;
	if (ppi >= DENSITY_MIN && ppi <= DENSITY_MAX) {
		/* (s rather than s + 1 up to 80 sqrt(s (s + 1)), where they're as far off in proportion) */
		while (s < DISPLAY_SCALE_MAX && ppi > DENSITY_TARGET * sqrt((double)s * (s + 1)))
			s++;
		return s;
	}
	return backing < 1.5 ? 1 : backing >= DISPLAY_SCALE_MAX ? DISPLAY_SCALE_MAX : (unsigned)(backing + 0.5);
}

void display_screen_for(int w, int h, unsigned scale, int *sw, int *sh)
{
	int s = scale ? (int)scale : 1;
	*sw = w > 0 ? w / s : 0;
	*sh = h > 0 ? h / s : 0;
}

/* The window's size in its own units (those of mouse positions) and in pixels; returns pixels per unit. */
static double window_size(struct display *d, int *ww, int *wh, int *pw, int *ph)
{
	d->sdl.GetWindowSize(d->window, ww, wh);
	if (d->sdl.GetRendererOutputSize(d->renderer, pw, ph) != 0 || *pw <= 0 || *ph <= 0) {
		*pw = *ww;
		*ph = *wh;
	}
	return *ww > 0 && *pw > 0 ? (double)*pw / *ww : 1.0;
}

/* The screen a window wh units high, pw x ph pixels, shows at the scale (above the status bar) */
static void screen_for_window(const struct display *d, int wh, int pw, int ph, int *sw, int *sh)
{
	display_screen_for(pw, ph - bar_pixels(d, wh, ph), d->scale, sw, sh);
}

/*
 * The room for the window on its display (in units: the display's usable
 * part, but the window's frame; where the window system doesn't say what
 * that is, a title bar is left room for)
 */
#define TITLE_BAR_GUESS 32              /* (macOS 27's) */

static bool window_room(struct display *d, SDL_Rect *r, int *top, int *left, int *bottom, int *right)
{
	*top = *left = *bottom = *right = 0;
	if (d->display < 0 || !d->sdl.GetDisplayUsableBounds || d->sdl.GetDisplayUsableBounds(d->display, r) != 0 ||
	    r->w <= 0 || r->h <= 0)
		return false;
	if (!d->sdl.GetWindowBordersSize || d->sdl.GetWindowBordersSize(d->window, top, left, bottom, right) != 0) {
		*left = *bottom = *right = 0;
		*top = TITLE_BAR_GUESS;
	}
	return r->w - *left - *right > 0 && r->h - *top - *bottom > bar_units(d);
}

/*
 * ... and the window that shows a screen at the scale: within the display,
 * keeping the screen's shape (with integer scaling, at the largest whole
 * multiple that fits, if one does)
 */
static void window_for_screen(struct display *d, unsigned sw, unsigned sh, int *ww, int *wh)
{
	double k = d->density > 0 ? d->density : 1, w = sw * d->scale / k, h = sh * d->scale / k;
	SDL_Rect r;
	int top, left, bottom, right;
	if (window_room(d, &r, &top, &left, &bottom, &right)) {
		double room_w = r.w - left - right, room_h = r.h - top - bottom - bar_units(d);
		if (w > room_w || h > room_h) {
			double f = fmin(room_w / w, room_h / h);
			for (unsigned n = d->scale - 1; d->integer && n >= 1; n--) {
				if (sw * n / k <= room_w && sh * n / k <= room_h) {
					f = (double)n / d->scale;
					break;
				}
			}
			w *= f;
			h *= f;
		}
	}
	*ww = (int)ceil(w - 0.01);
	*wh = (int)ceil(h - 0.01) + bar_units(d);
}

/* A window we've resized, ww x wh units, stays on its display (in its usable part, as far as it goes) */
static void keep_on_display(struct display *d, int ww, int wh)
{
	SDL_Rect r;
	int top, left, bottom, right, x, y;
	if ((d->sdl.GetWindowFlags(d->window) & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MAXIMIZED)) ||
	    !window_room(d, &r, &top, &left, &bottom, &right))
		return;
	d->sdl.GetWindowPosition(d->window, &x, &y);
	int nx = x + ww + right > r.x + r.w ? r.x + r.w - right - ww : x;
	int ny = y + wh + bottom > r.y + r.h ? r.y + r.h - bottom - wh : y;
	nx = nx - left < r.x ? r.x + left : nx;
	ny = ny - top < r.y ? r.y + top : ny;
	if (nx != x || ny != y)
		d->sdl.SetWindowPosition(d->window, nx, ny);
}

#ifdef __HAIKU__
extern void haiku_resize_window(int width, int height);
extern unsigned haiku_clipboard_count(void);
extern char *haiku_clipboard_text(unsigned *count);
#endif

static void resize_window(struct display *d, int width, int height)
{
#ifdef __HAIKU__
	haiku_resize_window(width, height);
#endif
	d->sdl.SetWindowSize(d->window, width, height);
}

/*
 * The window takes the screen's size at the scale, unless it is that size
 * already (to the 8 pixels screens sized to the window are rounded to): it
 * may be being resized.
 */
static void fit_window(struct display *d)
{
	if (d->seamless_active || d->whole_screen)
		return;
	int ww, wh, pw, ph, sw, sh;
	window_size(d, &ww, &wh, &pw, &ph);
	screen_for_window(d, wh, pw, ph, &sw, &sh);
	if (sw >= (int)d->width && sw < (int)d->width + 8 && sh == (int)d->height)
		return;
	window_for_screen(d, d->width, d->height, &ww, &wh);
	resize_window(d, ww, wh);
	keep_on_display(d, ww, wh);
}

/* The display's pixels per inch (display k, at b in units, `density` pixels each): 0 if not known */
static double display_ppi(struct display *d, int k, const SDL_Rect *b, double density)
{
	unsigned px_w = (unsigned)lround(b->w * density), px_h = (unsigned)lround(b->h * density);
#ifndef __APPLE__
	/* SDL 2's own, from the X server's or the compositor's physical size (sdl2-compat's is made up: 96 a unit) */
	float h = 0, v = 0;
	if (!d->compat && d->sdl.GetDisplayDPI && d->sdl.GetDisplayDPI(k, NULL, &h, &v) == 0 && h >= DENSITY_MIN &&
	    h <= DENSITY_MAX && fabs(h / v - 1) < 0.1)
		return h;
	/* (the kernel's EDID is this computer's displays': not an X server's elsewhere) */
	const char *driver = d->sdl.GetCurrentVideoDriver(), *x = getenv("DISPLAY");
	if (!driver || !(strcmp(driver, "wayland") == 0 || (strcmp(driver, "x11") == 0 && x && x[0] == ':')))
		return 0;
#else
	(void)d;
	(void)k;
#endif
	return density_display(b->x + b->w / 2, b->y + b->h / 2, px_w, px_h);
}

/*
 * The window's density, and the display it's on: Auto's scale there, and
 * the scale in use. True if the density or the scale changed.
 */
static bool check_display(struct display *d)
{
	int ww, wh, pw, ph;
	double density = window_size(d, &ww, &wh, &pw, &ph);
	int k = d->sdl.GetWindowDisplayIndex(d->window);
	SDL_Rect b = { 0, 0, 0, 0 };
	if (k < 0 || d->sdl.GetDisplayBounds(k, &b) != 0)
		k = -1;
	d->recheck = false;
	d->checked_ns = clock_ns(CLOCK_MONOTONIC);
	bool moved = k != d->display || memcmp(&b, &d->display_bounds, sizeof b) != 0;
	bool denser = fabs(density - d->density) > 0.02;
	if (!moved && !denser)
		return false;
	unsigned was_auto = d->scale_auto, was = d->scale;
	double was_ppi = d->ppi;
	d->display = k;
	d->display_bounds = b;
	d->density = density;
	d->ppi = k >= 0 ? display_ppi(d, k, &b, density) : 0;
	d->scale_auto = display_auto_scale(d->ppi, density);
	d->scale = d->scale_chosen == DISPLAY_SCALE_OWN ? display_auto_scale(0, density) :
		   d->scale_chosen ? d->scale_chosen : d->scale_auto;
	if (d->scale_auto != was_auto || fabs(d->ppi - was_ppi) >= 0.5) {
		if (d->ppi > 0)
			printf("display: %.0f pixels per inch: Auto's scale is %u\n", d->ppi, d->scale_auto);
		else
			printf("display: its pixels per inch aren't known: Auto's scale is %u, its own\n", d->scale_auto);
	}
	return denser || d->scale != was;
}

/*
 * The scale or the window's density changed: the screen follows the
 * window if it does (the size it shows at the scale is asked for);
 * otherwise the window takes the screen's size at it.
 */
static void rescale(struct display *d)
{
	if (d->follows) {
		int ww, wh, pw, ph;
		struct display_event ev = { .type = DISPLAY_EVENT_RESIZE };
		window_size(d, &ww, &wh, &pw, &ph);
		screen_for_window(d, wh, pw, ph, &ev.x, &ev.y);
		emit(d, &ev, NULL, 0);
	} else {
		fit_window(d);
	}
	d->stale = true;
}

static void *make_texture(struct display *d, uint32_t format, int access, unsigned width, unsigned height,
			  bool filtered)
{
	d->sdl.SetHintWithPriority(SDL_HINT_RENDER_SCALE_QUALITY, filtered ? "linear" : "nearest", SDL_HINT_OVERRIDE);
	return d->sdl.CreateTexture(d->renderer, format, access, (int)width, (int)height);
}

static bool set_screen_size(struct display *d, unsigned width, unsigned height)
{
	if (d->texture)
		d->sdl.DestroyTexture(d->texture);
	if (d->scaled)
		d->sdl.DestroyTexture(d->scaled);
	d->scaled = NULL;
	d->scaled_by = 0;
	/* (the format renderers take as it is: written straight into, it's uploaded without converting) */
	d->texture = make_texture(d, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, width, height, false);
	if (!d->texture)
		return false;
	d->sdl.SetTextureBlendMode(d->texture, SDL_BLENDMODE_NONE);
	d->width = width;
	d->height = height;
	return true;
}

/* The screen drawn at k times its size, to filter down from; NULL if it can't be. */
static void *prescaled(struct display *d, unsigned k)
{
	if (k != d->scaled_by) {
		if (d->scaled)
			d->sdl.DestroyTexture(d->scaled);
		d->scaled = make_texture(d, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, d->width * k,
					 d->height * k, true);
		d->scaled_by = k;
		if (!d->scaled) {
			d->prescale = false;
			return NULL;
		}
		d->sdl.SetTextureBlendMode(d->scaled, SDL_BLENDMODE_NONE);
		d->scaled_from = 0;
		d->scaled_to = d->height;
	}
	if (d->scaled_from >= d->scaled_to)
		return d->scaled;
	if (d->sdl.SetRenderTarget(d->renderer, d->scaled) != 0)
		return NULL;
	SDL_Rect from = { 0, (int)d->scaled_from, (int)d->width, (int)(d->scaled_to - d->scaled_from) };
	SDL_Rect to = { 0, from.y * (int)k, from.w * (int)k, from.h * (int)k };
	d->sdl.RenderCopy(d->renderer, d->texture, &from, &to);
	d->sdl.SetRenderTarget(d->renderer, NULL);
	d->scaled_from = d->scaled_to = 0;
	return d->scaled;
}

/* Rows of the screen changed: `scaled` needs them drawn again */
static void scaled_stale(struct display *d, unsigned from, unsigned to)
{
	if (d->scaled_from >= d->scaled_to) {
		d->scaled_from = from;
		d->scaled_to = to;
	} else {
		d->scaled_from = from < d->scaled_from ? from : d->scaled_from;
		d->scaled_to = to > d->scaled_to ? to : d->scaled_to;
	}
}

/* Where the screen is drawn: in the window above the status bar */
static struct display_view screen_view(struct display *d, int *ww, int *wh, int *pw, int *ph)
{
	window_size(d, ww, wh, pw, ph);
	/* A fixed-resolution guest still has to fit the usable
	 * host desktop. Its hit-test rectangles use this same view. */
	if (d->seamless_active && d->follows) {
		unsigned s = d->scale ? d->scale : 1;
		return (struct display_view){
			.screen_w = d->width,
			.screen_h = d->height,
			.x = 0,
			.y = 0,
			.w = (int)(d->width * s),
			.h = (int)(d->height * s),
			.prescale = 0,
		};
	}
	return display_view(d->width, d->height, *pw, *ph - bar_pixels(d, *wh, *ph), d->integer, d->scale);
}

/*
 * The pointer's textures, at k times its size (filtered, when drawn at other
 * sizes): its pixels, and white where it inverts the screen, for a blend
 * mode that does (where the renderer has none, those pixels are black).
 */
static bool cursor_textures(struct display *d, unsigned k, bool filtered, bool allow_invert)
{
	if (d->cursor_color && d->cursor_image == d->cursor_images && d->cursor_scale == k &&
	    d->cursor_filtered == filtered && d->cursor_allow_invert == allow_invert)
		return true;
	if (d->cursor_color)
		d->sdl.DestroyTexture(d->cursor_color);
	if (d->cursor_invert)
		d->sdl.DestroyTexture(d->cursor_invert);
	d->cursor_color = d->cursor_invert = NULL;
	unsigned w = d->cursor.width * k, h = d->cursor.height * k;
	uint32_t *color = malloc((size_t)w * h * 8), *invert = color + (size_t)w * h;
	if (!color)
		return false;
	bool inverts = false;
	for (unsigned y = 0; y < h; y++) {
		for (unsigned x = 0; x < w; x++) {
			bool inv = d->cursor_pixels[y / k * d->cursor.width + x / k] == DISPLAY_CURSOR_INVERT;
			invert[y * w + x] = inv ? 0xFFFFFFFFu : 0;
			inverts |= inv;
		}
	}
	if (inverts && allow_invert && d->invert_mode >= 0) {
		d->cursor_invert = make_texture(d, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, w, h, filtered);
		if (d->cursor_invert && d->sdl.SetTextureBlendMode(d->cursor_invert, d->invert_mode) != 0) {
			d->sdl.DestroyTexture(d->cursor_invert);        /* (the renderer can't: SDL's software one) */
			d->cursor_invert = NULL;
			d->invert_mode = -1;
		}
		if (d->cursor_invert)
			d->sdl.UpdateTexture(d->cursor_invert, NULL, invert, (int)w * 4);
	}
	for (unsigned y = 0; y < h; y++) {
		for (unsigned x = 0; x < w; x++) {
			uint32_t px = d->cursor_pixels[y / k * d->cursor.width + x / k];
			color[y * w + x] = px != DISPLAY_CURSOR_INVERT ? px : d->cursor_invert ? DISPLAY_CURSOR_CLEAR : 0xFF000000u;
		}
	}
	d->cursor_color = make_texture(d, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, w, h, filtered);
	if (d->cursor_color) {
		d->sdl.UpdateTexture(d->cursor_color, NULL, color, (int)w * 4);
		d->sdl.SetTextureBlendMode(d->cursor_color, SDL_BLENDMODE_BLEND);
	}
	free(color);
	d->cursor_image = d->cursor_images;
	d->cursor_scale = k;
	d->cursor_filtered = filtered;
	d->cursor_allow_invert = allow_invert;
	return d->cursor_color != NULL;
}

/* The pointer over the screen (drawn at v, from `scaled` at k times its size if `filtered`) */
static void draw_cursor(struct display *d, const struct display_view *v, unsigned k, bool filtered)
{
	const struct display_cursor *c = &d->cursor;
	bool inside = !d->seamless_active || (d->pointer_inside && seamless_host_pointer_inside());
	if (!c->visible || !inside || v->w <= 0 || v->h <= 0)
		return;
	bool allow_invert = !d->seamless_active || d->seamless_show_desktop;
	/* (the part on the screen, in its pixels) */
	int x0 = c->x > 0 ? c->x : 0, y0 = c->y > 0 ? c->y : 0;
	int x1 = c->x + (int)c->width, y1 = c->y + (int)c->height;
	x1 = x1 < (int)d->width ? x1 : (int)d->width;
	y1 = y1 < (int)d->height ? y1 : (int)d->height;
	if (x0 >= x1 || y0 >= y1 || !cursor_textures(d, filtered ? k : 1, filtered, allow_invert))
		return;
	int n = (int)d->cursor_scale;
	SDL_Rect src = { (x0 - c->x) * n, (y0 - c->y) * n, (x1 - x0) * n, (y1 - y0) * n };
	int dx0 = (int)lround((double)x0 * v->w / d->width), dx1 = (int)lround((double)x1 * v->w / d->width);
	int dy0 = (int)lround((double)y0 * v->h / d->height), dy1 = (int)lround((double)y1 * v->h / d->height);
	SDL_Rect dst = { v->x + dx0, v->y + dy0, dx1 - dx0, dy1 - dy0 };
	if (d->cursor_invert)
		d->sdl.RenderCopy(d->renderer, d->cursor_invert, &src, &dst);
	d->sdl.RenderCopy(d->renderer, d->cursor_color, &src, &dst);
}

static void flush(struct display *d);

/* Draws the window: the screen, the pointer, the status bar, the menu or a prompt */
static void draw(struct display *d)
{
	uint64_t cpu = clock_ns(CLOCK_THREAD_CPUTIME_ID), t = clock_ns(CLOCK_MONOTONIC);
	int ww, wh, pw, ph;
	struct display_view v = screen_view(d, &ww, &wh, &pw, &ph);
	unsigned k = v.prescale, max = (unsigned)d->max_texture;
	while (k > 1 && max && (d->width * k > max || d->height * k > max))
		k--;
	void *src = k && d->prescale ? prescaled(d, k) : NULL;
#ifdef __HAIKU__
	/* SDL's Haiku window thread blits the framebuffer asynchronously.
	 * Keep the previous frame intact until the next one is complete. */
	if (d->back_w != pw || d->back_h != ph) {
		if (d->backbuffer)
			d->sdl.DestroyTexture(d->backbuffer);
		d->backbuffer = make_texture(d, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, pw, ph, false);
		if (d->backbuffer)
			d->sdl.SetTextureBlendMode(d->backbuffer, SDL_BLENDMODE_NONE);
		d->back_w = pw;
		d->back_h = ph;
	}
	bool buffered = d->backbuffer && d->sdl.SetRenderTarget(d->renderer, d->backbuffer) == 0;
#endif
	SDL_Rect dst = { v.x, v.y, v.w, v.h };
	d->sdl.SetRenderDrawColor(d->renderer, 0, 0, 0, d->seamless_active ? 0 : 255);
	d->sdl.RenderClear(d->renderer);
	if (d->texture && (!d->seamless_active || d->has_mask || d->seamless_show_desktop))
		d->sdl.RenderCopy(d->renderer, src ? src : d->texture, NULL, &dst);
	draw_cursor(d, &v, k, src != NULL);
	if (d->ui && (d->menu || (d->status_bar && !d->seamless_active) || d->prompt || d->has_launcher)) {
		double now = (double)t * 1e-9;
		struct ui_state s = {
			.menu = d->menu,
			/* (whole pixels: the screen is drawn above them) */
			.status_bar = ph > 0 ? (float)bar_pixels(d, wh, ph) * (float)wh / (float)ph : 0,
			.bar = d->bar,
			.fullscreen = d->fullscreen,
			.mouse = d->menu_mouse,
			.throttle_mhz = d->throttle_mhz,
			.news = d->menu_status[0] ? d->menu_status : NULL,
			.prompt = d->prompt ? d->prompt_text : NULL,
			.prompt_yes = d->prompt_yes,
			.prompt_no = d->prompt_no[0] ? d->prompt_no : NULL,
			.prompt_alt = d->prompt_alt[0] ? d->prompt_alt : NULL,
			.drives = d->has_drives ? &d->drives : NULL,
			.pads = d->has_pads ? &d->pads : NULL,
			.mic = d->mic[0] ? d->mic : NULL,
			.mic_on = d->mic_on,
			.has_right_click = d->has_right_click,
			.right_click = d->right_click,
			.tools = d->tools,
			.tools_why_not = d->tools_why_not[0] ? d->tools_why_not : NULL,
			.scale = d->scale_chosen,
			.scale_auto = d->scale_auto,
			.modem = d->modem[0] ? d->modem : NULL,
			.modem_call = d->modem_call,
			.usb = d->has_usb ? &d->usb : NULL,
			.launcher = d->has_launcher ? &d->launcher : NULL,
			.settings = d->has_settings ? &d->settings : NULL,
			.integer = d->integer,
			.seamless = d->seamless_wanted,
			.seamless_active = d->seamless_active,
			.show_desktop = d->seamless_show_desktop,
			.seamless_why_not = d->seamless_why_not[0] ? d->seamless_why_not : NULL,
			.browser = d->browser,
		};
		enum ui_action action = ui_draw(d->ui, &s, ww, wh, ww > 0 ? (float)pw / (float)ww : 1, now - d->menu_time);
		d->menu_time = now;
		if (action != UI_NONE)
			d->choice = action;
	}
	if (d->seamless_active) {
		struct ui_rect ub, cb;
		const struct ui_rect *ubp = (d->menu || d->prompt) && ui_bounds(d->ui, &ub) ? &ub : NULL;
		const struct ui_rect *cbp = NULL;
		double dens = ww > 0 && pw > 0 ? (double)pw / ww : 1.0;
		if (d->cursor.visible && d->pointer_inside && seamless_host_pointer_inside() &&
		    v.w > 0 && v.h > 0 && d->width > 0 && d->height > 0) {
			double inv = dens > 0 ? 1.0 / dens : 1.0;
			int cx0 = (int)floor((v.x + (double)d->cursor.x * v.w / d->width) * inv);
			int cy0 = (int)floor((v.y + (double)d->cursor.y * v.h / d->height) * inv);
			int cx1 = (int)ceil((v.x + (double)(d->cursor.x + (int)d->cursor.width) * v.w / d->width) * inv);
			int cy1 = (int)ceil((v.y + (double)(d->cursor.y + (int)d->cursor.height) * v.h / d->height) * inv);
			cb = (struct ui_rect){ cx0, cy0, cx1 - cx0, cy1 - cy0 };
			cbp = &cb;
		}
		seamless_host_set_rects(d->sdl.lib, d->window, ww, wh, d->rects, d->nrects, v.x, v.y, v.w, v.h,
					d->width, d->height, dens, ubp, cbp,
					d->rects_accept_all || d->seamless_show_desktop);
	}
#ifdef __HAIKU__
	if (buffered) {
		d->sdl.SetRenderTarget(d->renderer, NULL);
		d->sdl.RenderCopy(d->renderer, d->backbuffer, NULL, NULL);
	}
#endif
	d->stale = false;
	t = timed(d, DISPLAY_TIME_DRAW, t, &cpu);
	d->sdl.RenderPresent(d->renderer);
	timed(d, DISPLAY_TIME_PRESENT, t, &cpu);
	d->times.draws++;
}

/* An event for the machine (path: a dropped file's, the machine's to free; prompt: the one it answers) */
static void emit(struct display *d, const struct display_event *ev, char *path, unsigned prompt)
{
	if (d->nout == OUT)
		flush(d);
	d->out[d->nout++] = (struct queued){ *ev, path, prompt };
}

/* The events gathered, to the machine's queue (one move after another is one move) */
static void flush(struct display *d)
{
	if (!d->nout)
		return;
	pthread_mutex_lock(&host.lock);
	for (unsigned k = 0; k < d->nout; k++) {
		struct queued *q = &d->out[k];
		struct queued *last = d->count ? &d->queue[(d->head + d->count - 1) % QUEUE] : NULL;
		if (q->ev.type == DISPLAY_EVENT_MOUSE_MOVE && last && last->ev.type == DISPLAY_EVENT_MOUSE_MOVE) {
			last->ev.x = q->ev.x;
			last->ev.y = q->ev.y;
			last->ev.dx += q->ev.dx;
			last->ev.dy += q->ev.dy;
			continue;
		}
		if (q->ev.type == DISPLAY_EVENT_PAD_AXIS && last && last->ev.type == DISPLAY_EVENT_PAD_AXIS &&
		    last->ev.pad == q->ev.pad && last->ev.button == q->ev.button) {
			last->ev.value = q->ev.value;
			continue;
		}
		if (q->ev.type == DISPLAY_EVENT_MENU_ACTION && q->prompt && q->prompt == d->in.prompt_id)
			d->in.prompt = false;           /* (answered) */
		if (d->count == QUEUE) {                /* (the machine isn't taking them) */
			free(q->path);
			continue;
		}
		d->queue[(d->head + d->count++) % QUEUE] = *q;
	}
	d->nout = 0;
	signal_input(d);
	pthread_mutex_unlock(&host.lock);
}

/* A position in the window, in its units, to a screen pixel */
static void to_screen(struct display *d, int x, int y, int *sx, int *sy)
{
	int ww, wh, pw, ph;
	struct display_view v = screen_view(d, &ww, &wh, &pw, &ph);
	/* (positions are whole units, a unit maybe more than a pixel: take its middle) */
	display_view_point(&v, (x + 0.5) * pw / (ww > 0 ? ww : 1), (y + 0.5) * ph / (wh > 0 ? wh : 1), sx, sy);
}

/* Whether a position in the window, in its units, is on the status bar */
static bool on_status_bar(struct display *d, int y)
{
	int ww, wh;
	d->sdl.GetWindowSize(d->window, &ww, &wh);
	return d->status_bar && y >= wh - bar_units(d);
}

/* The window's title: what the pointer does, or that the guest's paused (without the menu's SDL) */
static void set_title(struct display *d)
{
	d->sdl.SetWindowTitle(d->window, d->menu && !d->ui ? "Blue (paused: F12 resumes)" :
				    d->captured ? "Blue (Control-Option releases the mouse)" : "Blue");
}

/* Whether input goes to the menu, a prompt or the launcher, rather than the guest */
static bool ui_input(const struct display *d)
{
	return d->menu || d->prompt || d->has_launcher;
}

/* The host's pointer is shown for the menu and prompts (the guest's doesn't move meanwhile) */
static void show_pointer(struct display *d)
{
	bool host_cursor = (d->menu || d->prompt || d->has_launcher) && d->ui;
	if (d->seamless_active && !seamless_host_pointer_inside())
		host_cursor = true;
	d->sdl.ShowCursor(host_cursor ? 1 : 0);
}

/*
 * Shows or hides the status bar. The window grows or shrinks to keep the
 * screen's size (as far as the display has room), unless it keeps its size
 * (fullscreen, maximized): then it's the screen that fits it that changes,
 * as if the user had resized it.
 */
static void show_status_bar(struct display *d, bool on)
{
	if (on == d->status_bar || (on && !d->ui))
		return;
	int ww, wh, pw, ph;
	d->sdl.GetWindowSize(d->window, &ww, &wh);
	d->status_bar = on;
	if (d->whole_screen || (d->sdl.GetWindowFlags(d->window) & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MAXIMIZED))) {
		struct display_event ev = { .type = DISPLAY_EVENT_RESIZE };
		window_size(d, &ww, &wh, &pw, &ph);
		screen_for_window(d, wh, pw, ph, &ev.x, &ev.y);
		emit(d, &ev, NULL, 0);
	} else {
		int nw = ww, nh = wh + (on ? UI_STATUS_BAR_HEIGHT : -UI_STATUS_BAR_HEIGHT), top, left, bottom, right;
		SDL_Rect r;
		if (on && window_room(d, &r, &top, &left, &bottom, &right) && nh > r.h - top - bottom && wh > 0) {
			/* (it would go off the display: the screen's part smaller instead, keeping its shape) */
			int room = r.h - top - bottom - UI_STATUS_BAR_HEIGHT;
			nw = (int)lround((double)ww * room / wh);
			nh = room + UI_STATUS_BAR_HEIGHT;
		}
		resize_window(d, nw, nh);
	}
	d->stale = true;
}

static void chooser_wake(void *arg)
{
	wake(arg);
}

/* Whether the host's own file chooser is used, as BLUE_CHOOSER=host says, and not Blue's browser */
static bool host_chooser(void)
{
	const char *which = getenv("BLUE_CHOOSER");
#ifdef __HAIKU__
	if (!which)
		return true;
#endif
	return which && !strcmp(which, "host");
}

/* The launcher's info the window shows: the launcher's, or the menu's Settings' */
static const struct ui_launcher *launcher_info(const struct display *d)
{
	return d->has_launcher ? &d->launcher : d->has_settings ? &d->settings : NULL;
}

/*
 * A file, folder or place to be chosen, with Blue's browser (or the host's chooser): one at a time. False if there's
 * none to open; `kind` is what it's for, which decides where the browser opens.
 */
static bool choose(struct display *d, const struct chooser_request *rq, unsigned kind)
{
	if (d->chooser || d->browser)
		return true;
	if (host_chooser()) {
		d->chooser = chooser_open(rq, chooser_wake, d);
		if (d->chooser)
			return true;
	}
	const struct ui_launcher *info = launcher_info(d);
	struct browser_request br = {
		.kind = rq->kind == CHOOSER_FILE ? BROWSER_FILE : rq->kind == CHOOSER_FOLDER ? BROWSER_FOLDER : BROWSER_SAVE,
		.message = rq->message, .button = rq->button, .name = rq->name, .existing_ok = rq->existing_ok,
		.start = d->browse_dir[kind][0] ? d->browse_dir[kind] : NULL,
	};
	char folder[BROWSER_PATH];
	if (kind == BROWSE_FILE && info && d->chooser_launch && d->chooser_event.index >= 0 &&
	    d->chooser_event.index < UI_FILES && info->file[d->chooser_event.index][0]) {
		/* (a file of the machine's already: where it is) */
		snprintf(folder, sizeof folder, "%s", info->file[d->chooser_event.index]);
		char *slash = strrchr(folder, '/');
		if (slash && slash != folder) {
			*slash = '\0';
			br.start = folder;
		}
	} else if (kind == BROWSE_FILE && info && info->disks[0] && d->chooser_event.index == UI_FILE_NVRAM) {
		/* (else beside the settings, where Mac OS's own settings are kept by default) */
		snprintf(folder, sizeof folder, "%s", info->disks);
		char *slash = strrchr(folder, '/');
		if (slash && slash != folder) {
			*slash = '\0';
			br.start = folder;
		}
	}
	if (kind == BROWSE_NEW && info && info->disks[0]) {
		mkdir(info->disks, 0777);       /* (where Blue keeps its disks: the folder beside the settings' is made as it's needed) */
		br.place_name = "Blue's disks";
		br.place_path = info->disks;
		if (!br.start)
			br.start = info->disks;
	}
	/* what was used lately for this (settings.h's kinds are the first four), and the folder the newest is in */
	const char *recent[UI_RECENTS];
	char recent_folder[BROWSER_PATH];
	if (info && kind < UI_RECENT_KINDS) {
		for (unsigned k = 0; k < info->recents[kind] && br.recents < UI_RECENTS; k++)
			recent[br.recents++] = info->recent[kind][k];
		br.recent = recent;
		if (!br.start && br.recents) {
			snprintf(recent_folder, sizeof recent_folder, "%s", recent[0]);
			char *slash = strrchr(recent_folder, '/');
			if (slash && slash != recent_folder) {
				*slash = '\0';
				br.start = recent_folder;
			}
		}
	}
	d->browser = browser_open(&br);
	d->browse_class = kind;
	d->stale = true;
	return d->browser != NULL;
}

/*
 * A drive's Insert...: a file to choose (one at a time), which the machine puts in that drive as if
 * dropped (browse_chosen()). If none can be, the machine's told so (no path).
 */
static void insert(struct display *d, unsigned k)
{
	char name[24], message[80];
	if (d->chooser || d->browser)
		return;
	snprintf(name, sizeof name, "%s", k < d->drives.count ? d->drives.drive[k].name : "drive");
	const bool floppy = !strncmp(name, "Floppy", 6);
	if (name[0] >= 'A' && name[0] <= 'Z' && name[1] >= 'a' && name[1] <= 'z')
		name[0] = (char)(name[0] - 'A' + 'a');          /* ("floppy drive"; "CD-ROM drive" stays) */
	snprintf(message, sizeof message, "Choose a disk image to put in the %s", name);
	struct chooser_request rq = { .kind = CHOOSER_FILE, .message = message, .button = "Insert" };
	d->chooser_drive = k;
	d->chooser_launch = false;
	if (!choose(d, &rq, floppy ? BROWSE_FLOPPY : BROWSE_CD)) {
		struct display_event ev = { .type = DISPLAY_EVENT_MENU_ACTION, .action = (enum ui_action)(UI_INSERT + k) };
		emit(d, &ev, NULL, 0);
	}
}

/* What the launcher did, for the machine: its numbers in the event, and a file chosen (to free) with it */
static void launched(struct display *d, const struct ui_launch_event *e, char *path)
{
	struct display_event ev = { .type = DISPLAY_EVENT_MENU_ACTION, .action = UI_LAUNCH, .button = (int)e->what,
				    .x = e->index, .value = e->value };
	emit(d, &ev, path, 0);
}

/*
 * What was done in the launcher: told to the machine, but for what needs a file, folder or place to be
 * chosen, which is done first (the machine's told so, with no path, if it can't be)
 */
static void launch(struct display *d, const struct ui_launch_event *e)
{
	struct chooser_request rq = { .kind = CHOOSER_FILE, .button = "Choose" };
	const struct ui_launcher *info = launcher_info(d);
	unsigned kind = BROWSE_DISK;
	switch (e->what) {
	case UI_LAUNCH_ADD_DISK:
		rq.message = "Choose a disk image to add to the Mac";
		break;
	case UI_LAUNCH_ADD_CDROM:
		rq.message = "Choose a CD image to add to the Mac";
		kind = BROWSE_CD;
		break;
	case UI_LAUNCH_CHANGE:
		rq.message = "Choose another image for this drive";
		if (info && e->index >= 0 && (unsigned)e->index < info->drives && info->drive[e->index].cdrom)
			kind = BROWSE_CD;
		break;
	case UI_LAUNCH_ADD_FLOPPY:
		rq.message = "Choose a floppy image to add to the Mac";
		kind = BROWSE_FLOPPY;
		break;
	case UI_LAUNCH_SHARE:
		rq = (struct chooser_request){ .kind = CHOOSER_FOLDER, .message = "Choose a folder to show Mac OS as a disk",
					       .button = "Share" };
		kind = BROWSE_FOLDER;
		break;
	case UI_LAUNCH_NEW_DISK:
		rq = (struct chooser_request){ .kind = CHOOSER_SAVE, .message = "Where to put the new disk image",
					       .button = "Create", .name = "Macintosh HD.img" };
		kind = BROWSE_NEW;
		break;
	case UI_LAUNCH_CHOOSE_FILE:
		kind = BROWSE_FILE;
		if (e->index == UI_FILE_NVRAM)  /* (a file that may be there already, which is used as it is) */
			rq = (struct chooser_request){ .kind = CHOOSER_SAVE, .message = "Choose a file to keep Mac OS's settings in",
						       .button = "Choose", .name = "blue.nvram", .existing_ok = true };
		else if (e->index == UI_FILE_ENABLER)
			rq.message = "Choose the MacBinary System Enabler for this version of Mac OS";
		else
			rq.message = e->index == UI_FILE_ROM ? "Choose a ROM file to start the Mac from" :
								 "Choose the file of numbers the modem dials";
		break;
	case UI_LAUNCH_SET_FILE:                /* (typed: its text goes with the event) */
	case UI_LAUNCH_MACHINE_SWITCH:
	case UI_LAUNCH_MACHINE_NEW:
	case UI_LAUNCH_MACHINE_DUPLICATE:
	case UI_LAUNCH_MACHINE_RENAME:
	case UI_LAUNCH_FORWARD_ADD:
	case UI_LAUNCH_MODEM_LISTEN:
	case UI_LAUNCH_USB_SET:
		launched(d, e, strdup(e->text));
		return;
	default:
		launched(d, e, NULL);
		return;
	}
	if (d->chooser || d->browser)
		return;
	d->chooser_launch = true;
	d->chooser_event = *e;
	if (!choose(d, &rq, kind))
		launched(d, e, NULL);
}

/* What was chosen: for the launcher's event, or the drive's Insert..., with the path (to free) */
static void chose(struct display *d, char *path)
{
	if (d->chooser_launch) {
		launched(d, &d->chooser_event, path);
		return;
	}
	struct display_event ev = { .type = DISPLAY_EVENT_MENU_ACTION, .action = (enum ui_action)(UI_INSERT + d->chooser_drive) };
	emit(d, &ev, path, 0);
}

/* ... the host's chooser's file (or that it went wrong), once it's done */
static void insert_chosen(struct display *d)
{
	char *path;
	enum chooser_state state = chooser_poll(d->chooser, &path);
	if (state == CHOOSER_WAITING)
		return;
	d->chooser = NULL;
	if (state != CHOOSER_CANCELLED)
		chose(d, path);
}

/* ... and the browser's, once it's closed; its folder is where the next of the kind opens */
static void browse_chosen(struct display *d)
{
	struct browser *b = d->browser;
	if (b->state == BROWSER_OPEN)
		return;
	char *path = browser_take(b);
	d->browser = NULL;
	browser_free(b);
	d->stale = true;
	if (!path)
		return;
	char *slash = strrchr(path, '/');
	if (slash && slash != path && (size_t)(slash - path) < sizeof d->browse_dir[0])
		snprintf(d->browse_dir[d->browse_class], sizeof d->browse_dir[0], "%.*s", (int)(slash - path), path);
	chose(d, path);
}

/*
 * What was chosen in the menu or a prompt: fullscreen, the status bar and
 * the scale are the window's, Insert... its chooser
 */
static void chosen(struct display *d, enum ui_action action)
{
	struct display_event ev = { .type = DISPLAY_EVENT_MENU_ACTION, .action = action };
	unsigned prompt = 0;
	if (action >= UI_INSERT && action <= UI_INSERT_LAST) {
		insert(d, (unsigned)(action - UI_INSERT));
		return;
	}
	if (action == UI_LAUNCH && d->ui) {
		struct ui_launch_event e;
		ui_launch_event(d->ui, &e);
		launch(d, &e);
		return;
	}
	if (action == UI_PAD_EDIT && d->ui) {
		/* (the machine's to act on: the type's id in path, the rest in numbers) */
		struct ui_pad_edit e;
		ui_pad_edit(d->ui, &e);
		ev.button = (int)e.change;
		ev.value = (int)e.control;
		ev.x = e.change == UI_PAD_SET ? (int)((uint32_t)e.action.function << 24 | (uint32_t)e.action.modifiers << 16 |
						      (uint32_t)e.action.key << 8 | e.action.chr) : (int)e.mode;
		emit(d, &ev, strdup(e.id), 0);
		return;
	}
	if (action >= UI_SCALE && action <= UI_SCALE_LAST) {
		d->scale_chosen = (unsigned)(action - UI_SCALE);
		unsigned scale = d->scale_chosen ? d->scale_chosen : d->scale_auto;
		if (scale != d->scale) {
			d->scale = scale;
			rescale(d);
		}
		d->stale = true;
		emit(d, &ev, NULL, 0);          /* (the machine keeps it with the rest of the settings) */
		return;
	}
	switch (action) {
	case UI_FULLSCREEN:
		if (d->whole_screen)
			return;
		d->fullscreen = !d->fullscreen;
		d->sdl.SetWindowFullscreen(d->window, d->fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
		d->stale = true;
		if (d->fullscreen && d->seamless_wanted)
			emit(d, &ev, NULL, 0);
		return;
	case UI_SEAMLESS:
		if (!d->seamless_wanted && d->fullscreen) {
			d->fullscreen = false;
			d->sdl.SetWindowFullscreen(d->window, 0);
		}
		d->stale = true;
		break;
	case UI_STATUS_BAR:
		show_status_bar(d, !d->status_bar);
		emit(d, &ev, NULL, 0);
		return;
	case UI_INTEGER_SCALE:
		d->integer = !d->integer;
		d->stale = true;
		emit(d, &ev, NULL, 0);
		return;
	case UI_RESUME:
		ev.type = DISPLAY_EVENT_MENU;
		break;
	case UI_PROMPT_YES:
	case UI_PROMPT_NO:
	case UI_PROMPT_ALT:
		d->prompt = false;
		prompt = d->prompt_id;
		show_pointer(d);
		d->stale = true;
		break;
	default:
		break;
	}
	emit(d, &ev, NULL, prompt);
}

/* ---- game controllers -------------------------------------------------------------- */

/* Blue's number for a controller, by its joystick's instance ID (-1: not one that's open) */
static int pad_number(const struct display *d, int32_t id)
{
	for (int k = 0; k < PAD_MAX; k++)
		if (d->pad[k].controller && d->pad[k].id == id)
			return k;
	return -1;
}

/* A controller plugged in (SDL's device index; at startup, each that's there): opened, and numbered */
static void pad_added(struct display *d, int index)
{
	struct sdl *s = &d->sdl;
	if (pad_number(d, s->JoystickGetDeviceInstanceID(index)) >= 0)
		return;
	int k = 0;
	while (k < PAD_MAX && d->pad[k].controller)
		k++;
	void *gc = k < PAD_MAX ? s->GameControllerOpen(index) : NULL;
	if (!gc) {
		fprintf(stderr, "display: a game controller can't be used (%s)\n",
			k < PAD_MAX ? s->GetError() : "Blue takes four at most");
		return;
	}
	d->pad[k].controller = gc;
	d->pad[k].id = s->JoystickInstanceID(s->GameControllerGetJoystick(gc));
	const char *name = s->GameControllerName(gc);
	struct display_event ev = { .type = DISPLAY_EVENT_PAD_ADDED, .pad = k };
	if (s->JoystickGetGUID) {
		/* (as SDL_JoystickGetGUIDString() has it: its type, for the mappings of Blue's) */
		struct sdl_guid g = s->JoystickGetGUID(s->GameControllerGetJoystick(gc));
		for (unsigned n = 0; n < 16; n++)
			snprintf(ev.guid + 2 * n, 3, "%02x", g.data[n]);
	}
	for (unsigned n = 0; n < PAD_MAX; n++)
		ev.value |= d->virtual_pad[n].joystick && d->virtual_pad[n].id == d->pad[k].id;
	emit(d, &ev, strdup(name ? name : "Game controller"), 0);
}

/* ... and unplugged */
static void pad_removed(struct display *d, int32_t id)
{
	int k = pad_number(d, id);
	if (k < 0)
		return;
	d->sdl.GameControllerClose(d->pad[k].controller);
	d->pad[k].controller = NULL;
	struct display_event ev = { .type = DISPLAY_EVENT_PAD_REMOVED, .pad = k };
	emit(d, &ev, NULL, 0);
}

/* A virtual controller's change (display_pad_virtual()): SDL then sends its events as a real one's */
static void pad_request(struct display *d, const struct display_pad_request *r)
{
	struct sdl *s = &d->sdl;
	if (r->n >= PAD_MAX)
		return;
	void **joystick = &d->virtual_pad[r->n].joystick;
	if (r->op == DISPLAY_PAD_PLUG && r->value && !*joystick) {
		/* (a script's run in the window, the window in front or not: the host's own pads are ignored then) */
		s->SetHintWithPriority(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1", SDL_HINT_OVERRIDE);
		int index = s->JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER, PAD_AXES,
						     SDL_CONTROLLER_VIRTUAL_BUTTONS, 0);
		*joystick = index >= 0 ? s->JoystickOpen(index) : NULL;
		if (!*joystick) {
			fprintf(stderr, "display: no virtual game controller (%s)\n", s->GetError());
			return;
		}
		d->virtual_pad[r->n].id = s->JoystickInstanceID(*joystick);
		/* (a trigger's axis is at its lowest at rest) */
		s->JoystickSetVirtualAxis(*joystick, PAD_LEFT_TRIGGER, -32768);
		s->JoystickSetVirtualAxis(*joystick, PAD_RIGHT_TRIGGER, -32768);
	} else if (r->op == DISPLAY_PAD_PLUG && !r->value && *joystick) {
		s->JoystickClose(*joystick);
		*joystick = NULL;
		for (int k = 0; k < s->NumJoysticks(); k++) {
			if (s->JoystickGetDeviceInstanceID(k) == d->virtual_pad[r->n].id) {
				s->JoystickDetachVirtual(k);
				break;
			}
		}
	} else if (r->op == DISPLAY_PAD_BUTTON && *joystick) {
		s->JoystickSetVirtualButton(*joystick, (int)r->which, r->value != 0);
	} else if (r->op == DISPLAY_PAD_AXIS && *joystick) {
		int v = r->which >= PAD_LEFT_TRIGGER ? 2 * r->value - 32768 : r->value;
		s->JoystickSetVirtualAxis(*joystick, (int)r->which, (int16_t)(v < -32768 ? -32768 : v > 32767 ? 32767 : v));
	}
}

/* The keys the menu takes (for moving about it from the keyboard) */
static void menu_key(struct display *d, unsigned scancode, bool down)
{
	static const struct { unsigned scancode; enum ui_key key; } keys[] = {
		{ SDL_SCANCODE_TAB, UI_KEY_TAB }, { SDL_SCANCODE_LEFT, UI_KEY_LEFT }, { SDL_SCANCODE_RIGHT, UI_KEY_RIGHT },
		{ SDL_SCANCODE_UP, UI_KEY_UP }, { SDL_SCANCODE_DOWN, UI_KEY_DOWN }, { SDL_SCANCODE_SPACE, UI_KEY_SPACE },
		{ SDL_SCANCODE_RETURN, UI_KEY_ENTER }, { SDL_SCANCODE_KP_ENTER, UI_KEY_ENTER },
		/* (for text fields and the file browser) */
		{ SDL_SCANCODE_ESCAPE, UI_KEY_ESCAPE }, { SDL_SCANCODE_BACKSPACE, UI_KEY_BACKSPACE },
		{ SDL_SCANCODE_DELETE, UI_KEY_DELETE }, { SDL_SCANCODE_HOME, UI_KEY_HOME }, { SDL_SCANCODE_END, UI_KEY_END },
		{ SDL_SCANCODE_PAGEUP, UI_KEY_PAGE_UP }, { SDL_SCANCODE_PAGEDOWN, UI_KEY_PAGE_DOWN },
		{ SDL_SCANCODE_A, UI_KEY_A }, { SDL_SCANCODE_C, UI_KEY_C }, { SDL_SCANCODE_V, UI_KEY_V },
		{ SDL_SCANCODE_X, UI_KEY_X },
	};
	for (size_t k = 0; d->ui && k < sizeof keys / sizeof keys[0]; k++)
		if (keys[k].scancode == scancode)
			ui_key(d->ui, keys[k].key, down);
}

/* macOS can omit key-ups during Command shortcuts. Modifiers get their own releases. */
static void clear_shortcut_keys(struct display *d)
{
	uint8_t keep[sizeof d->held] = { 0 };
	for (unsigned sc = SDL_SCANCODE_LCTRL; sc <= SDL_SCANCODE_RGUI; sc++) {
		uint8_t code = display_hid_to_adb(sc);
		if (code < 0x80)
			keep[code >> 3] |= (uint8_t)(1u << (code & 7));
	}
	for (unsigned k = 0; k < sizeof keep; k++)
		atomic_fetch_and(&d->held[k], keep[k]);
}

static const uint8_t modifier_codes[] = { 0x3A, 0x7C, 0x37 };

/* A release belongs to the guest if the press went there, even across F12 or a prompt. */
static void release_modifier(struct display *d, unsigned index)
{
	if (d->guest_modifier[index]) {
		struct display_event up = { .type = DISPLAY_EVENT_KEY, .adb_key = modifier_codes[index], .down = false };
		emit(d, &up, NULL, 0);
		d->guest_modifier[index] = false;
	}
}

/* A key's ADB code on the keyboard the guest has (display_hid_to_adb()'s are an ANSI one's) */
static uint8_t guest_code(struct display *d, unsigned scancode)
{
	uint8_t code = display_hid_to_adb(scancode);
	if ((code == 0x0A || code == 0x32) && atomic_load(&d->iso_keyboard))
		code ^= 0x0A ^ 0x32;
	return code;
}

/* An SDL event: for the machine (as events it takes), the menu or a prompt, or the window itself */
static void handle(struct display *d, SDL_Event *e)
{
	struct display_event ev = { .type = DISPLAY_EVENT_NONE };
	switch (e->type) {
	case SDL_QUIT:                  /* (the close button, Quit in the menu bar or the Dock: see catch_signals()) */
		ev.type = DISPLAY_EVENT_CLOSE;
		break;
	case SDL_RENDER_TARGETS_RESET:
		scaled_stale(d, 0, d->height);
		d->stale = true;
		return;
	case SDL_CLIPBOARDUPDATE:
		ev.type = DISPLAY_EVENT_CLIPBOARD;
		break;
	case SDL_TEXTINPUT:             /* (for a text field: the guest has the keys' scancodes) */
		if (d->ui && (d->menu || d->has_launcher)) {
			char text[sizeof e->text.text + 1];
			memcpy(text, e->text.text, sizeof e->text.text);
			text[sizeof e->text.text] = '\0';
			ui_text(d->ui, text);
			d->stale = true;
		}
		return;
	case SDL_WINDOWEVENT:
		if (e->window.event == SDL_WINDOWEVENT_ENTER) {
			d->pointer_inside = true;
			if (d->seamless_active)
				d->stale = true;
			return;
		}
		if (e->window.event == SDL_WINDOWEVENT_LEAVE) {
			d->pointer_inside = false;
			if (d->seamless_active)
				d->stale = true;
			return;
		}
		if (e->window.event == SDL_WINDOWEVENT_FOCUS_GAINED) {
			struct display_event focus = { .type = DISPLAY_EVENT_FOCUS, .down = true };
			emit(d, &focus, NULL, 0);
			ev.type = DISPLAY_EVENT_CLIPBOARD;
			break;
		}
		if (e->window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
			/* (keys let go elsewhere aren't seen) */
			d->ctrl[0] = d->ctrl[1] = d->alt[0] = d->alt[1] = false;
			d->option[0] = d->option[1] = d->gui[0] = d->gui[1] = false;
			for (unsigned k = 0; k < 3; k++)
				release_modifier(d, k);
			for (unsigned k = 0; k < sizeof d->held; k++)
				atomic_store(&d->held[k], 0);
			ev.type = DISPLAY_EVENT_FOCUS;
			ev.down = false;
			break;
		}
		/* (perhaps to another display, or of another density) */
		if (e->window.event == SDL_WINDOWEVENT_SHOWN || e->window.event == SDL_WINDOWEVENT_MOVED ||
		    e->window.event == SDL_WINDOWEVENT_DISPLAY_CHANGED || e->window.event == SDL_WINDOWEVENT_SIZE_CHANGED)
			d->recheck = true;
		/* (some compositors, Wayland's, resize the window only as fast as it's drawn) */
		if (e->window.event == SDL_WINDOWEVENT_EXPOSED || e->window.event == SDL_WINDOWEVENT_SIZE_CHANGED) {
			if (d->seamless_active && e->window.event == SDL_WINDOWEVENT_SIZE_CHANGED)
				seamless_host_refresh(d->sdl.lib, d->window);
			d->stale = true;
			return;
		}
		if (e->window.event == SDL_WINDOWEVENT_RESIZED) {
			int ww, wh, pw, ph;
			double density = window_size(d, &ww, &wh, &pw, &ph);
			ev.type = DISPLAY_EVENT_RESIZE;
			screen_for_window(d, e->window.data2, (int)lround(e->window.data1 * density),
					  (int)lround(e->window.data2 * density), &ev.x, &ev.y);
		}
		break;
	case SDL_KEYDOWN:
	case SDL_KEYUP: {
		bool down = e->type == SDL_KEYDOWN;
		unsigned sc = (unsigned)e->key.scancode;
		bool gui = sc == SDL_SCANCODE_LGUI || sc == SDL_SCANCODE_RGUI;
		bool alt = sc == SDL_SCANCODE_LALT || sc == SDL_SCANCODE_RALT;
		bool shared = false;
		int modifier = -1;
		uint8_t code = guest_code(d, sc);
		if (gui || alt) {
			bool right = sc == SDL_SCANCODE_RGUI || sc == SDL_SCANCODE_RALT;
			bool *physical = gui ? d->gui : d->option;
			if (!d->gui[0] && !d->gui[1] && !d->option[0] && !d->option[1])
				d->chord_swapped = atomic_load(&d->swap_option_command);
			physical[right] = down;
			if (gui && !down && !physical[!right])
				clear_shortcut_keys(d); /* macOS suppresses key-ups based on physical Command */
			bool command = gui != d->chord_swapped;
			modifier = command ? 2 : right;
			code = modifier_codes[modifier];
			shared = command && physical[!right];
		}
		/* what's down, whoever gets the key (a repeat says it was held before the window had the keyboard) */
		if (!shared && code < 0x80) {
			const uint8_t bit = (uint8_t)(1u << (code & 7));
			if (down)
				atomic_fetch_or(&d->held[code >> 3], bit);
			else
				atomic_fetch_and(&d->held[code >> 3], (uint8_t)~bit);
		}
		if (e->key.repeat)
			return;
		if (d->ui && ui_input(d))       /* (what's held, for a text field's shortcuts and selecting with Shift) */
			ui_modifiers(d->ui, e->key.mod & KMOD_SHIFT, e->key.mod & KMOD_CTRL, e->key.mod & KMOD_ALT,
				     e->key.mod & KMOD_GUI);
		if (modifier >= 0 && !down && !shared)
			release_modifier(d, modifier);
		/* (a key for a game controller's button, chosen in the menu: Esc too) */
		if (d->menu && d->ui && ui_capturing(d->ui) && sc != SDL_SCANCODE_F12) {
			if (!shared)
				ui_capture_key(d->ui, code, down);
			d->stale = true;
			return;
		}
		/* a text field being edited, or the file browser: Esc is theirs, not the menu's */
		if (sc == SDL_SCANCODE_ESCAPE && d->ui && ui_input(d) && ui_wants_keys(d->ui)) {
			menu_key(d, sc, down);
			d->stale = true;
			return;
		}
		/* F12 opens and closes the menu (Esc closes it too): the guest doesn't get them */
		if (sc == SDL_SCANCODE_F12 || (d->menu && sc == SDL_SCANCODE_ESCAPE)) {
			if (down)
				ev.type = DISPLAY_EVENT_MENU;
			break;
		}
		if (d->menu || (d->has_launcher && !d->prompt)) {
			menu_key(d, sc, down);
			d->stale = true;
			return;
		}
		if (d->prompt) {                /* (Esc is its "no") */
			d->stale = true;
			if (sc != SDL_SCANCODE_ESCAPE)
				menu_key(d, sc, down);
			else if (down)
				chosen(d, d->prompt_no[0] ? UI_PROMPT_NO : UI_PROMPT_YES);
			return;
		}
		if (sc == SDL_SCANCODE_EJECT) {
			if (down)
				ev.type = DISPLAY_EVENT_EJECT;
			break;
		}
		/* Control and Option (Ctrl and Alt) together: the release key (and keys to the guest too) */
		if (sc == SDL_SCANCODE_LCTRL || sc == SDL_SCANCODE_RCTRL)
			d->ctrl[sc == SDL_SCANCODE_RCTRL] = down;
		if (sc == SDL_SCANCODE_LALT || sc == SDL_SCANCODE_RALT)
			d->alt[sc == SDL_SCANCODE_RALT] = down;
		if (down && (d->ctrl[0] || d->ctrl[1]) && (d->alt[0] || d->alt[1]) &&
		    (sc == SDL_SCANCODE_LCTRL || sc == SDL_SCANCODE_RCTRL || sc == SDL_SCANCODE_LALT ||
		     sc == SDL_SCANCODE_RALT)) {
			struct display_event release = { .type = DISPLAY_EVENT_RELEASE_MOUSE };
			emit(d, &release, NULL, 0);
		}
		if (modifier >= 0) {
			if (!down || d->guest_modifier[modifier])
				return;
			d->guest_modifier[modifier] = true;
		}
		if (sc == SDL_SCANCODE_CAPSLOCK) {
			/* the ADB caps lock key latches: down when engaged, up when released */
			if (!down)
				return;
			d->caps_lock = !d->caps_lock;
			down = d->caps_lock;
		}
		if (code == 0xFF)
			return;
#ifdef __HAIKU__
		/* Refresh before the guest sees Paste, even if the change and
		 * keypress arrived together or Blue never lost keyboard focus. */
		if (down && sc == SDL_SCANCODE_V && d->guest_modifier[2] && d->clipboard_active) {
			struct display_event paste = { .type = DISPLAY_EVENT_CLIPBOARD };
			emit(d, &paste, NULL, 0);
		}
#endif
		ev.type = DISPLAY_EVENT_KEY;
		ev.adb_key = code;
		ev.down = down;
		break;
	}
	case SDL_MOUSEMOTION:
		if (ui_input(d)) {
			if (d->ui)
				ui_mouse_move(d->ui, (float)e->motion.x, (float)e->motion.y);
			d->stale = true;
			return;
		}
		ev.type = DISPLAY_EVENT_MOUSE_MOVE;
		to_screen(d, e->motion.x, e->motion.y, &ev.x, &ev.y);
		ev.dx = e->motion.xrel;
		ev.dy = e->motion.yrel;
		break;
	case SDL_MOUSEBUTTONDOWN:
	case SDL_MOUSEBUTTONUP:
		if (ui_input(d)) {
			/* (SDL's buttons are left, middle, right; Dear ImGui's left, right, middle) */
			static const int buttons[4] = { -1, 0, 2, 1 };
			if (d->ui && e->button.button < 4)
				ui_mouse_button(d->ui, buttons[e->button.button], e->type == SDL_MOUSEBUTTONDOWN);
			d->stale = true;
			return;
		}
		/* (a click on the status bar isn't one at the bottom of the screen; letting go anywhere is) */
		if (e->type == SDL_MOUSEBUTTONDOWN && !d->captured && on_status_bar(d, e->button.y))
			return;
		ev.type = DISPLAY_EVENT_MOUSE_BUTTON;
		ev.button = e->button.button - 1;
		ev.down = e->type == SDL_MOUSEBUTTONDOWN;
		to_screen(d, e->button.x, e->button.y, &ev.x, &ev.y);
		break;
	case SDL_MOUSEWHEEL:
		if (ui_input(d) && d->ui) {
			float flip = e->wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1.0f : 1.0f;
			ui_mouse_wheel(d->ui, flip * (float)e->wheel.x, flip * (float)e->wheel.y);
			d->stale = true;
			return;
		}
		if (ui_input(d))
			return;
		/* (in parts of a line: a trackpad's small movements too, where SDL has them) */
		ev.type = DISPLAY_EVENT_WHEEL;
		ev.dx = d->precise_wheel ? (int)lroundf(e->wheel.precise_x * WHEEL_LINE) : e->wheel.x * WHEEL_LINE;
		ev.dy = d->precise_wheel ? (int)lroundf(e->wheel.precise_y * WHEEL_LINE) : e->wheel.y * WHEEL_LINE;
		if (!ev.dx && !ev.dy)
			return;
		break;
	case SDL_CONTROLLERDEVICEADDED:
		pad_added(d, e->cdevice.which);
		return;
	case SDL_CONTROLLERDEVICEREMOVED:
		pad_removed(d, e->cdevice.which);
		return;
	case SDL_CONTROLLERBUTTONDOWN:
	case SDL_CONTROLLERBUTTONUP:
		ev.pad = pad_number(d, e->cbutton.which);
		if (ev.pad < 0 || e->cbutton.button >= PAD_BUTTONS)
			return;
		ev.type = DISPLAY_EVENT_PAD_BUTTON;
		ev.button = e->cbutton.button;
		ev.down = e->type == SDL_CONTROLLERBUTTONDOWN;
		break;
	case SDL_CONTROLLERAXISMOTION:
		ev.pad = pad_number(d, e->caxis.which);
		if (ev.pad < 0 || e->caxis.axis >= PAD_AXES)
			return;
		ev.type = DISPLAY_EVENT_PAD_AXIS;
		ev.button = e->caxis.axis;
		ev.value = e->caxis.value;
		break;
	case SDL_DROPFILE:
	case SDL_DROPTEXT: {
		if (!e->drop.file)
			return;
		char *path = e->type == SDL_DROPFILE ? strdup(e->drop.file) : NULL;
		d->sdl.free(e->drop.file);
		if (!path)
			return;
		ev.type = DISPLAY_EVENT_DROP_FILE;
		emit(d, &ev, path, 0);
		return;
	}
	default:
		return;
	}
	if (ev.type != DISPLAY_EVENT_NONE)
		emit(d, &ev, NULL, 0);
}

/* What the window takes over (host.lock held) to act on afterwards */
struct taken {
	bool frame;                     /* a frame ended (with changes or not) */
	uint64_t ended_ns;              /* when the frame taken was handed over (0: none taken) */
	bool resized;                   /* the screen's size changed */
	bool following;                 /* the screen began to follow a window that's the whole screen */
	unsigned width, height;
	struct video_rows bands[BANDS]; /* the rows converted, to upload */
	unsigned nbands;
	bool menu, prompt;              /* opened or closed */
	bool launcher;                  /* shown, changed or taken away */
	int capture, status_bar, shortcuts, seamless_active;
	char *clipboard;
	bool clipboard_asked;
	bool close;
	struct display_pad_request pad_requests[64];
	unsigned pad_request_count;
	struct print_job prints[PRINTS];
	unsigned print_count;
};

/*
 * The screen's changed rows converted into argb (what the texture is
 * updated from), in bands to upload (host.lock held: the machine doesn't
 * touch the frame meanwhile)
 */
static void take_frame(struct display *d, struct taken *t)
{
	struct display_frame *f = &d->frame;
	unsigned w = d->frame_w, h = d->frame_h;
	if (!d->frame_ended || !w || !h || !f->palette.bpp)
		return;
	d->frame_ended = false;
	t->frame = true;
	if ((size_t)w * h > d->argb_size) {
		uint32_t *argb = realloc(d->argb, (size_t)w * h * sizeof *argb);
		if (!argb)
			return;
		d->argb = argb;
		d->argb_size = (size_t)w * h;
	}
	if (w != d->width || h != d->height) {
		t->resized = true;
		t->width = w;
		t->height = h;
	}
	bool unmask = d->was_masked && !d->frame_masked;
	if (unmask)
		memset(f->changed, 1, h);
	uint64_t cpu = clock_ns(CLOCK_THREAD_CPUTIME_ID), t0 = clock_ns(CLOCK_MONOTONIC);
	for (unsigned y = 0; y < h;) {
		if (!f->changed[y]) {
			y++;
			continue;
		}
		unsigned to = y + 1;
		while (to < h && f->changed[to])
			to++;
		video_convert(&f->palette, f->pixels + (size_t)y * d->frame_rb, d->frame_rb, w, to - y, d->argb + (size_t)y * w,
			      (size_t)w * 4);
		if (d->frame_masked && d->frame_mask) {
			for (unsigned r = y; r < to; r++)
				seamless_apply_row(d->argb + (size_t)r * w,
						   d->frame_mask + (size_t)r * d->frame_mask_words, w);
		}
		memset(f->changed + y, 0, to - y);
		if (t->nbands && (y - t->bands[t->nbands - 1].to < BAND_GAP || t->nbands == BANDS))
			t->bands[t->nbands - 1].to = to;
		else
			t->bands[t->nbands++] = (struct video_rows){ y, to };
		y = to;
	}
	d->was_masked = d->frame_masked;
	d->has_mask = d->frame_masked;
	if (d->frame_masked) {
		if (d->frame_rects_gen != d->rects_gen || d->frame_accept_all != d->rects_accept_all) {
			memcpy(d->rects, d->frame_rects, d->frame_nrects * sizeof *d->rects);
			d->nrects = d->frame_nrects;
			d->rects_gen = d->frame_rects_gen;
			d->rects_accept_all = d->frame_accept_all;
			d->stale = true;
		}
	}
	if (t->resized) {               /* (all of it is shown anew) */
		t->bands[0] = (struct video_rows){ 0, h };
		t->nbands = 1;
	}
	if (t->nbands) {
		d->times.frames++;
		t->ended_ns = d->frame_end_ns;
	}
	timed(d, DISPLAY_TIME_CONVERT, t0, &cpu);
}

/* What the machine handed over (host.lock held) */
static void take(struct display *d, struct taken *t)
{
	struct handed *in = &d->in;
	take_frame(d, t);
	if (in->cursor_changed) {
		const struct display_cursor *c = &in->cursor;
		if (c->visible != d->cursor.visible ||
		    (c->visible && (c->x != d->cursor.x || c->y != d->cursor.y || c->image != d->cursor.image)))
			d->stale = true;
		if (c->image != d->cursor.image) {
			memcpy(d->cursor_pixels, in->cursor_pixels, sizeof d->cursor_pixels);
			d->cursor_images++;
		}
		d->cursor = *c;
		d->cursor.pixels = d->cursor_pixels;
		in->cursor_changed = false;
	}
	if (in->bar_changed) {
		d->bar = in->bar;
		d->stale |= d->status_bar;
		in->bar_changed = false;
	}
	if (in->menu_changed) {
		t->menu = d->menu != in->menu;
		d->menu = in->menu;
		in->menu_changed = false;
	}
	if (in->launcher_changed) {
		d->has_launcher = in->has_launcher;
		if (in->has_launcher)
			d->launcher = in->launcher;
		in->launcher_changed = false;
		t->launcher = true;
	}
	if (in->info_changed) {
		d->menu_mouse = in->mouse;
		d->throttle_mhz = in->throttle_mhz;
		memcpy(d->menu_status, in->status, sizeof d->menu_status);
		d->has_drives = in->has_drives;
		d->drives = in->drives;
		d->tools = in->tools;
		memcpy(d->tools_why_not, in->tools_why_not, sizeof d->tools_why_not);
		d->has_pads = in->has_pads;
		d->pads = in->pads;
		memcpy(d->mic, in->mic, sizeof d->mic);
		d->mic_on = in->mic_on;
		d->has_right_click = in->has_right_click;
		d->right_click = in->right_click;
		memcpy(d->modem, in->modem, sizeof d->modem);
		d->modem_call = in->modem_call;
		d->has_usb = in->has_usb;
		d->usb = in->usb;
		d->has_settings = in->has_settings;
		if (in->has_settings)
			d->settings = in->settings;
		d->seamless_wanted = in->seamless_wanted;
		d->seamless_show_desktop = in->seamless_show_desktop;
		memcpy(d->seamless_why_not, in->seamless_why_not, sizeof d->seamless_why_not);
		d->stale |= d->menu;
		in->info_changed = false;
	}
	memcpy(t->pad_requests, in->pad_requests, in->pad_request_count * sizeof in->pad_requests[0]);
	t->pad_request_count = in->pad_request_count;
	in->pad_request_count = 0;
	memcpy(t->prints, in->prints, in->print_count * sizeof in->prints[0]);
	t->print_count = in->print_count;
	in->print_count = 0;
	if (in->prompt_changed) {
		t->prompt = true;
		d->prompt = in->prompt;
		d->prompt_id = in->prompt_id;
		memcpy(d->prompt_text, in->prompt_text, sizeof d->prompt_text);
		memcpy(d->prompt_yes, in->prompt_yes, sizeof d->prompt_yes);
		memcpy(d->prompt_no, in->prompt_no, sizeof d->prompt_no);
		memcpy(d->prompt_alt, in->prompt_alt, sizeof d->prompt_alt);
		in->prompt_changed = false;
	}
	t->capture = in->capture;
	t->status_bar = in->status_bar;
	t->shortcuts = in->shortcuts;
	t->seamless_active = in->seamless_active;
	in->capture = in->status_bar = in->shortcuts = in->seamless_active = -1;
	if (in->follows >= 0) {
		t->following = in->follows && !d->follows && d->whole_screen;
		d->follows = in->follows;
	}
	in->follows = -1;
	t->clipboard = in->clipboard;
	in->clipboard = NULL;
	t->clipboard_asked = in->clipboard_asked;
	in->clipboard_asked = false;
	t->close = in->close;
	if (d->times_read)
		d->times.latency_max_ns = 0;
	d->times_read = false;
	d->times_out = d->times;
}

static void print_next(struct display *d);

static void set_seamless(struct display *d, bool on)
{
	if (on == d->seamless_active)
		return;
	if (on) {
		if (!d->seamless_supported)
			return;
		if (d->fullscreen) {
			d->fullscreen = false;
			d->sdl.SetWindowFullscreen(d->window, 0);
		}
		d->sdl.GetWindowPosition(d->window, &d->saved_x, &d->saved_y);
		d->sdl.GetWindowSize(d->window, &d->saved_w, &d->saved_h);
		d->has_saved_rect = true;
		d->sdl.SetWindowBordered(d->window, 0);
		check_display(d);
		SDL_Rect r = { 0, 0, 0, 0 };
		int disp = d->display >= 0 ? d->display : 0;
		if (!d->sdl.GetDisplayUsableBounds || d->sdl.GetDisplayUsableBounds(disp, &r) != 0 || r.w <= 0 || r.h <= 0)
			d->sdl.GetDisplayBounds(disp, &r);
		if (d->seamless_wayland && d->sdl.MaximizeWindow) {
			d->sdl.MaximizeWindow(d->window);
		} else {
			if (d->sdl.SetWindowResizable)
				d->sdl.SetWindowResizable(d->window, 0);
			if (r.w > 0 && r.h > 0) {
				d->sdl.SetWindowPosition(d->window, r.x, r.y);
				resize_window(d, r.w, r.h);
			}
		}
		if (!seamless_host_enable(d->sdl.lib, d->window, true, chooser_wake, d)) {
			if (d->seamless_wayland && d->sdl.RestoreWindow)
				d->sdl.RestoreWindow(d->window);
			d->sdl.SetWindowBordered(d->window, 1);
			if (d->sdl.SetWindowResizable)
				d->sdl.SetWindowResizable(d->window, 1);
			return;
		}
		d->seamless_active = true;
		d->has_mask = false;
		d->mac_inside = seamless_host_pointer_inside();
		show_pointer(d);
		int ww = r.w, wh = r.h, pw, ph;
		if (d->seamless_wayland || ww <= 0 || wh <= 0) {
			window_size(d, &ww, &wh, &pw, &ph);
		} else {
			double dens = d->density > 0 ? d->density : 1.0;
			pw = (int)lround(ww * dens);
			ph = (int)lround(wh * dens);
		}
		struct display_event ev = { .type = DISPLAY_EVENT_RESIZE, .value = 1 };
		display_screen_for(pw, ph, d->scale, &ev.x, &ev.y);
		emit(d, &ev, NULL, 0);
	} else {
		d->seamless_active = false;
		d->has_mask = false;
		seamless_host_enable(d->sdl.lib, d->window, false, NULL, NULL);
		if (d->seamless_wayland && d->sdl.RestoreWindow)
			d->sdl.RestoreWindow(d->window);
		d->sdl.SetWindowBordered(d->window, 1);
		if (d->sdl.SetWindowResizable)
			d->sdl.SetWindowResizable(d->window, 1);
		if (d->has_saved_rect) {
			resize_window(d, d->saved_w, d->saved_h);
			if (!d->seamless_wayland)
				d->sdl.SetWindowPosition(d->window, d->saved_x, d->saved_y);
		}
		show_pointer(d);
		int ww, wh, pw, ph;
		window_size(d, &ww, &wh, &pw, &ph);
		struct display_event ev = { .type = DISPLAY_EVENT_RESIZE, .value = 1 };
		screen_for_window(d, wh, pw, ph, &ev.x, &ev.y);
		emit(d, &ev, NULL, 0);
	}
	d->stale = true;
}

/* ... and done */
static void act(struct display *d, struct taken *t)
{
	if (t->seamless_active >= 0)
		set_seamless(d, t->seamless_active != 0);
	if (t->resized && set_screen_size(d, t->width, t->height))
		fit_window(d);
	uint64_t cpu = clock_ns(CLOCK_THREAD_CPUTIME_ID), t0 = clock_ns(CLOCK_MONOTONIC);
	for (unsigned k = 0; k < t->nbands && d->texture; k++) {
		const struct video_rows *b = &t->bands[k];
		SDL_Rect r = { 0, (int)b->from, (int)d->width, (int)(b->to - b->from) };
		d->sdl.UpdateTexture(d->texture, &r, d->argb + (size_t)b->from * d->width, (int)d->width * 4);
		scaled_stale(d, b->from, b->to);
		d->stale = true;
	}
	if (t->nbands)
		timed(d, DISPLAY_TIME_UPLOAD, t0, &cpu);
	if (t->launcher) {
		show_pointer(d);
		d->stale = true;
	}
	if (t->menu || t->prompt) {
		d->ctrl[0] = d->ctrl[1] = d->alt[0] = d->alt[1] = false;
		show_pointer(d);
		if (t->menu)
			set_title(d);
		if (t->menu && d->menu)
			d->menu_time = (double)clock_ns(CLOCK_MONOTONIC) * 1e-9;
		d->stale = true;
	}
	if (t->capture >= 0) {
		d->captured = t->capture;
#ifndef __HAIKU__
		/* SDL2 on Haiku dereferences a missing BGLView on software
		 * windows. Ordinary motion events still supply xrel/yrel. */
		d->sdl.SetRelativeMouseMode(t->capture);
#endif
		set_title(d);
	}
	if (t->status_bar >= 0)
		show_status_bar(d, t->status_bar);
#ifdef __APPLE__
	if (t->shortcuts >= 0)
		menubar_shortcuts(t->shortcuts);
#endif
	if (t->clipboard && d->sdl.SetClipboardText)
		d->sdl.SetClipboardText(t->clipboard);
	free(t->clipboard);
	for (unsigned k = 0; k < t->pad_request_count; k++)
		pad_request(d, &t->pad_requests[k]);
	for (unsigned k = 0; k < t->print_count && d->print_queued < PRINTS; k++)
		d->print_queue[d->print_queued++] = t->prints[k];
	if (t->print_count)
		print_next(d);
	if (t->clipboard_asked) {
#ifdef __HAIKU__
		char *copy = haiku_clipboard_text(&d->clipboard_count);
		d->clipboard_active = true;
#else
		char *text = d->sdl.GetClipboardText(), *copy = text ? strdup(text) : NULL;
		d->sdl.free(text);
#endif
		pthread_mutex_lock(&host.lock);
		free(d->in.clipboard_text);
		d->in.clipboard_text = copy;
		d->in.clipboard_answered = true;
		pthread_cond_broadcast(&host.cond);
		pthread_mutex_unlock(&host.lock);
	}
}

static void destroy_window(struct display *d);

/* The host's print dialog is over */
static void print_done(void *arg)
{
	struct display *d = arg;
	d->print_up = false;
	print_next(d);
}

/* The next printed job that's waiting gets the dialog, if none has it */
static void print_next(struct display *d)
{
	while (!d->print_up && d->print_queued) {
		const struct print_job job = d->print_queue[0];
		memmove(d->print_queue, d->print_queue + 1, --d->print_queued * sizeof d->print_queue[0]);
		d->print_up = job.pdf[0] ? printdialog_show(job.pdf, job.title, print_done, d) :
					   printdialog_notice(job.title, print_done, d);
		if (!d->print_up)
			fprintf(stderr, "printer: the %s can't be shown for %s\n", job.pdf[0] ? "print dialog" : "alert",
				job.pdf[0] ? job.pdf : job.title);
	}
}

/*
 * The menu is drawn this often while it's open (the machine, paused, sends
 * no frames); a prompt with each frame the machine sends, as the screen
 * underneath (drawn more often, it took the GPU from the 3D engine's frames
 * meanwhile), and as it answers input
 */
#define REDRAW_NS 16000000u
#define IDLE_MS 250                     /* (the window looks round at least this often) */
#define PAD_MS 8                        /* (... and with a game controller, this often) */
#define CHECK_NS 1000000000u            /* (and at its display this often) */

/* The window's thread: until the machine closes the window, or is over */
static void run(struct display *d)
{
	uint64_t drawn = 0;
	for (;;) {
		bool animated = d->menu || d->has_launcher;
		uint64_t now = clock_ns(CLOCK_MONOTONIC);
		int timeout = animated ? (drawn + REDRAW_NS > now ? (int)((drawn + REDRAW_NS - now) / 1000000u) : 0) :
				IDLE_MS;
		bool pads = false;
		for (unsigned k = 0; k < PAD_MAX; k++)
			pads |= d->pad[k].controller != NULL;
		timeout = pads && timeout > PAD_MS ? PAD_MS : timeout;
		SDL_Event e;
		uint64_t cpu = clock_ns(CLOCK_THREAD_CPUTIME_ID);
		bool got = d->sdl.WaitEventTimeout(&e, timeout) == 1;
		/*
		 * The pads are looked at (and for pads plugged in or out) here, rather
		 * than as SDL waits for events, which then polls every millisecond (a
		 * twentieth of a core) while there's one
		 */
		if (d->pads_on)
			d->sdl.GameControllerUpdate();
		cpu = clock_ns(CLOCK_THREAD_CPUTIME_ID) - cpu;  /* (waiting, but for what SDL does meanwhile) */
		atomic_store(&d->woken, false);

		struct taken t = { .nbands = 0 };
		pthread_mutex_lock(&host.lock);
		take(d, &t);
		bool done = host.done || t.close;
		pthread_mutex_unlock(&host.lock);
		if (done) {
			free(t.clipboard);
			break;
		}
		act(d, &t);
		if (t.following)                /* (a window that's never resized: the screen takes its size now) */
			rescale(d);

		uint64_t t0 = clock_ns(CLOCK_MONOTONIC), c0 = clock_ns(CLOCK_THREAD_CPUTIME_ID);
		if (signalled) {
			struct display_event quit = { .type = DISPLAY_EVENT_QUIT };
			signalled = 0;
			emit(d, &quit, NULL, 0);
		}
		if (got)
			handle(d, &e);
		while (d->sdl.PollEvent(&e))
			handle(d, &e);
		if (d->chooser)
			insert_chosen(d);
		if (d->browser && !d->menu && !d->has_launcher) {       /* (what it was for is gone) */
			browser_free(d->browser);
			d->browser = NULL;
			d->stale = true;
		}
		if (d->browser)
			browse_chosen(d);
#ifdef __HAIKU__
		if (d->clipboard_active && !d->menu && t0 >= d->clipboard_check_ns &&
		    (d->sdl.GetWindowFlags(d->window) & SDL_WINDOW_INPUT_FOCUS)) {
			d->clipboard_check_ns = t0 + 250000000u;
			unsigned count = haiku_clipboard_count();
			if (count != d->clipboard_count) {
				d->clipboard_count = count;
				struct display_event changed = { .type = DISPLAY_EVENT_CLIPBOARD };
				emit(d, &changed, NULL, 0);
			}
		}
#endif
		/* (the display the window is on and its density: when they may have changed, and every second) */
		if ((d->recheck || t0 - d->checked_ns >= CHECK_NS) && check_display(d))
			rescale(d);
		if (d->seamless_active) {
			bool inside = seamless_host_pointer_inside();
			if (inside != d->mac_inside) {
				d->mac_inside = inside;
				show_pointer(d);
				d->stale = true;
			}
		}
		flush(d);
		d->times.cpu_ns[DISPLAY_TIME_EVENTS] += cpu;
		timed(d, DISPLAY_TIME_EVENTS, t0, &c0);

		now = clock_ns(CLOCK_MONOTONIC);
		if (((d->menu || d->has_launcher) && now - drawn >= REDRAW_NS - 1000000u) || (d->prompt && t.frame))
			d->stale = true;
		if (d->stale) {
			draw(d);
			drawn = now;
			if (t.ended_ns) {
				uint64_t latency = clock_ns(CLOCK_MONOTONIC) - t.ended_ns;
				d->times.latency_ns += latency;
				d->times.latency_max_ns = latency > d->times.latency_max_ns ? latency : d->times.latency_max_ns;
			}
		}
		if (d->choice != UI_NONE) {
			chosen(d, d->choice);
			d->choice = UI_NONE;
			flush(d);
		}
	}
	pthread_mutex_lock(&host.lock);
	host.d = NULL;
	host.closed = true;
	pthread_cond_broadcast(&host.cond);
	pthread_mutex_unlock(&host.lock);
	destroy_window(d);
}

/* ---- the window's thread: opening and closing ---------------------------------------- */

static struct display *open_window(const char *title, unsigned width, unsigned height, bool integer, unsigned scale)
{
	struct display *d = calloc(1, sizeof *d);
	if (!d)
		return NULL;
	d->kq = -1;
	if (!load_sdl(&d->sdl)) {
		snprintf(failure, sizeof failure, "SDL2 isn't there");
		goto fail;
	}
	/* sdl2-compat (SDL2 on SDL3) makes a window's units pixels on Wayland, unless told
	 * the program handles high-density displays itself, as this one does */
	if (!getenv(SDL_HINT_WAYLAND_SCALE_TO_DISPLAY))
		d->sdl.SetHintWithPriority(SDL_HINT_WAYLAND_SCALE_TO_DISPLAY, "0", SDL_HINT_OVERRIDE);
	/* the window's class on X11 and app ID on Wayland, as art/blue.desktop has them (SDL 2 reads them
	 * from the environment, SDL 3 from a hint), and the name sound servers and the like show */
	setenv("SDL_VIDEO_X11_WMCLASS", "blue", 0);
	setenv("SDL_VIDEO_WAYLAND_WMCLASS", "blue", 0);
	d->sdl.SetHintWithPriority("SDL_APP_ID", "blue", SDL_HINT_NORMAL);
	d->sdl.SetHintWithPriority("SDL_APP_NAME", "Blue", SDL_HINT_NORMAL);
	/* SDL otherwise keeps the host display awake even in the launcher. */
	d->sdl.SetHintWithPriority("SDL_VIDEO_ALLOW_SCREENSAVER", "1", SDL_HINT_NORMAL);
#ifdef __HAIKU__
	/* SDL's GL renderer and accelerated framebuffer both use Mesa's
	 * software rasterizer on Haiku. Blit directly to the window instead. */
	d->sdl.SetHintWithPriority("SDL_RENDER_DRIVER", "software", SDL_HINT_NORMAL);
	d->sdl.SetHintWithPriority("SDL_FRAMEBUFFER_ACCELERATION", "0", SDL_HINT_NORMAL);
#endif
	catch_signals(true);
	if (d->sdl.Init(SDL_INIT_VIDEO) != 0) {
		snprintf(failure, sizeof failure, "%s", d->sdl.GetError());
		catch_signals(false);
		goto fail;
	}
	/* game controllers, A the bottom button whatever its label (each there sends SDL_CONTROLLERDEVICEADDED) */
	struct sdl *s = &d->sdl;
	if (s->InitSubSystem && s->GameControllerOpen && s->GameControllerClose && s->GameControllerName &&
	    s->GameControllerGetJoystick && s->JoystickInstanceID && s->JoystickGetDeviceInstanceID && s->NumJoysticks &&
	    s->GameControllerUpdate) {
		s->SetHintWithPriority(SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS, "0", SDL_HINT_OVERRIDE);
		/* (see run(): else SDL's wait for events polls every millisecond while there's a pad) */
		s->SetHintWithPriority(SDL_HINT_AUTO_UPDATE_JOYSTICKS, "0", SDL_HINT_OVERRIDE);
		d->pads_on = s->InitSubSystem(SDL_INIT_GAMECONTROLLER) == 0;
		if (!d->pads_on)
			fprintf(stderr, "display: no game controllers (%s)\n", s->GetError());
	}
#ifdef __APPLE__
	menubar_install();
#endif
	d->integer = integer;
	d->scale_chosen = scale <= DISPLAY_SCALE_OWN ? scale : DISPLAY_SCALE_AUTO;
	d->display = -1;
	SDL_version v = { 0, 0, 0 };
	d->sdl.GetVersion(&v);
	d->compat = v.major == 2 && v.patch >= 50;      /* (sdl2-compat's versions: 2.x.50 and on) */
	d->precise_wheel = v.major > 2 || v.minor > 0 || v.patch >= 18;
	/* (Wayland needs an 8-bit alpha channel in the EGL backbuffer so seamless mode can cut out the desktop) */
	const char *vdrv = d->sdl.GetCurrentVideoDriver ? d->sdl.GetCurrentVideoDriver() : NULL;
	if (vdrv && strcmp(vdrv, "wayland") == 0 && d->sdl.GL_SetAttribute)
		d->sdl.GL_SetAttribute(3 /* SDL_GL_ALPHA_SIZE */, 8);
	/* (on high-density displays, drawn at their full resolution rather than scaled up by the system;
	 * shown once it's the screen's size at the scale. With no window system, as on Blue's bootable images, the
	 * window is the whole screen from the start: SDL's KMS/DRM would otherwise set the display mode nearest
	 * the window's size) */
	uint32_t window_flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI | SDL_WINDOW_HIDDEN;
	int window_w = (int)width, window_h = (int)height;
	d->whole_screen = vdrv && strcasecmp(vdrv, "kmsdrm") == 0;      /* (SDL 2's "KMSDRM", SDL 3's "kmsdrm") */
	if (d->whole_screen) {
		/* (and its size, which SDL's KMS/DRM sizes its buffers by before it's fullscreen) */
		SDL_Rect b;
		if (d->sdl.GetDisplayBounds(0, &b) == 0 && b.w > 0 && b.h > 0) {
			window_w = b.w;
			window_h = b.h;
		}
		window_flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
		d->fullscreen = true;
		printf("display: no window system: the window is the whole screen, %dx%d\n", window_w, window_h);
	}
	d->window = d->sdl.CreateWindow(title, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, window_w, window_h,
					window_flags);
	if (d->window) {
		set_icon(d);
		d->renderer = d->sdl.CreateRenderer(d->window, -1, 0);
	}
	if (!d->renderer || !set_screen_size(d, width, height)) {
		snprintf(failure, sizeof failure, "%s", d->sdl.GetError());
		destroy_window(d);
		return NULL;
	}
	d->seamless_supported = seamless_host_available(d->sdl.lib, d->window);
	d->seamless_wayland = seamless_host_is_wayland(d->sdl.lib, d->window);
	if (d->sdl.SetHintWithPriority)
		d->sdl.SetHintWithPriority("SDL_MOUSE_FOCUS_CLICKTHROUGH", "1", SDL_HINT_OVERRIDE);
	SDL_RendererInfo info;
	if (d->sdl.GetRendererInfo(d->renderer, &info) == 0) {
		/* (in software, drawing the screen at several times its size each frame costs too much) */
		d->prescale = (info.flags & SDL_RENDERER_TARGETTEXTURE) && !(info.flags & SDL_RENDERER_SOFTWARE);
		d->max_texture = info.max_texture_width < info.max_texture_height ? info.max_texture_width
										  : info.max_texture_height;
	}
	d->invert_mode = -1;
	if (d->sdl.ComposeCustomBlendMode)      /* (the screen made white where the source is, kept where it's black) */
		d->invert_mode = d->sdl.ComposeCustomBlendMode(SDL_BLENDFACTOR_ONE_MINUS_DST_COLOR,
			SDL_BLENDFACTOR_ONE_MINUS_SRC_COLOR, SDL_BLENDOPERATION_ADD, SDL_BLENDFACTOR_ZERO,
			SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_ADD);
	check_display(d);
	fit_window(d);
	if (d->display >= 0)
		d->sdl.SetWindowPosition(d->window, SDL_WINDOWPOS_CENTERED_DISPLAY(d->display),
					 SDL_WINDOWPOS_CENTERED_DISPLAY(d->display));
	d->sdl.ShowWindow(d->window);
	d->sdl.ShowCursor(0);           /* Mac OS draws its own */
	d->pointer_inside = true;
	d->ui = open_menu(d);
	d->in.capture = d->in.status_bar = d->in.follows = d->in.shortcuts = d->in.seamless_active = d->in.seamless_sent = -1;
	d->stale = true;
#ifdef __APPLE__
	struct kevent e;
	EV_SET(&e, 1, EVFILT_USER, EV_ADD | EV_CLEAR, 0, 0, NULL);
	d->kq = kqueue();
	if (d->kq >= 0 && kevent(d->kq, &e, 1, NULL, 0, NULL) != 0) {
		close(d->kq);
		d->kq = -1;
	}
#endif
	return d;
fail:
	if (d->sdl.lib)
		dlclose(d->sdl.lib);
	free(d);
	return NULL;
}

/* (the machine is done with it, or waits in display_close()) */
static void destroy_window(struct display *d)
{
	if (d->chooser)
		chooser_close(d->chooser);
	browser_free(d->browser);
	for (unsigned k = 0; k < d->count; k++)
		free(d->queue[(d->head + k) % QUEUE].path);
	for (unsigned k = 0; k < d->nout; k++)
		free(d->out[k].path);
	free(d->in.clipboard);
	free(d->in.clipboard_text);
	if (d->kq >= 0)
		close(d->kq);
	for (unsigned k = 0; k < PAD_MAX; k++) {
		if (d->pad[k].controller)
			d->sdl.GameControllerClose(d->pad[k].controller);
		if (d->virtual_pad[k].joystick)
			d->sdl.JoystickClose(d->virtual_pad[k].joystick);
	}
	ui_close(d->ui);
	if (d->seamless_active)
		seamless_host_enable(d->sdl.lib, d->window, false, NULL, NULL);
	seamless_host_shutdown();
#ifdef __HAIKU__
	if (d->backbuffer)
		d->sdl.DestroyTexture(d->backbuffer);
#endif
	if (d->cursor_color)
		d->sdl.DestroyTexture(d->cursor_color);
	if (d->cursor_invert)
		d->sdl.DestroyTexture(d->cursor_invert);
	if (d->scaled)
		d->sdl.DestroyTexture(d->scaled);
	if (d->texture)
		d->sdl.DestroyTexture(d->texture);
	if (d->renderer)
		d->sdl.DestroyRenderer(d->renderer);
	if (d->window)
		d->sdl.DestroyWindow(d->window);
	d->sdl.Quit();
	catch_signals(false);
	dlclose(d->sdl.lib);
	free(d->argb);
	free(d->frame_mask);
	free(d->frame.pixels);
	free(d->frame.changed);
	free(d);
}

/* ---- the machine's thread ---------------------------------------------------------- */

struct body {
	int (*fn)(void *);
	void *arg;
	int ret;
};

static void *machine(void *p)
{
	struct body *b = p;
	b->ret = b->fn(b->arg);
	pthread_mutex_lock(&host.lock);
	host.done = true;
	if (host.d)
		wake(host.d);
	pthread_cond_broadcast(&host.cond);
	pthread_mutex_unlock(&host.lock);
	return NULL;
}

/* (as much stack as the main thread has: at least 8 MB) */
static size_t stack_size(void)
{
	struct rlimit r;
	size_t size = 8u << 20;
	if (getrlimit(RLIMIT_STACK, &r) == 0 && r.rlim_cur != RLIM_INFINITY && r.rlim_cur > size)
		size = r.rlim_cur < (256u << 20) ? (size_t)r.rlim_cur : 256u << 20;
	return size;
}

int display_main(int (*fn)(void *), void *arg)
{
	struct body b = { fn, arg, 0 };
	pthread_condattr_t ca;
	pthread_condattr_init(&ca);
#ifndef __APPLE__
	pthread_condattr_setclock(&ca, CLOCK_MONOTONIC);
#endif
	pthread_cond_init(&host.cond, &ca);
	pthread_condattr_destroy(&ca);
	pthread_attr_t attr;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, stack_size());
	pthread_t thread;
	host.running = true;
	if (pthread_create(&thread, &attr, machine, &b) != 0) {
		host.running = false;
		pthread_attr_destroy(&attr);
		return fn(arg);         /* (without a window) */
	}
	pthread_attr_destroy(&attr);
	pthread_mutex_lock(&host.lock);
	while (!host.done) {
		if (!host.opening) {
			pthread_cond_wait(&host.cond, &host.lock);
			continue;
		}
		host.opening = false;
		const char *title = host.title;
		unsigned width = host.width, height = host.height;
		bool integer = host.integer;
		unsigned scale = host.scale;
		pthread_mutex_unlock(&host.lock);
		struct display *d = open_window(title, width, height, integer, scale);
		pthread_mutex_lock(&host.lock);
		host.d = d;
		host.closed = false;
		host.opened = true;
		pthread_cond_broadcast(&host.cond);
		pthread_mutex_unlock(&host.lock);
		if (d)
			run(d);
		pthread_mutex_lock(&host.lock);
	}
	host.running = false;
	pthread_mutex_unlock(&host.lock);
	pthread_join(thread, NULL);
	return b.ret;
}

struct display *display_open(const char *title, unsigned width, unsigned height, bool integer, unsigned scale)
{
	pthread_mutex_lock(&host.lock);
	if (!host.running) {
		pthread_mutex_unlock(&host.lock);
		snprintf(failure, sizeof failure, "no thread runs the window");
		return NULL;
	}
	host.title = title;
	host.width = width;
	host.height = height;
	host.integer = integer;
	host.scale = scale;
	host.opened = false;
	host.opening = true;
	pthread_cond_broadcast(&host.cond);
	while (!host.opened)
		pthread_cond_wait(&host.cond, &host.lock);
	struct display *d = host.d;
	pthread_mutex_unlock(&host.lock);
	return d;
}

void display_swap_option_command(struct display *d, bool on)
{
	atomic_store(&d->swap_option_command, on);
}

void display_iso_keyboard(struct display *d, bool on)
{
	atomic_store(&d->iso_keyboard, on);
}

bool display_key_held(struct display *d, uint8_t adb_code)
{
	return d && adb_code < 0x80 && (atomic_load(&d->held[adb_code >> 3]) >> (adb_code & 7) & 1);
}

void display_close(struct display *d)
{
	if (!d)
		return;
	pthread_mutex_lock(&host.lock);
	if (host.d == d) {
		d->in.close = true;
		wake(d);
		while (!host.closed)
			pthread_cond_wait(&host.cond, &host.lock);
	}
	pthread_mutex_unlock(&host.lock);
}

struct display_frame *display_frame_begin(struct display *d, unsigned width, unsigned height, unsigned bpp,
					  size_t row_bytes)
{
	pthread_mutex_lock(&host.lock);
	struct display_frame *f = &d->frame;
	f->kept = width == d->frame_w && height == d->frame_h && bpp == d->frame_bpp && row_bytes == d->frame_rb;
	if (!f->kept) {
		if (row_bytes * height > d->frame_bytes) {
			uint8_t *p = realloc(f->pixels, row_bytes * height);
			if (!p)
				goto fail;
			f->pixels = p;
			d->frame_bytes = row_bytes * height;
		}
		if (height > d->frame_rows) {
			uint8_t *p = realloc(f->changed, height);
			if (!p)
				goto fail;
			f->changed = p;
			d->frame_rows = height;
		}
		memset(f->changed, 0, height);
		d->frame_w = width;
		d->frame_h = height;
		d->frame_bpp = bpp;
		d->frame_rb = row_bytes;
	}
	return f;
fail:
	d->frame_w = d->frame_h = 0;
	pthread_mutex_unlock(&host.lock);
	return NULL;
}

void display_frame_mask(struct display *d, const uint64_t *mask, size_t row_words,
			const struct seamless_rect *rects, unsigned nrects, uint64_t generation, bool accept_all)
{
	if (!mask || !d->frame_h || !row_words) {
		d->frame_masked = false;
		return;
	}
	size_t total = row_words * d->frame_h;
	if (total > d->frame_mask_cap) {
		uint64_t *p = malloc(total * sizeof *p);
		if (!p) {
			d->frame_masked = false;
			return;
		}
		free(d->frame_mask);
		d->frame_mask = p;
		d->frame_mask_cap = total;
	}
	memcpy(d->frame_mask, mask, total * sizeof *mask);
	d->frame_mask_words = row_words;
	d->frame_masked = true;
	d->frame_accept_all = accept_all;
	if (nrects > SEAMLESS_MAX_RECTS)
		nrects = SEAMLESS_MAX_RECTS;
	if (generation != d->frame_rects_gen) {
		if (nrects)
			memcpy(d->frame_rects, rects, nrects * sizeof *rects);
		d->frame_nrects = nrects;
		d->frame_rects_gen = generation;
	}
}

void display_frame_end(struct display *d)
{
	d->frame_ended = true;
	d->frame_end_ns = clock_ns(CLOCK_MONOTONIC);
	pthread_mutex_unlock(&host.lock);
	wake(d);
}

void display_cursor(struct display *d, const struct display_cursor *c)
{
	struct display_cursor none = { .visible = false };
	if (!c || c->width > DISPLAY_CURSOR_MAX || c->height > DISPLAY_CURSOR_MAX)
		c = &none;
	pthread_mutex_lock(&host.lock);
	struct handed *in = &d->in;
	if (c->visible != in->cursor.visible || c->x != in->cursor.x || c->y != in->cursor.y ||
	    c->image != in->cursor.image) {
		if (c->image != in->cursor.image && c->pixels)
			memcpy(in->cursor_pixels, c->pixels, c->width * c->height * sizeof *c->pixels);
		in->cursor = *c;
		in->cursor.pixels = in->cursor_pixels;
		in->cursor_changed = true;
	}
	pthread_mutex_unlock(&host.lock);
}

bool display_wait(struct display *d, uint64_t ns)
{
	pthread_mutex_lock(&host.lock);
	if (!d->count && ns)
		input_wait(d, ns);
	bool any = d->count != 0;
	pthread_mutex_unlock(&host.lock);
	return any;
}

void display_capture_mouse(struct display *d, bool on)
{
	pthread_mutex_lock(&host.lock);
	d->in.capture = on;
	pthread_mutex_unlock(&host.lock);
	wake(d);
}

void display_menu(struct display *d, bool open)
{
	pthread_mutex_lock(&host.lock);
	d->in.menu = open;
	d->in.menu_changed = true;
	pthread_mutex_unlock(&host.lock);
	wake(d);
}

void display_menu_state(struct display *d, enum ui_mouse mouse, const char *status, unsigned throttle_mhz)
{
	pthread_mutex_lock(&host.lock);
	d->in.mouse = mouse;
	d->in.throttle_mhz = throttle_mhz;
	snprintf(d->in.status, sizeof d->in.status, "%s", status ? status : "");
	d->in.info_changed = true;
	pthread_mutex_unlock(&host.lock);
}

void display_tools_state(struct display *d, bool shown, const char *why_not)
{
	pthread_mutex_lock(&host.lock);
	d->in.tools = shown;
	snprintf(d->in.tools_why_not, sizeof d->in.tools_why_not, "%s", why_not ? why_not : "");
	d->in.info_changed = true;
	pthread_mutex_unlock(&host.lock);
}

void display_drives_state(struct display *d, const struct ui_drives *drives)
{
	pthread_mutex_lock(&host.lock);
	d->in.has_drives = drives != NULL;
	if (drives)
		d->in.drives = *drives;
	d->in.info_changed = true;
	pthread_mutex_unlock(&host.lock);
}

void display_pads_state(struct display *d, const struct ui_pads *pads)
{
	pthread_mutex_lock(&host.lock);
	if (d->in.has_pads != d->pads_on || memcmp(&d->in.pads, pads, sizeof d->in.pads) != 0) {
		d->in.has_pads = d->pads_on;
		d->in.pads = *pads;
		d->in.info_changed = true;
	}
	pthread_mutex_unlock(&host.lock);
}

void display_mic_state(struct display *d, const char *status, bool on)
{
	pthread_mutex_lock(&host.lock);
	if (strcmp(d->in.mic, status ? status : "") != 0 || d->in.mic_on != on) {
		snprintf(d->in.mic, sizeof d->in.mic, "%s", status ? status : "");
		d->in.mic_on = on;
		d->in.info_changed = true;
	}
	pthread_mutex_unlock(&host.lock);
}

void display_right_click_state(struct display *d, bool on)
{
	pthread_mutex_lock(&host.lock);
	if (!d->in.has_right_click || d->in.right_click != on) {
		d->in.has_right_click = true;
		d->in.right_click = on;
		d->in.info_changed = true;
	}
	pthread_mutex_unlock(&host.lock);
}

void display_usb_state(struct display *d, const struct ui_usb *usb)
{
	pthread_mutex_lock(&host.lock);
	if (d->in.has_usb != (usb != NULL) || (usb && memcmp(&d->in.usb, usb, sizeof *usb) != 0)) {
		d->in.has_usb = usb != NULL;
		if (usb)
			d->in.usb = *usb;
		d->in.info_changed = true;
	}
	pthread_mutex_unlock(&host.lock);
}

bool display_has_menu(const struct display *d)
{
	return d && d->ui;
}

void display_settings_state(struct display *d, const struct ui_launcher *settings)
{
	pthread_mutex_lock(&host.lock);
	d->in.has_settings = settings != NULL;
	if (settings)
		d->in.settings = *settings;
	d->in.info_changed = true;
	pthread_mutex_unlock(&host.lock);
}

void display_launcher_state(struct display *d, const struct ui_launcher *launcher)
{
	pthread_mutex_lock(&host.lock);
	d->in.has_launcher = launcher != NULL;
	if (launcher)
		d->in.launcher = *launcher;
	d->in.launcher_changed = true;
	pthread_mutex_unlock(&host.lock);
	wake(d);
}

void display_modem_state(struct display *d, const char *text, bool call)
{
	pthread_mutex_lock(&host.lock);
	char t[sizeof d->in.modem];
	snprintf(t, sizeof t, "%s", text ? text : "");
	if (strcmp(t, d->in.modem) != 0 || call != d->in.modem_call) {
		memcpy(d->in.modem, t, sizeof t);
		d->in.modem_call = call;
		d->in.info_changed = true;
	}
	pthread_mutex_unlock(&host.lock);
}

bool display_print(struct display *d, const char *pdf, const char *title)
{
	if (!d || !printdialog_available())
		return false;
	bool queued = false;
	pthread_mutex_lock(&host.lock);
	struct handed *in = &d->in;
	if (in->print_count < PRINTS) {
		struct print_job *job = &in->prints[in->print_count++];
		snprintf(job->pdf, sizeof job->pdf, "%s", pdf);
		snprintf(job->title, sizeof job->title, "%s", title ? title : "");
		queued = true;
	}
	pthread_mutex_unlock(&host.lock);
	if (queued)
		wake(d);
	return queued;
}

bool display_notice(struct display *d, const char *text)
{
	if (!d || !printdialog_available())
		return false;
	bool queued = false;
	pthread_mutex_lock(&host.lock);
	struct handed *in = &d->in;
	if (in->print_count < PRINTS) {
		struct print_job *job = &in->prints[in->print_count++];
		job->pdf[0] = '\0';
		snprintf(job->title, sizeof job->title, "%s", text);
		queued = true;
	}
	pthread_mutex_unlock(&host.lock);
	if (queued)
		wake(d);
	return queued;
}

bool display_pad_virtual(struct display *d, enum display_pad_op op, unsigned n, unsigned which, int value)
{
	const struct sdl *s = &d->sdl;
	if (!d->pads_on || !s->JoystickAttachVirtual || !s->JoystickDetachVirtual || !s->JoystickSetVirtualAxis ||
	    !s->JoystickSetVirtualButton || !s->JoystickOpen || !s->JoystickClose)
		return false;
	pthread_mutex_lock(&host.lock);
	struct handed *in = &d->in;
	if (in->pad_request_count < sizeof in->pad_requests / sizeof in->pad_requests[0])
		in->pad_requests[in->pad_request_count++] = (struct display_pad_request){ op, n, which, value };
	pthread_mutex_unlock(&host.lock);
	wake(d);
	return true;
}

bool display_prompt(struct display *d, const char *text, const char *yes, const char *no)
{
	if (!d || (text && !d->ui))
		return false;
	pthread_mutex_lock(&host.lock);
	struct handed *in = &d->in;
	in->prompt = text != NULL;
	in->prompt_id++;
	snprintf(in->prompt_text, sizeof in->prompt_text, "%s", text ? text : "");
	snprintf(in->prompt_yes, sizeof in->prompt_yes, "%s", yes ? yes : "");
	snprintf(in->prompt_no, sizeof in->prompt_no, "%s", no ? no : "");
	in->prompt_alt[0] = '\0';
	in->prompt_changed = true;
	pthread_mutex_unlock(&host.lock);
	wake(d);
	return true;
}

void display_prompt_alt(struct display *d, const char *label)
{
	if (!d)
		return;
	pthread_mutex_lock(&host.lock);
	bool shown = d->in.prompt;
	if (shown) {
		snprintf(d->in.prompt_alt, sizeof d->in.prompt_alt, "%s", label ? label : "");
		d->in.prompt_changed = true;
	}
	pthread_mutex_unlock(&host.lock);
	if (shown)
		wake(d);
}

void display_follow(struct display *d, bool on)
{
	pthread_mutex_lock(&host.lock);
	d->in.follows = on;
	pthread_mutex_unlock(&host.lock);
}

void display_shortcuts(struct display *d, bool host_keys)
{
	pthread_mutex_lock(&host.lock);
	d->in.shortcuts = host_keys;
	pthread_mutex_unlock(&host.lock);
	wake(d);
}

void display_seamless_state(struct display *d, bool wanted, bool active, bool show_desktop, const char *why_not)
{
	if (!d)
		return;
	pthread_mutex_lock(&host.lock);
	struct handed *in = &d->in;
	const char *why = why_not ? why_not : "";
	bool wake_needed = false;
	if (in->seamless_wanted != wanted || in->seamless_show_desktop != show_desktop ||
	    strcmp(in->seamless_why_not, why) != 0) {
		in->seamless_wanted = wanted;
		in->seamless_show_desktop = show_desktop;
		snprintf(in->seamless_why_not, sizeof in->seamless_why_not, "%s", why);
		in->info_changed = true;
	}
	if (in->seamless_sent != (int)active) {
		in->seamless_sent = active ? 1 : 0;
		in->seamless_active = active ? 1 : 0;
		wake_needed = true;
	}
	pthread_mutex_unlock(&host.lock);
	if (wake_needed)
		wake(d);
}

bool display_seamless_supported(const struct display *d)
{
	return d && d->seamless_supported;
}

void display_status_bar(struct display *d, bool on)
{
	pthread_mutex_lock(&host.lock);
	d->in.status_bar = on;
	pthread_mutex_unlock(&host.lock);
	wake(d);
}

void display_status(struct display *d, const struct ui_status *s)
{
	pthread_mutex_lock(&host.lock);
	/* (copied whole, padding too, so that comparing them whole works: the caller clears it) */
	if (memcmp(&d->in.bar, s, sizeof d->in.bar) != 0) {
		memcpy(&d->in.bar, s, sizeof d->in.bar);
		d->in.bar_changed = true;
	}
	pthread_mutex_unlock(&host.lock);
}

char *display_clipboard(struct display *d)
{
	if (!d->sdl.GetClipboardText || !d->sdl.free)
		return NULL;
	pthread_mutex_lock(&host.lock);
	d->in.clipboard_asked = true;
	d->in.clipboard_answered = false;
	pthread_mutex_unlock(&host.lock);
	wake(d);
	pthread_mutex_lock(&host.lock);
	while (!d->in.clipboard_answered && !host.closed)
		pthread_cond_wait(&host.cond, &host.lock);
	char *text = d->in.clipboard_text;
	d->in.clipboard_text = NULL;
	d->in.clipboard_answered = false;
	pthread_mutex_unlock(&host.lock);
	return text;
}

void display_set_clipboard(struct display *d, const char *text)
{
	char *copy = strdup(text);
	pthread_mutex_lock(&host.lock);
	free(d->in.clipboard);
	d->in.clipboard = copy;
	pthread_mutex_unlock(&host.lock);
	wake(d);
}

bool display_poll(struct display *d, struct display_event *ev)
{
	pthread_mutex_lock(&host.lock);
	for (;;) {
		if (!d->count) {
			pthread_mutex_unlock(&host.lock);
			return false;
		}
		struct queued q = d->queue[d->head];
		d->head = (d->head + 1) % QUEUE;
		d->count--;
		/* (an answer to a prompt that has gone since) */
		if (q.ev.type == DISPLAY_EVENT_MENU_ACTION && q.prompt && q.prompt != d->in.prompt_id)
			continue;
		pthread_mutex_unlock(&host.lock);
		*ev = q.ev;
		if (q.path) {
			snprintf(d->drop, sizeof d->drop, "%s", q.path);
			free(q.path);
			ev->path = d->drop;
		}
		return true;
	}
}

uint8_t display_hid_to_adb(unsigned usage)
{
	/* USB HID keyboard usages 4..103 */
	static const uint8_t main_keys[100] = {
		[4] = 0x00, [5] = 0x0B, [6] = 0x08, [7] = 0x02, [8] = 0x0E, [9] = 0x03,         /* a-f */
		[10] = 0x05, [11] = 0x04, [12] = 0x22, [13] = 0x26, [14] = 0x28, [15] = 0x25,   /* g-l */
		[16] = 0x2E, [17] = 0x2D, [18] = 0x1F, [19] = 0x23, [20] = 0x0C, [21] = 0x0F,   /* m-r */
		[22] = 0x01, [23] = 0x11, [24] = 0x20, [25] = 0x09, [26] = 0x0D, [27] = 0x07,   /* s-x */
		[28] = 0x10, [29] = 0x06,                                                       /* y z */
		[30] = 0x12, [31] = 0x13, [32] = 0x14, [33] = 0x15, [34] = 0x17,                /* 1-5 */
		[35] = 0x16, [36] = 0x1A, [37] = 0x1C, [38] = 0x19, [39] = 0x1D,                /* 6-0 */
		[40] = 0x24, [41] = 0x35, [42] = 0x33, [43] = 0x30, [44] = 0x31,  /* return esc bksp tab space */
		[45] = 0x1B, [46] = 0x18, [47] = 0x21, [48] = 0x1E, [49] = 0x2A,  /* - = [ ] \ */
		[50] = 0x2A, [51] = 0x29, [52] = 0x27, [53] = 0x32, [54] = 0x2B,  /* # ; ' ` , */
		[55] = 0x2F, [56] = 0x2C, [57] = 0x39,                            /* . / caps */
		[58] = 0x7A, [59] = 0x78, [60] = 0x63, [61] = 0x76, [62] = 0x60,  /* F1-F5 */
		[63] = 0x61, [64] = 0x62, [65] = 0x64, [66] = 0x65, [67] = 0x6D,  /* F6-F10 */
		[68] = 0x67, [69] = 0x6F, [70] = 0x69, [71] = 0x6B, [72] = 0x71,  /* F11 F12 F13-F15 */
		[73] = 0x72, [74] = 0x73, [75] = 0x74, [76] = 0x75, [77] = 0x77,  /* help home pgup del end */
		[78] = 0x79, [79] = 0x3C, [80] = 0x3B, [81] = 0x3D, [82] = 0x3E,  /* pgdn right left down up */
		[83] = 0x47, [84] = 0x4B, [85] = 0x43, [86] = 0x4E, [87] = 0x45,  /* clear / * - + */
		[88] = 0x4C, [89] = 0x53, [90] = 0x54, [91] = 0x55, [92] = 0x56,  /* enter 1-4 */
		[93] = 0x57, [94] = 0x58, [95] = 0x59, [96] = 0x5B, [97] = 0x5C,  /* 5-9 */
		[98] = 0x52, [99] = 0x41,                                         /* 0 . */
	};
	if (usage >= 4 && usage < 100)
		return main_keys[usage];
	switch (usage) {
	case 100: return 0x0A;          /* ISO key next to left shift */
	case 103: return 0x51;          /* keypad = */
	case 127: case 262: return ADB_KEY_MUTE;        /* (262: SDL's for the consumer page's mute) */
	case 128: return ADB_KEY_VOLUME_UP;
	case 129: return ADB_KEY_VOLUME_DOWN;
	case 224: return 0x36;          /* control */
	case 225: return 0x38;          /* shift */
	case 226: return 0x3A;          /* alt -> option */
	case 227: case 231: return 0x37;        /* GUI (the Mac command key) -> command */
	/* Extended Keyboard raw codes: the guest's KMAP maps these to 0x3C-0x3E (arrows on the bus). */
	case 228: return 0x7D;          /* right control */
	case 229: return 0x7B;          /* right shift */
	case 230: return 0x7C;          /* right option */
	default: return 0xFF;
	}
}
