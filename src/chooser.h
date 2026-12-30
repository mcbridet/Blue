/*
 * The host's own file chooser, for the window's menu (a drive's Insert...)
 * and the launcher (disks, CDs, floppies, a folder to share, where a new
 * disk goes): on macOS an NSOpenPanel or NSSavePanel (chooser_mac.m),
 * on Haiku filepanel, elsewhere zenity or kdialog. Neither the window's thread, which opens it,
 * nor the machine's waits for it: the window looks again (chooser_poll())
 * when it's woken.
 *
 * BLUE_CHOOSER=host selects this (the default on Haiku).
 * BLUE_CHOOSER=blue selects Blue's own browser (browser.h).
 */
#ifndef BLUE_CHOOSER_H
#define BLUE_CHOOSER_H

#include <stdbool.h>

struct chooser;

enum chooser_state {
	CHOOSER_WAITING,
	CHOOSER_CHOSEN,                 /* a file */
	CHOOSER_CANCELLED,
	CHOOSER_FAILED,                 /* (it couldn't be shown, or went wrong) */
};

enum chooser_kind {
	CHOOSER_FILE,                   /* a file that's there */
	CHOOSER_FOLDER,                 /* a folder that's there */
	CHOOSER_SAVE,                   /* a file to be made: its place and name */
};

struct chooser_request {
	enum chooser_kind kind;
	const char *message;            /* what it's for */
	const char *button;             /* what the panel's button says ("Insert"), where it can be said */
	const char *name;               /* a file to be made: the name to suggest (else NULL) */
	bool existing_ok;               /* ... which may be there already, and isn't replaced (Blue's browser only) */
};

/*
 * Opens a chooser, on the window's thread; `wake(arg)` is called, from any
 * thread, once it's done. NULL if the host has none.
 */
struct chooser *chooser_open(const struct chooser_request *rq, void (*wake)(void *), void *arg);

/* Whether it's done; if so (not CHOOSER_WAITING) it's gone, and *path is the file chosen (to free) or NULL */
enum chooser_state chooser_poll(struct chooser *c, char **path);

/* Closes it unfinished (the window is going): `wake` isn't called after */
void chooser_close(struct chooser *c);

/* zenity's or kdialog's (chooser_open()'s but on macOS): NULL if neither is on the PATH */
struct chooser *chooser_spawn(const struct chooser_request *rq, void (*wake)(void *), void *arg);

/* (for chooser_mac.m: a chooser, waiting; and its outcome, `path` to be freed with it) */
struct chooser *chooser_new(void (*wake)(void *), void *arg, void *panel);
void chooser_done(struct chooser *c, enum chooser_state state, char *path);
void chooser_cancel_panel(void *panel);

#endif
