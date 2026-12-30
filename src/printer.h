/*
 * The Mac's virtual printer: a printer at an address of the guest's network (10.0.2.5, queue "blue") that Mac OS
 * prints to as to an LPR printer (Desktop Printer Utility's), and whose jobs end up on the host as files.
 *
 * What the guest sends goes through net.h's service (libslirp's guest forward: no port of the host's is opened, so
 * nothing needs more rights than Blue has) to the line printer daemon protocol (lpr.h). A job is PostScript
 * (what LaserWriter 8 writes), kept in a folder, as "DATE TIME TITLE.ps". If Ghostscript is on the host, it makes a
 * PDF beside it, which goes to the host's print dialog (`show`: on macOS, a sheet on Blue's window), or where the host
 * has none is opened with its viewer, where it can be printed. Without Ghostscript, the PostScript stays where it is,
 * and the printer says so: the host has nothing of its own that reads PostScript.
 */
#ifndef BLUE_PRINTER_H
#define BLUE_PRINTER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/types.h>

#include "lpr.h"
#include "imagewriter.h"
#include "net.h"

#define PRINTER_ADDRESS 0x0A000205u     /* 10.0.2.5 */
#define PRINTER_ADDRESS_TEXT "10.0.2.5"
#define PRINTER_PORT 515
#define PRINTER_QUEUE "blue"
#define PRINTER_PATH 1024
#define PRINTER_JOBS 8                  /* the last jobs it remembers (for what it says of them) */

enum printer_job_state {
	PJOB_RECEIVED,                  /* the PostScript is there, and nothing makes a PDF of it (no Ghostscript) */
	PJOB_CONVERTING,
	PJOB_READY,                     /* the PDF is made */
	PJOB_FAILED,                    /* ... or couldn't be */
};

struct printer_job {
	char title[LPR_NAME];
	char ps[PRINTER_PATH];
	char pdf[PRINTER_PATH];
	char log[PRINTER_PATH];         /* what the converter said, if it failed */
	char why[200];
	enum printer_job_state state;
	pid_t pid;                      /* the converter, while it runs */
	uint64_t bytes;
};

struct printer {
	struct net *net;
	struct lpr lpr;
	bool on;                        /* the service is in place */
	bool open_pdf;                  /* a PDF that's made is opened with the host's viewer (if `show` doesn't take it) */
	/* a PDF that's made goes to this first (the host's print dialog): true if it was taken; NULL: none */
	bool (*show)(void *ctx, const char *pdf, const char *title);
	void *show_ctx;
	bool dialog;                    /* ... and it's a print dialog (for what the status says) */
	/* told what the user would otherwise not see (no Ghostscript to make a PDF with, or one that failed): the host's alert */
	void (*notify)(void *ctx, const char *text);
	void *notify_ctx;
	bool no_converter_said;         /* ... that there's no Ghostscript has been said (once is enough) */
	bool quiet;                     /* it says nothing at the terminal (tests) */
	uint64_t last_ms;               /* when the guest last sent anything (BLUE_LOG_NET's timing) */
	uint64_t started_ms;            /* ... and when this burst of it began */
	uint64_t burst_bytes;
	char folder[PRINTER_PATH];      /* where jobs go */
	char converter[PRINTER_PATH];   /* Ghostscript's path ("": none found) */
	char opener[PRINTER_PATH];      /* what opens a PDF ("": the host's own: open, xdg-open) */
	/* the data file coming, and those of the job in hand that have come */
	FILE *file;
	char temp[PRINTER_PATH];
	uint64_t file_bytes;
	char files[LPR_FILES][PRINTER_PATH];
	uint64_t file_size[LPR_FILES];
	unsigned nfiles;
	struct printer_job job[PRINTER_JOBS];   /* the last ones, the newest at [(count - 1) % PRINTER_JOBS] */
	unsigned long count;            /* jobs received */
	char status[300];               /* a sentence on how it stands (the Devices page's, the terminal's) */
};

void printer_init(struct printer *p);

/*
 * Puts the printer on the guest's network, keeping jobs in `folder` (made, with its parents, if it isn't there);
 * false, with why in `err`, if it can't (no libslirp, or one without services, or no folder to keep jobs in).
 */
bool printer_start(struct printer *p, struct net *net, const char *folder, char *err, size_t size);

/* Where the printer keeps jobs by default: "Prints", beside Blue's settings file (a temporary folder without a home) */
void printer_default_folder(char *out, size_t size);

/* Feeds the printer what the guest sent (the service's `receive`); tests use it without a network */
ssize_t printer_receive(void *ctx, const void *data, size_t len);

/* The serial printer uses the same PDF queue, even without networking. */
bool printer_imagewriter(struct printer *p, const struct imagewriter *iw);

/* Looks at the converters that are running, and opens what they've made: called every so often while the Mac runs */
void printer_poll(struct printer *p);

/* Takes the printer off the network, and drops a job that's coming (what's running to make a PDF goes on: the Mac may be restarting) */
void printer_detach(struct printer *p);

/* ... and ends what it was doing (a converter that's running is stopped) */
void printer_stop(struct printer *p);

/*
 * Ghostscript, as a program of its own that Blue runs (it isn't linked into Blue): BLUE_GHOSTSCRIPT's, if that's set (a
 * stand-in, or another build of it: Blue.app's and the AppImages' own can be replaced by another gs of the same
 * name too); else the one Blue carries, beside the executable; else the host's, on the PATH or where Homebrew and
 * MacPorts put it. False if there's none (or BLUE_GHOSTSCRIPT names none).
 */
bool printer_find_converter(char *path, size_t size);

/* ... the last of those alone: the host's, on the PATH or where Homebrew and MacPorts put it */
bool printer_find_host_converter(char *path, size_t size);

/*
 * The Ghostscript Blue.app (Contents/Resources/ghostscript/gs) or an AppImage (usr/libexec/blue/ghostscript/gs) carries,
 * or a build from source's (make ghostscript: ghostscript/gs beside the executable), given Blue's own path
 */
bool printer_bundled_converter(const char *exe, char *path, size_t size);

/* Makes the PDF `pdf` of the PostScript file `ps`, now (what `blue ps2pdf` does); false, with why in `err`, if it can't */
bool printer_convert_file(const char *converter, const char *ps, const char *pdf, char *err, size_t size);

/* A line for --version: the Ghostscript found, its version and where it is, or that there's none */
void printer_converter_about(char *out, size_t size);

#endif
