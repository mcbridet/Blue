/*
 * The guest tools: a "Blue Tools" volume of files to put in the System
 * Folder, for what only code inside Mac OS can do. Like the drivers, they
 * are generated code fragments whose logic runs in the emulator through
 * host calls (see ndrv.h).
 *
 *   Blue Enhancements   a background-only application, which Mac OS launches
 *                       from the Extensions folder at startup. When the host
 *                       window is resized, it switches the display to a mode
 *                       of that size (video_request_size()) with the Display
 *                       Manager. With a clipboard to share (clip.h) or a
 *                       scroll wheel (wheel.h), it patches the Scrap
 *                       Manager's ZeroScrap and PutScrap and TrackControl,
 *                       and filters events, for every application: the
 *                       wheel's lines scroll the window under the pointer in
 *                       the application in front, by its scroll bar's action
 *                       procedure, as a click on an arrow would.
 *   Blue 3D Engine      a QuickDraw 3D RAVE drawing engine (rave.h).
 *   Blue OpenGL ...     OpenGLLibrary, OpenGLMemory and OpenGLUtility
 *                       (opengl.h), Mac OS 9's OpenGL; on Mac OS 9 they
 *                       take Apple's place (see install.h).
 *   Blue Pippin Library PippinPPC (pippin.h), the Bandai Pippin's library,
 *                       for Pippin titles that link to it; its code is its
 *                       own, calling Mac OS (its host calls only tell Blue
 *                       of the title's AppleJack, for game controllers).
 *   Blue Game           an InputSprocket driver (isp.h): the host's game
 *     Controllers       controllers, for games that read them through Apple
 *                       Game Sprockets' InputSprocket.
 */
#ifndef BLUE_TOOLS_H
#define BLUE_TOOLS_H

#include <stdbool.h>
#include <stdint.h>

#include "clip.h"
#include "hfs.h"
#include "ndrv.h"
#include "video.h"
#include "wheel.h"

/* (installed copies have these numbers in their code; 0x101 is free) */
#define HOSTCALL_TOOLS_HELPER 0x100u
#define HOSTCALL_TOOLS_RAVE 0x102u
#define HOSTCALL_TOOLS_GL 0x104u        /* OpenGLLibrary */
#define HOSTCALL_TOOLS_GLM 0x105u       /* OpenGLMemory */
#define HOSTCALL_TOOLS_GLU 0x106u       /* OpenGLUtility */
#define HOSTCALL_TOOLS_GL_TEST 0x107u   /* the OpenGL test application (gltest.h) */
#define HOSTCALL_TOOLS_PIPPIN 0x108u    /* the Pippin library's (pippin.h) */
#define HOSTCALL_TOOLS_ISP 0x109u       /* the InputSprocket driver's (isp.h) */
#define TOOLS_VOLUME_SIZE (2u << 20)

/* The tools' files, in the volume's order */
enum {
	TOOLS_ENHANCEMENTS, TOOLS_3D_ENGINE, TOOLS_GL_LIBRARY, TOOLS_GL_MEMORY, TOOLS_GL_UTILITY, TOOLS_PIPPIN, TOOLS_ISP,
	TOOLS_FILES
};
#define TOOLS_GL_FIRST TOOLS_GL_LIBRARY
#define TOOLS_GL_FILES 3

/*
 * The files as the tools volume holds them: names, type and creator, Finder
 * flags and forks (in static buffers, the same at every call). Returns 0, or
 * -1 if they can't be made.
 */
int tools_files(struct hfs_file files[TOOLS_FILES]);

/*
 * Writes the tools volume (a disk image) to `path`. Returns 0 on success.
 * BLUE_TOOLS_APPL=1 makes Blue Enhancements there an application the
 * Finder opens (an 'appe' only runs from Extensions), to try it from a CD's
 * system; BLUE_TOOLS_GL_TEST=1 adds the OpenGL test application (gltest.h).
 */
int tools_create(const char *path);

/*
 * A desktop printer, "Blue Printer" (Desktop Printing, Mac OS 8.5): what Desktop Printer Utility makes for an LPR printer,
 * a folder on the Desktop holding two invisible files, Configuration (type 'dtpc', creator 'dcdc': the printer's name, its
 * driver LaserWriter 8, and in a TAGS block its TCP address and queue) and Icon\r (its custom icon). The Finder takes the
 * folder for a printer by what's in it. The utility also puts a copy of Apple's Desktop Printer Spooler in the folder,
 * once a job is printed, which Mac OS does itself: it isn't here. The icons are Blue's own art.
 */
#define TOOLS_PRINTER_FILES 2
struct tools_printer {
	uint8_t folder_info[32];        /* the folder's DInfo and DXInfo (not placed: the Finder places it) */
	struct hfs_file files[TOOLS_PRINTER_FILES];
};

