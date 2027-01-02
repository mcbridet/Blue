/*
 * Blue's settings file: what the user chose in the window's menu, or saved
 * with `blue boot --save`, kept between runs. It's text, in the platform's
 * place for such things:
 *
 *   macOS   ~/Library/Application Support/Blue/settings.ini
 *   Haiku   ~/config/settings/Blue/settings.ini
 *   Linux   $XDG_CONFIG_HOME/blue/settings.ini (~/.config/blue/settings.ini)
 *
 * Lines are "name = value" under a [section] (names and sections ignore
 * case; # starts a comment line). It holds the game controllers' mappings
 * (pad.h): [controller] the one for all pads, and [controller ID] a pad
 * type's own, ID its SDL GUID (32 hex digits) or, without one, its name; a
 * section's "name" is the pad's, and each control's line what it does ("a =
 * Return", "leftstickmode = Mouse": see pad_action_parse()). A control
 * without a line keeps Blue's default. [sound] has "microphone = on" or
 * "off" (sound input from the host's microphone, or silence), and "output =
 * on" or "off" (Mac OS's sound played). Sections and lines Blue
 * doesn't know are kept as they are when it writes the file.
 *
 * The machine a run starts is here too, for what `blue boot` has options
 * for (struct settings_machine): [machine] (name; cpu; ram, in MB; rom; old-world;
 * enabler; nvram; gpu; cpu-throttle; fast-start; idle-sleep; jit; fast-memory; loop-optimisation; keyboard;
 * swap-option-command),
 * [drives] (disk, cdrom and floppy images, one to a line, in order, boot-floppy and
 * share, a folder), [display] (scale, integer-scale, status-bar, seamless),
 * [network] (net, modem, modem-phonebook, modem-listen, and a forward line for
 * each host port forwarded to the guest: "tcp 8080 80"), [usb] (a device
 * line for each host device connected at startup: "046d:c077 Name") and [serial] (port, the
 * host serial device the Mac's serial port is on: "/dev/cu.usbserial-1410", or "pty");
 * switches are "on" or "off".
 * More machines are [machine NAME] sections, each with all of those lines
 * (see settings_machine_choose()), and [recent] has the disk, cdrom, floppy and
 * folder paths used lately, the newest of each first.
 * Paths are as written (Blue writes them whole: a relative one is from the
 * folder Blue is started in). A line that isn't there leaves the option as
 * it is without the file, and the command line's options come before the
 * file's.
 *
 * Only runs in a window, in real time and without an input script, use the
 * file unless told which (--settings FILE, or none), so that other runs
 * come out the same wherever they're made. It's written whole each time
 * something changes: to a new file beside it, then renamed over it.
 */
#ifndef BLUE_SETTINGS_H
#define BLUE_SETTINGS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "drive_slots.h"
#include "pad.h"

#define SETTINGS_PADS 32                /* pad types with mappings of their own */
#define SETTINGS_ID 64
#define SETTINGS_OTHER (16u << 10)      /* what Blue doesn't know, kept */
#define SETTINGS_PATH 1024              /* a path in the machine's lines, with its end */
#define SETTINGS_DRIVES DRIVE_SLOTS
#define SETTINGS_FLOPPIES 16            /* (NK_MAX_FLOPPIES) */
#define SETTINGS_RECENT 8               /* images and folders of each kind kept as used lately */
#define SETTINGS_NAME 64                /* a machine's name, with its end */
#define SETTINGS_MACHINES 16            /* the machines in the file, the one chosen with them */
#define SETTINGS_FORWARDS 16            /* host ports forwarded to the guest, a machine's */
#define SETTINGS_USBS 2                 /* host USB devices connected at startup (NK_MAX_USB) */
#define SETTINGS_USB_SPEC 24            /* a device: VID:PID, or BUS-PORT (usbhost_info's id), with its end */
#define SETTINGS_USB_NAME 64            /* ... and what it was called when it was chosen */
#define SETTINGS_LISTEN 64              /* the modem's "[ADDRESS:]PORT" to answer on, with its end */
#define SETTINGS_SERIAL 256             /* the host's serial device for the Mac's serial port, with its end (SERIAL_PATH) */

/* A drive of the machine's: a disk image, or a CD-ROM drive with an image in it, or none (path "") */
struct settings_drive {
	bool cdrom;
	char path[SETTINGS_PATH];
};

/* A host port forwarded to the guest (10.0.2.15): the host's address it's on is IPv4, as libslirp has it */
struct settings_forward {
	bool udp;
	char address[16];               /* where the host listens: "127.0.0.1" (this computer only), "0.0.0.0" (all) */
	uint16_t host_port, guest_port;
};

/* A host USB device for the Mac's ports, in the options' words: VID:PID (hex, as lsusb), or BUS-PORT */
struct settings_usb {
	char spec[SETTINGS_USB_SPEC];
	char name[SETTINGS_USB_NAME];   /* what it was called, to say which it is when it isn't plugged in ("": not known) */
};

