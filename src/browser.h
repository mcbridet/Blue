/*
 * Blue's own file browser, for choosing the files, folders and places the
 * launcher, Settings and the menu's Insert... ask for (a disk, CD or floppy
 * image, a folder to share, a ROM file, where a new disk goes): drawn in the
 * window by ui.cpp, so that it looks and works the same on every host.
 * This is the model, which the window's thread keeps: the folder shown and
 * what's in it, what's selected, the places to go to, and what was chosen.
 * It reads folders as the choosing needs (opendir, stat), and nothing else
 * of the file system but the folder a Save makes.
 *
 * Paths are made by their text alone: ".." and "." are taken out, without
 * looking at links, so that a link's name stays in the path as it was
 * chosen. "~" at the start of a path typed is the home folder.
 */
#ifndef BLUE_BROWSER_H
#define BLUE_BROWSER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BROWSER_PATH 1024
#define BROWSER_NAME 256
#define BROWSER_PLACES 24
#define BROWSER_RECENTS 8
#define BROWSER_ENTRIES 5000            /* the most a folder shows */

enum browser_kind {
	BROWSER_FILE,                   /* a file that's there */
	BROWSER_FOLDER,                 /* a folder that's there */
	BROWSER_SAVE,                   /* a file to be made: its folder and name */
};

/* What's asked for; the strings are copied (NULL: none) */
struct browser_request {
	enum browser_kind kind;
	const char *message;            /* what it's for (the title) */
	const char *button;             /* what the button says ("Choose") */
	const char *name;               /* a save's name to suggest */
	bool existing_ok;               /* a save may be a file that's there, which is kept as it is: it isn't asked about */
	const char *start;              /* a folder to show, or a file to show selected (NULL, or not there: the home folder) */
	const char *place_name, *place_path;    /* a place of its own, beside the home folder and the rest */
	const char *const *recent;      /* files (or folders) used lately, newest first: shown as Recent */
	unsigned recents;
};

struct browser_entry {
	char name[BROWSER_NAME];
	bool dir;
	uint64_t size;                  /* a file's, in bytes */
	char *full;                     /* in Recent: its whole path (else NULL: dir/name) */
};

struct browser_place {
	char name[40];
	char path[BROWSER_PATH];
};

enum browser_state {
	BROWSER_OPEN,                   /* it's being used */
	BROWSER_CHOSEN,                 /* browser_take() has the path */
	BROWSER_CANCELLED,
};

struct browser {
	enum browser_kind kind;
	char message[160], button[40];
	char dir[BROWSER_PATH];         /* the folder shown ("": Recent) */
	struct browser_entry *entry;    /* what's in it: folders first, then by name */
	unsigned count;
	bool truncated;                 /* there are more than BROWSER_ENTRIES */
	int selected;                   /* an entry's number, or -1 */
	bool show_hidden;
	bool recent_view;               /* Recent is what's shown */
	char path_edit[BROWSER_PATH];   /* the path field's text, for the window to edit (browser_go() takes it) */
	char name[BROWSER_NAME];        /* a save's name, likewise */
	bool existing_ok;
	char error[300];                /* what went wrong last ("": nothing) */
	char replace_for[BROWSER_PATH]; /* the file a save was asked to replace ("": none): see browser_asks_replace() */
	struct browser_place place[BROWSER_PLACES];
	unsigned places;
	char recent[BROWSER_RECENTS][BROWSER_PATH];
	unsigned recents;
	enum browser_state state;
	char *result;
};

/* A browser showing the request's place; NULL if it's out of memory */
struct browser *browser_open(const struct browser_request *rq);
void browser_free(struct browser *b);

/*
 * Goes where `path` says (from the folder shown, if it's relative): a folder is shown; a file's folder is,
 * with the file selected (and its name the save's). False, with `error` saying why, if it can't be.
 */
bool browser_go(struct browser *b, const char *path);
void browser_up(struct browser *b);                     /* the folder above */
void browser_place(struct browser *b, unsigned k);      /* one of the places */
void browser_recent(struct browser *b);                 /* Recent: what was used lately (that's still there) */
void browser_hidden(struct browser *b, bool show);
bool browser_refresh(struct browser *b);

/* A new folder in the one shown, which is then the one shown (saves only) */
bool browser_new_folder(struct browser *b, const char *name);

/* The selection: clicked, moved by `delta` entries, or the first that starts with `prefix` (not case-sensitively) */
void browser_select(struct browser *b, int index);
void browser_move(struct browser *b, int delta);
bool browser_find(struct browser *b, const char *prefix);

/* An entry opened (double-clicked, or Return on it): a folder is shown; a file's chosen, or a save's name made its */
void browser_open_entry(struct browser *b, int index);

/* What the button would do: whether it can, and what it says (Open for a folder, Replace if asked) */
bool browser_can_choose(const struct browser *b);
const char *browser_button(const struct browser *b);

/* A save's file is there, and has been asked about: the button says Replace, and chooses it the next time */
bool browser_asks_replace(const struct browser *b);

/* The button: the selection (or the folder shown, for a folder) is chosen; a folder selected in a file's browser is opened */
void browser_choose(struct browser *b);
void browser_cancel(struct browser *b);

/* The path chosen, to free (once; NULL if none) */
char *browser_take(struct browser *b);

/* A file's size as the window shows it ("1.5 GB") */
void browser_size_text(uint64_t bytes, char *out, size_t size);

/* A name fit for a file or folder to be made (not empty, no slash, not . or ..); else why not, in `why` */
bool browser_name_ok(const char *name, char *why, size_t size);

#endif
