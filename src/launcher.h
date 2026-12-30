/*
 * The launcher: the machine to start, chosen in a window of its own before
 * there's a Mac (Blue.app or the AppImage opened from the desktop, or `blue
 * launch`), and kept in the settings file as `blue boot --save` keeps it
 * (settings.h). The window (ui.h's ui_launcher, drawn by ui.cpp) shows the
 * drives, floppies and shared folder, the memory, the window's scale, the
 * network, sound and the rest, the files (a ROM file, NVRAM, the modem's
 * phone book), the devices (the ports forwarded to the Mac, the port the modem
 * answers on, the host's USB devices it connects) and the machines there are,
 * and says what the Mac would start up
 * from. What's done in it (an image chosen in the file browser, or dropped on
 * the window; a name typed; a switch; Start) is made into the machine here, and
 * kept in the file each time. It runs on the thread display_main() gives the body,
 * with the window open.
 */
#ifndef BLUE_LAUNCHER_H
#define BLUE_LAUNCHER_H

#include <stdbool.h>
#include <stddef.h>

#include "display.h"
#include "settings.h"
#include "ui.h"
#include "usbhost.h"

/* A device of the host's USB & Serial lists, as a source of them says */
struct launcher_usb {
	struct usbhost_info info;
	bool connected;                 /* it's on one of the Mac's ports now (a run's) */
};

/*
 * Lists the host's USB devices (up to `max`; how many): the source the launcher is given
 * (launcher_usb_source()), or its own, which has libusb listed them. Without any, `why` says why there are none.
 */
typedef unsigned (*launcher_usb_list)(void *arg, struct launcher_usb *out, unsigned max, char *why, size_t why_size);
typedef bool (*launcher_check)(const struct settings_machine *, char *, size_t, unsigned *early_version, void *arg);

struct launcher {
	struct settings *file;          /* the settings file's: its machine is the one chosen */
	bool owned;                     /* ... made here (launcher_free() frees it) */
	char path[SETTINGS_PATH];       /* where it's kept ("": nowhere) */
	char nvram[SETTINGS_PATH];      /* where the Mac's NVRAM goes, when it's kept ("": nowhere to put it) */
	char disks[SETTINGS_PATH];      /* where new disk images go, if no place is chosen for one ("": nowhere) */
	char problem[400];              /* why the settings couldn't be kept, or "" */
	/*
	 * Whether the Mac can start from the machine's drives: true, with what it
	 * starts up from, or false, with why not (it opens the images, and
	 * needn't be quick: it's asked again only when the drives change)
	 */
	launcher_check check;
	unsigned early_version, running_version; /* staged startup disk and current guest, zero outside Old World Mode */
	void *arg;
	bool check_due;
	bool missing;                   /* an image of the machine's isn't there (as the last check found) */
	bool can_start;
	char status[400];
	/* in a run (launcher_attach()): */
	const struct settings_machine *running; /* what it was started with (NULL: the launcher before a run) */
	bool session;                   /* ... started with options: what's chosen isn't the saved machine's */
	bool armed;                     /* ... it's to be applied when Mac OS has shut down */
	char news[400];                 /* what the last thing done said ("": nothing) */
	/* the host's USB devices, as USB & Serial last listed them (UI_LAUNCH_USB_REFRESH) */
	launcher_usb_list usb_list;     /* ... from this source (NULL: the launcher's own) */
	void *usb_arg;
	struct usbhost *usb_own;        /* ... the launcher's own libusb, once it's wanted */
	struct launcher_usb usb[UI_LAUNCH_USBS];
	unsigned usbs;
	char usb_why[240];
	/* the host's serial devices, as USB & Serial last listed them (with the USB devices) */
	unsigned serials;
	char serial_name[UI_LAUNCH_SERIALS][UI_LAUNCH_SERIAL_PATH];
	/* whether libslirp can be loaded, once looked for */
	bool net_looked, net_ok;
	char net_why[240];
};

/*
 * Where USB & Serial gets the host's USB devices: `list`, called when the page is shown or asked to refresh
 * (a run, which has libusb already, says which are on the Mac's ports too). The default, before a Mac, is
 * the launcher's own libusb.
 */
void launcher_usb_source(struct launcher *l, launcher_usb_list list, void *arg);

/*
 * Reads the settings file (`option`: --settings's, NULL for the default's).
 * A machine that was never chosen starts with the Mac's settings kept
 * (NVRAM in a file beside the settings).
 */
bool launcher_init(struct launcher *l, const char *option, launcher_check check, void *arg);

/*
 * The launcher's machine for a run that's going on (the menu's Settings): `file` is the run's
 * settings (not freed by launcher_free()), kept at `path` ("": not) as changes are made, or if
 * `session`, not meant to be (the run was started with options: the saved machine stays as it
 * was). `running` is the machine the run was started with, which it's compared with. It can start:
 * it's running; the drives are looked at when they change.
 */
void launcher_attach(struct launcher *l, struct settings *file, const char *path, bool session,
		     const struct settings_machine *running, launcher_check check, void *arg);

void launcher_free(struct launcher *l);

/* The window's: what's chosen, and whether it can start */
void launcher_describe(struct launcher *l, struct ui_launcher *out);

/*
 * What the user did in the window, made into the machine (and kept): `value` and
 * `index` are the event's, `path` the file, folder or place chosen for it (NULL
 * if there was none to choose with). A message to show about it, or NULL.
 */
const char *launcher_do(struct launcher *l, enum ui_launch_what what, int index, int value, const char *path);

/* Whether a switch of the machine's is on, as the window shows it (one not given is on, but whole-number scaling) */
bool launcher_switch(const struct launcher *l, enum ui_launch_switch which);

/* A file or folder dropped on the window: added as what it looks like (a CD, a floppy, a disk, a folder to share) */
const char *launcher_drop(struct launcher *l, const char *path);

/* Whether a file is a CD image by its name (a disk image's or a floppy's aren't) */
bool launcher_is_cd_image(const char *path);

enum launcher_result { LAUNCHER_QUIT, LAUNCHER_START };

/*
 * Whether the machine chosen is to start without the launcher ([launcher] skip), and can: else the launcher
 * runs, saying why it can't
 */
bool launcher_skip(struct launcher *l);

/*
 * Runs the window (open, `width` x `height` units) until Start (the machine is then
 * `l->file.machine`, kept) or Quit (or the window's closed).
 */
enum launcher_result launcher_run(struct launcher *l, struct display *d, unsigned width, unsigned height);

#endif