/*
 * The machine to start, as a run's options give it. A number that's 0 or a
 * switch that's -1 isn't given, nor is an empty path or an empty list:
 * those options are as they are without the file. A switch is 1 (on) or 0
 * (off); `scale` is 0 for Auto, else 1 to 4.
 */
struct settings_machine {
	char name[SETTINGS_NAME];       /* what it's called ("": "Mac": see settings_machine_label()) */
	unsigned ram_mb;
	int8_t g4;                      /* -1: unspecified, 0: G3, 1: G4 */
	unsigned throttle_mhz;          /* 0: unlimited */
	uint8_t keyboard;               /* its handler ID (keyboard.h); 0: unspecified */
	int8_t legacy_slow, legacy_mhz; /* only while reading pre-throttle settings */
	bool throttle_seen;             /* an explicit cpu-throttle overrides those keys */
	char rom[SETTINGS_PATH];
	char enabler[SETTINGS_PATH];
	char nvram[SETTINGS_PATH];
	char share[SETTINGS_PATH];
	char phonebook[SETTINGS_PATH];
	int8_t gpu, net, modem, sound, status_bar, integer_scale, seamless, old_world, swap_option_command;
	int8_t fast_start, idle_sleep, jit, fast_memory, loop_optimisation;
	int8_t scale;
	unsigned drives;
	struct settings_drive drive[SETTINGS_DRIVES];
	unsigned floppies;
	bool boot_floppy;
	char floppy[SETTINGS_FLOPPIES][SETTINGS_PATH];
	unsigned forwards;              /* [network] forward: host ports for the guest to serve on */
	struct settings_forward forward[SETTINGS_FORWARDS];
	char modem_listen[SETTINGS_LISTEN];     /* [network] modem-listen: "[ADDRESS:]PORT" calls come in on ("": none) */
	char serial[SETTINGS_SERIAL];   /* [serial] port: the host device the Mac's serial port is on, or "pty" ("": the Mac has none) */
	unsigned usbs;                  /* [usb] device: the host's devices connected at startup, in port order */
	struct settings_usb usb[SETTINGS_USBS];
};

struct settings_pad {
	char id[SETTINGS_ID];           /* SDL's GUID, or the pad's name */
	char name[PAD_NAME];
	struct pad_map map;
};

/* What was used lately, to be offered again (the file browser's Recent): by what it was used as */
enum settings_recent_kind { SETTINGS_RECENT_DISK, SETTINGS_RECENT_CDROM, SETTINGS_RECENT_FLOPPY, SETTINGS_RECENT_FOLDER,
			    SETTINGS_RECENTS };

struct settings {
	struct pad_map all;             /* the mapping for pads without their own */
	unsigned pads;
	struct settings_pad pad[SETTINGS_PADS];
	bool mic_off;                   /* sound input turned off: Mac OS records silence */
	bool right_click_off;           /* [mouse] right-click off: the host's right button does nothing (else it's a Control-click) */
	bool skip_launcher;             /* [launcher] skip on: `blue launch` starts the machine chosen at once, without the launcher */
	struct settings_machine machine;        /* the one chosen: what `blue boot` starts, and the launcher changes */
	unsigned spares;                        /* the others, kept as they are until one is chosen */
	struct settings_machine spare[SETTINGS_MACHINES - 1];
	/* [recent]: each kind's paths, the newest first (not the machine's: what was chosen, whichever machine it was for) */
	unsigned recents[SETTINGS_RECENTS];
	char recent[SETTINGS_RECENTS][SETTINGS_RECENT][SETTINGS_PATH];
	char other[SETTINGS_OTHER];     /* other sections, as they were */
};

/*
 * Several machines: the one chosen, which has the sections [machine], [drives], [display], [network] and
 * [sound] (as the first Blue had, and `name = ...` in [machine]), and the others, `spare`s, each a section
 * [machine NAME] with all of those's lines (and `sound` for [sound]'s `output`). Choosing one swaps it with
 * the machine chosen, so what the run, the launcher and --save use is always `machine`. Names are not case
 * sensitive; a machine without one is "Mac" (and is given that name when another is chosen: a spare has one).
 */
const char *settings_machine_label(const struct settings_machine *m);

/* Whether `name` can be one (trimmed, not empty, not too long, no ] or control characters); else why not, in `why` */
bool settings_machine_name_ok(const char *name, char *why, size_t why_size);

/* How many machines there are (the one chosen included), and which is called `name`: 0 the one chosen, k the spare[k - 1]; -1 none */
unsigned settings_machine_count(const struct settings *s);
const struct settings_machine *settings_machine_nth(const struct settings *s, unsigned k);
int settings_machine_find(const struct settings *s, const char *name);

/* Chooses machine k (a spare's number: swapped with the one chosen); false if there's none */
bool settings_machine_choose(struct settings *s, unsigned k);