/* The printer's files for a printer called `name` at TCP address `address`, queue `queue`; 0, or -1 if they can't be made */
int tools_printer(struct tools_printer *p, const char *name, const char *address, const char *queue);

#define HELPER_BARS 4                   /* scroll bars tried, at most */
#define HELPER_MAX_VOLS 16              /* mounted volumes listed in Finder's Go menu */

enum helper_open_kind {
	HELPER_OPEN_NONE,
	HELPER_OPEN_STARTUP,            /* open the startup disk in Finder */
	HELPER_OPEN_VOLUME,             /* open `open_vref` in Finder */
	HELPER_OPEN_TRASH,              /* open the startup disk's Trash in Finder */
};

/* The wheel's click on a scroll bar's arrow (see tools.c), for TrackControl */
struct helper_click {
	bool armed;
	bool again;                     /* (its lines were put back once: the program didn't take it) */
	uint32_t psn[2];                /* the program's process */
	uint32_t control;               /* the scroll bar */
	unsigned part, axis;            /* ... its arrow, and which way it scrolls */
	int32_t lines;                  /* ... the lines */
	uint32_t proc;                  /* the action procedure called for each, */
	unsigned count;                 /* ... so many more times */
};

struct helper {
	struct ndrv_layout layout;      /* of the helper's fragment */
	uint32_t v1_extra, v2_extra, v3_extra;  /* ... and where versions 1's, 2's and 3's data are */
	bool running;
	bool quit;                      /* to quit when it next looks (see install.h) */
	unsigned long quits;            /* times it has quit (asked by Blue or by the Process Manager) */
	bool old;                       /* an older copy has run (see current()) */
	bool patched;                   /* its Scrap Manager patches are in place */
	uint32_t patched_toc;           /* ... by the copy with this data */
	bool delivering;                /* front application: clipboard delivery or redraw in progress */
	unsigned long serial;           /* ... this one (clip.h) */
	uint32_t handle, size;          /* ... from this buffer (a handle), this big */
	unsigned long launches, switches, failures;
	unsigned early_version;         /* System release in Old World Mode, otherwise zero */
	uint32_t graf;                  /* System 7: locked QuickDraw globals and switch record */
	uint32_t load_resource;         /* 7.1.2: original LoadResource, before the cache-flush wrapper */
	bool redraw_pending;            /* repaint in the front process after a mode switch */
	int32_t last_error;             /* of the last mode switch that failed */
	unsigned long scrap_calls;      /* to the patches */
	/* which process is in front, asked for as it looks round (while Blue wants to know: a Pippin title runs) */
	bool want_front;
	bool front_known;
	uint32_t front[2];              /* (its ProcessSerialNumber) */
	/* the wheel: looking for where to scroll (in a program's GetNextEvent), and how */
	bool scrolling;
	bool log_wheel;                 /* (BLUE_LOG_WHEEL: each scroll, and why not) */
	uint32_t event;                 /* the event record, to become the click */
	int32_t lines[2];               /* the lines (x: right, y: up) */
	uint32_t point;                 /* ... where the pointer is (v, h) */
	uint32_t window;                /* ... the window under it */
	unsigned axis;                  /* ... the way being looked at (1: up and down) */
	uint32_t bar[HELPER_BARS];      /* ... the scroll bars that might be the one (control handles) */
	unsigned bars, bar_at;
	unsigned part, place;           /* ... the arrow wanted, and where on the one being tested it's looked for */
	bool shaped;                    /* ... the window has scroll bars that way, scrollable or not */
	bool retry;                     /* ... they're a click's the program didn't take (once) */
	struct helper_click click;
	/* seamless mode: Finder's Go menu (disks and Trash), and opening the startup disk when no windows are open */
	bool seamless_enabled;          /* patch for seamless mode too, even without clipboard/wheel */
	bool seamless;                  /* show Finder's Go menu while seamless mode is active */
	bool finder_known;              /* Finder's ProcessSerialNumber is in finder_psn */
	uint32_t finder_psn[2];
	bool go_busy;                   /* inserting, removing or populating Finder's Go menu */
	uint32_t go_menu;               /* MenuHandle of Finder's Go menu */
	unsigned go_clear, go_idx;
	unsigned nvols;
	struct {
		int16_t vref;
		uint8_t name[28];       /* Str27 Pascal string from VCB */
	} vols[HELPER_MAX_VOLS];
	enum helper_open_kind open_kind;
	int16_t open_vref;
	unsigned long opens;            /* volumes/Trash opened in Finder */
};

void helper_init(struct helper *h);
bool helper_supports_resize(unsigned early_version);
bool helper_can_resize(const struct helper *h);
bool helper_finder_front(const struct helper *h);

/* Runs the helper for one host call: its main routine, a patch, or a resumption after a callout. */
void helper_call(struct helper *h, struct ndrv_call *c, struct video *v, struct clip *clip, struct wheel *w);

#endif