/* Adds `m` (with its name, which the others don't have) as a spare; else (false) why not in `why` */
bool settings_machine_add(struct settings *s, const struct settings_machine *m, char *why, size_t why_size);

/* Takes spare k - 1 away (the one chosen can't be: choose another first) */
bool settings_machine_remove(struct settings *s, unsigned k);

/* The name of machine k (0: the one chosen), if it's fit and the others' don't have it; else why not */
bool settings_machine_rename(struct settings *s, unsigned k, const char *name, char *why, size_t why_size);

/*
 * Host ports for the guest to serve on (a Mac that's a server: web, FTP, file sharing over IP), each
 * "PROTO [ADDRESS:]HOSTPORT GUESTPORT" (tcp or udp; the address 127.0.0.1, this computer only, without one; the
 * ports 1 to 65535; ":" may stand for the spaces, as `--forward tcp:8080:80`). A connection to the host's
 * port goes to the guest's own port. Else (false) why not, in `why`.
 */
bool settings_forward_parse(const char *text, struct settings_forward *out, char *why, size_t why_size);

/* ... and a forward as the file has it (`out` of `size`) */
void settings_forward_format(const struct settings_forward *f, char *out, size_t size);

/* Whether the host couldn't have both (the same kind and port, on an address that's the other's or on all) */
bool settings_forward_conflict(const struct settings_forward *a, const struct settings_forward *b);

/* Adds a forward to the machine; else (false) why not: there's no room, or the host's port is already used by one */
bool settings_forward_add(struct settings_machine *m, const struct settings_forward *f, char *why, size_t why_size);
bool settings_forward_remove(struct settings_machine *m, unsigned k);

/* Whether `spec` names a USB device (VID:PID in hex, or BUS-PORT[.PORT...]), made into the form kept (`out`) */
bool settings_usb_spec(const char *spec, char *out, size_t size);

/* The machine's device by that spec (as made by settings_usb_spec()), or -1 */
int settings_usb_find(const struct settings_machine *m, const char *spec);

/* Adds (or, if it's there, renames) a USB device; else (false) why not: the Mac has two ports */
bool settings_usb_add(struct settings_machine *m, const char *spec, const char *name, char *why, size_t why_size);
bool settings_usb_remove(struct settings_machine *m, const char *spec);

/* Whether `spec` is "[ADDRESS:]PORT" for the modem to answer on (a port from 1 to 65535); else why not */
bool settings_listen_ok(const char *spec, char *why, size_t why_size);

/* `path` used as `kind`: first among them, once (what was there of it moves up), the oldest dropped to keep SETTINGS_RECENT */
void settings_recent_add(struct settings *s, enum settings_recent_kind kind, const char *path);

/* Where the file is, by default (false: no home to put it in) */
bool settings_default_path(char *out, size_t size);

/*
 * The file a run uses: `option`'s (--settings), or none ("": `option` is
 * "none"), else the default's for a run in a window, in real time and
 * without a script; else none, so that other runs come out the same
 * wherever they're made.
 */
void settings_run_path(const char *option, bool window, bool realtime, bool scripted, char *out, size_t size);

void settings_init(struct settings *s);

/* A machine with nothing given (settings_init()'s) */
void settings_machine_init(struct settings_machine *m);

/* Whether a machine gives anything */
bool settings_machine_given(const struct settings_machine *m);

/*
 * `over` on `base`, as a run's options go over the file's: each given
 * number, switch and path of `over` takes the place of `base`'s, and its
 * drives (or its floppies) the place of all of them if it gives any.
 */
void settings_machine_overlay(struct settings_machine *base, const struct settings_machine *over);

/* Relative paths made from the folder Blue is in; false if one doesn't fit */
bool settings_machine_absolute(struct settings_machine *m);

/*
 * Reads settings from text (over Blue's defaults); lines it can't make sense
 * of are said in `warn` (one, the first: "" if none) and left out.
 */
void settings_parse(struct settings *s, const char *text, char *warn, size_t warn_size);

/* ... and writes them: the text's length (as snprintf, so a longer one didn't fit) */
size_t settings_format(const struct settings *s, char *out, size_t size);

/*
 * The file: read (a missing one is Blue's defaults: 0), or written (its
 * folders made if need be): 0, or -1 with why in `err`
 */
int settings_load(struct settings *s, const char *path, char *err, size_t err_size);
int settings_save(const struct settings *s, const char *path, char *err, size_t err_size);

/* A pad type's mapping, by its GUID ("" or NULL: none) or else its name: its own (`own` true), or the one for all */
const struct pad_map *settings_pad_map(const struct settings *s, const char *guid, const char *name, bool *own);

/* ... set (a mapping of its own: `map`; NULL: none, it takes the one for all); false if there's no room */
bool settings_set_pad_map(struct settings *s, const char *guid, const char *name, const struct pad_map *map);

#endif
