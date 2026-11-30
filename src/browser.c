#include "browser.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <pwd.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

static void say(struct browser *b, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b->error, sizeof b->error, fmt, ap);
	va_end(ap);
}

static bool is_dir(const char *path)
{
	struct stat st;
	return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static const char *home_folder(void)
{
	const char *home = getenv("HOME");
	if (home && home[0])
		return home;
	struct passwd *pw = getpwuid(getuid());
	return pw && pw->pw_dir && pw->pw_dir[0] ? pw->pw_dir : NULL;
}

/*
 * `path` (from `base` if it's relative, or the home folder if it starts with ~) with "." and ".." taken
 * out and no repeated slashes, by its text alone; false if it's too long
 */
static bool normalize(char *out, size_t size, const char *base, const char *path)
{
	char joined[2 * BROWSER_PATH + 2], copy[2 * BROWSER_PATH + 2];
	const char *home = home_folder();
	int n;
	if (path[0] == '~' && (!path[1] || path[1] == '/') && home)
		n = snprintf(joined, sizeof joined, "%s/%s", home, path[1] ? path + 2 : "");
	else if (path[0] == '/')
		n = snprintf(joined, sizeof joined, "%s", path);
	else
		n = snprintf(joined, sizeof joined, "%s/%s", base[0] ? base : "/", path);
	if (n < 0 || (size_t)n >= sizeof joined)
		return false;
	memcpy(copy, joined, (size_t)n + 1);
	size_t len = 0;
	out[0] = '\0';
	char *save = NULL;
	for (char *part = strtok_r(copy, "/", &save); part; part = strtok_r(NULL, "/", &save)) {
		if (!strcmp(part, ".") || !part[0])
			continue;
		if (!strcmp(part, "..")) {
			while (len && out[len - 1] != '/')
				len--;
			if (len)
				len--;
			out[len] = '\0';
			continue;
		}
		size_t pl = strlen(part);
		if (len + 1 + pl >= size)
			return false;
		out[len++] = '/';
		memcpy(out + len, part, pl + 1);
		len += pl;
	}
	if (!len)
		snprintf(out, size, "/");
	return true;
}

/* A path's parent folder, and its last part */
static void split(const char *path, char *dir, size_t dir_size, char *name, size_t name_size)
{
	const char *slash = strrchr(path, '/');
	if (!slash) {
		snprintf(dir, dir_size, "/");
		snprintf(name, name_size, "%s", path);
		return;
	}
	snprintf(name, name_size, "%s", slash + 1);
	if (slash == path)
		snprintf(dir, dir_size, "/");
	else
		snprintf(dir, dir_size, "%.*s", (int)(slash - path), path);
}

static bool join(char *out, size_t size, const char *dir, const char *name)
{
	int n = snprintf(out, size, "%s%s%s", dir, !strcmp(dir, "/") ? "" : "/", name);
	return n >= 0 && (size_t)n < size;
}

bool browser_name_ok(const char *name, char *why, size_t size)
{
	const char *problem = NULL;
	size_t len = strlen(name);
	bool blank = true;
	for (size_t k = 0; k < len; k++) {
		if ((unsigned char)name[k] < 0x20)
			problem = "A name can't have control characters in it.";
		if (name[k] != ' ')
			blank = false;
	}
	if (blank)
		problem = "Give it a name.";
	else if (strchr(name, '/'))
		problem = "A name can't have a slash (/) in it.";
	else if (!strcmp(name, ".") || !strcmp(name, ".."))
		problem = "That isn't a name a file can have.";
	else if (len >= BROWSER_NAME)
		problem = "That name is too long.";
	if (problem && why && size)
		snprintf(why, size, "%s", problem);
	return !problem;
}

void browser_size_text(uint64_t bytes, char *out, size_t size)
{
	static const char *const units[] = { "KB", "MB", "GB", "TB" };
	if (bytes < 1000) {
		snprintf(out, size, "%u byte%s", (unsigned)bytes, bytes == 1 ? "" : "s");
		return;
	}
	double v = (double)bytes / 1000;
	unsigned k = 0;
	while (v >= 1000 && k + 1 < sizeof units / sizeof *units) {
		v /= 1000;
		k++;
	}
	snprintf(out, size, v < 10 ? "%.1f %s" : "%.0f %s", v, units[k]);
}

/* ---- reading a folder --------------------------------------------------------------- */

static int compare(const void *x, const void *y)
{
	const struct browser_entry *a = x, *b = y;
	if (a->dir != b->dir)
		return a->dir ? -1 : 1;
	int c = strcasecmp(a->name, b->name);
	return c ? c : strcmp(a->name, b->name);
}

static void free_entries(struct browser *b)
{
	for (unsigned k = 0; k < b->count; k++)
		free(b->entry[k].full);
	free(b->entry);
	b->entry = NULL;
	b->count = 0;
	b->truncated = false;
}

/* What's in `path`, sorted; NULL (with `why` made) if it can't be read */
static struct browser_entry *read_folder(const char *path, bool hidden, unsigned *count, bool *truncated, char *why,
					 size_t why_size)
{
	DIR *dir = opendir(path);
	if (!dir) {
		snprintf(why, why_size, "Can't open \"%s\": %s.", path, strerror(errno));
		return NULL;
	}
	struct browser_entry *entries = NULL;
	unsigned n = 0, capacity = 0;
	*truncated = false;
	struct dirent *de;
	while ((de = readdir(dir))) {
		const char *name = de->d_name;
		if (!strcmp(name, ".") || !strcmp(name, "..") || (name[0] == '.' && !hidden) || strlen(name) >= BROWSER_NAME)
			continue;
		if (n == BROWSER_ENTRIES) {
			*truncated = true;
			break;
		}
		if (n == capacity) {
			capacity = capacity ? 2 * capacity : 64;
			struct browser_entry *bigger = realloc(entries, capacity * sizeof *entries);
			if (!bigger) {
				snprintf(why, why_size, "Out of memory.");
				break;
			}
			entries = bigger;
		}
		struct browser_entry *e = &entries[n];
		memset(e, 0, sizeof *e);
		snprintf(e->name, sizeof e->name, "%s", name);
		char full[BROWSER_PATH + BROWSER_NAME + 2];
		struct stat st;
		if (join(full, sizeof full, path, name) && (stat(full, &st) == 0 || lstat(full, &st) == 0)) {
			e->dir = S_ISDIR(st.st_mode);
			e->size = S_ISREG(st.st_mode) ? (uint64_t)st.st_size : 0;
		}
		n++;
	}
	closedir(dir);
	if (n)
		qsort(entries, n, sizeof *entries, compare);
	*count = n;
	if (!entries) {
		entries = calloc(1, sizeof *entries);           /* (an empty folder: not NULL, which is for failures) */
		if (!entries)
			snprintf(why, why_size, "Out of memory.");
	}
	return entries;
}

static int find_name(const struct browser *b, const char *name)
{
	for (unsigned k = 0; k < b->count; k++)
		if (!strcmp(b->entry[k].name, name))
			return (int)k;
	return -1;
}

/* Shows `path` (a folder that's there), with `select` selected if it's in it */
static bool enter(struct browser *b, const char *path, const char *select)
{
	char why[300];
	unsigned count = 0;
	bool truncated = false;
	struct browser_entry *entries = read_folder(path, b->show_hidden, &count, &truncated, why, sizeof why);
	if (!entries) {
		say(b, "%s", why);
		return false;
	}
	free_entries(b);
	b->entry = entries;
	b->count = count;
	b->truncated = truncated;
	b->recent_view = false;
	snprintf(b->dir, sizeof b->dir, "%s", path);
	snprintf(b->path_edit, sizeof b->path_edit, "%s", path);
	b->selected = select ? find_name(b, select) : -1;
	b->error[0] = '\0';
	return true;
}

/* ---- places and recents ------------------------------------------------------------- */

static void add_place(struct browser *b, const char *name, const char *path)
{
	if (b->places == BROWSER_PLACES || !name[0] || strlen(path) >= BROWSER_PATH || !is_dir(path))
		return;
	for (unsigned k = 0; k < b->places; k++)
		if (!strcmp(b->place[k].path, path))
			return;
	snprintf(b->place[b->places].name, sizeof b->place[0].name, "%s", name);
	memcpy(b->place[b->places].path, path, strlen(path) + 1);
	b->places++;
}

/* A place for each folder in `dir` (the disks and drives that are mounted there) */
static void add_mounts(struct browser *b, const char *dir)
{
	DIR *d = opendir(dir);
	if (!d)
		return;
	struct dirent *de;
	while ((de = readdir(d))) {
		char path[BROWSER_PATH], real[PATH_MAX];        /* (realpath() wants PATH_MAX: glibc aborts on less) */
		if (de->d_name[0] == '.' || !join(path, sizeof path, dir, de->d_name))
			continue;
		if (realpath(path, real) && !strcmp(real, "/"))         /* (macOS's "Macintosh HD": the Computer place) */
			continue;
		add_place(b, de->d_name, path);
	}
	closedir(d);
}

static void build_places(struct browser *b, const struct browser_request *rq)
{
	const char *home = home_folder();
	char path[BROWSER_PATH];
	if (home) {
		add_place(b, "Home", home);
		static const char *const names[] = { "Desktop", "Documents", "Downloads" };
		for (unsigned k = 0; k < 3; k++)
			if (join(path, sizeof path, home, names[k]))
				add_place(b, names[k], path);
	}
	if (rq->place_name && rq->place_path)
		add_place(b, rq->place_name, rq->place_path);
	add_place(b, "Computer", "/");
#ifdef __APPLE__
	add_mounts(b, "/Volumes");
#else
	const char *user = getenv("USER");
	if (user && user[0]) {
		snprintf(path, sizeof path, "/media/%s", user);
		add_mounts(b, path);
		snprintf(path, sizeof path, "/run/media/%s", user);
		add_mounts(b, path);
	}
	add_mounts(b, "/mnt");
#endif
}

/* The names of the files used lately that are still there (and are folders if it's folders that are chosen) */
static bool recent_there(const struct browser *b, const char *path)
{
	struct stat st;
	if (stat(path, &st))
		return false;
	return b->kind == BROWSER_FOLDER ? S_ISDIR(st.st_mode) : !S_ISDIR(st.st_mode);
}

void browser_recent(struct browser *b)
{
	free_entries(b);
	b->entry = calloc(BROWSER_RECENTS + 1, sizeof *b->entry);
	b->recent_view = true;
	b->dir[0] = '\0';
	snprintf(b->path_edit, sizeof b->path_edit, "Recent");
	b->selected = -1;
	b->error[0] = '\0';
	for (unsigned k = 0; b->entry && k < b->recents; k++) {
		if (!recent_there(b, b->recent[k]))
			continue;
		struct browser_entry *e = &b->entry[b->count];
		char dir[BROWSER_PATH];
		split(b->recent[k], dir, sizeof dir, e->name, sizeof e->name);
		struct stat st;
		if (stat(b->recent[k], &st) == 0) {
			e->dir = S_ISDIR(st.st_mode);
			e->size = S_ISREG(st.st_mode) ? (uint64_t)st.st_size : 0;
		}
		e->full = strdup(b->recent[k]);
		if (e->full)
			b->count++;
	}
}

/* ---- opening ----------------------------------------------------------------------- */

/* `name`, or "name 2.ext", "name 3.ext" ... if there's a file of that name in `dir` */
static void unique_name(char *name, size_t size, const char *dir)
{
	char path[BROWSER_PATH + BROWSER_NAME + 2], stem[BROWSER_NAME], ext[BROWSER_NAME] = "";
	snprintf(stem, sizeof stem, "%s", name);
	char *dot = strrchr(stem, '.');
	if (dot && dot != stem) {
		snprintf(ext, sizeof ext, "%s", dot);
		*dot = '\0';
	}
	for (unsigned n = 2; n < 1000; n++) {
		char next[2 * BROWSER_NAME + 16];
		if (join(path, sizeof path, dir, name) && access(path, F_OK) != 0)
			return;
		int len = snprintf(next, sizeof next, "%s %u%s", stem, n, ext);
		if (len < 0 || (size_t)len >= size)
			return;                         /* (no name that fits: it's left as it was) */
		memcpy(name, next, (size_t)len + 1);
	}
}

struct browser *browser_open(const struct browser_request *rq)
{
	struct browser *b = calloc(1, sizeof *b);
	if (!b)
		return NULL;
	b->kind = rq->kind;
	b->existing_ok = rq->existing_ok;
	snprintf(b->message, sizeof b->message, "%s", rq->message ? rq->message : "");
	snprintf(b->button, sizeof b->button, "%s", rq->button ? rq->button : "Choose");
	b->selected = -1;
	b->state = BROWSER_OPEN;
	for (unsigned k = 0; rq->recent && k < rq->recents && b->recents < BROWSER_RECENTS; k++)
		if (rq->recent[k] && rq->recent[k][0] && strlen(rq->recent[k]) < BROWSER_PATH)
			memcpy(b->recent[b->recents++], rq->recent[k], strlen(rq->recent[k]) + 1);
	build_places(b, rq);
	const char *home = home_folder();
	bool there = false;
	if (rq->start && rq->start[0]) {
		char path[BROWSER_PATH];
		there = normalize(path, sizeof path, home ? home : "/", rq->start) && browser_go(b, path);
	}
	if (!there && !(home && enter(b, home, NULL)) && !enter(b, "/", NULL))
		say(b, "Can't read any folder.");
	b->error[0] = there ? b->error[0] : '\0';
	if (rq->kind == BROWSER_SAVE && rq->name) {
		if (!b->name[0]) {
			snprintf(b->name, sizeof b->name, "%s", rq->name);
			if (!rq->existing_ok)           /* (a name that's there is what's wanted, then) */
				unique_name(b->name, sizeof b->name, b->dir);
		}
	}
	return b;
}

void browser_free(struct browser *b)
{
	if (!b)
		return;
	free_entries(b);
	free(b->result);
	free(b);
}

/* ---- navigating -------------------------------------------------------------------- */

bool browser_go(struct browser *b, const char *text)
{
	char path[BROWSER_PATH];
	struct stat st;
	if (!normalize(path, sizeof path, b->dir[0] ? b->dir : "/", text)) {
		say(b, "That path is too long.");
		return false;
	}
	if (stat(path, &st)) {
		say(b, "\"%s\": %s.", text, strerror(errno));
		return false;
	}
	if (S_ISDIR(st.st_mode))
		return enter(b, path, NULL);
	if (b->kind == BROWSER_FOLDER) {
		say(b, "\"%s\" isn't a folder.", path);
		return false;
	}
	char dir[BROWSER_PATH], name[BROWSER_NAME];
	split(path, dir, sizeof dir, name, sizeof name);
	if (!enter(b, dir, name))
		return false;
	if (b->kind == BROWSER_SAVE)
		snprintf(b->name, sizeof b->name, "%s", name);
	return true;
}

void browser_up(struct browser *b)
{
	char dir[BROWSER_PATH], name[BROWSER_NAME];
	if (b->recent_view || !strcmp(b->dir, "/"))
		return;
	split(b->dir, dir, sizeof dir, name, sizeof name);
	enter(b, dir, name);                    /* (the one it came out of is selected) */
}

void browser_place(struct browser *b, unsigned k)
{
	if (k < b->places)
		enter(b, b->place[k].path, NULL);
}

bool browser_refresh(struct browser *b)
{
	if (b->recent_view) {
		browser_recent(b);
		return true;
	}
	char name[BROWSER_NAME] = "";
	if (b->selected >= 0 && (unsigned)b->selected < b->count)
		snprintf(name, sizeof name, "%s", b->entry[b->selected].name);
	char dir[BROWSER_PATH];
	snprintf(dir, sizeof dir, "%s", b->dir);
	return enter(b, dir, name[0] ? name : NULL);
}

void browser_hidden(struct browser *b, bool show)
{
	if (b->show_hidden == show)
		return;
	b->show_hidden = show;
	browser_refresh(b);
}

bool browser_new_folder(struct browser *b, const char *name)
{
	char why[160], path[BROWSER_PATH];
	if (b->recent_view) {
		say(b, "Open a folder first.");
		return false;
	}
	if (!browser_name_ok(name, why, sizeof why)) {
		say(b, "%s", why);
		return false;
	}
	if (!join(path, sizeof path, b->dir, name)) {
		say(b, "That path is too long.");
		return false;
	}
	if (mkdir(path, 0777)) {
		say(b, "Can't make the folder \"%s\": %s.", name, strerror(errno));
		return false;
	}
	return enter(b, path, NULL);
}

/* ---- the selection ----------------------------------------------------------------- */

void browser_select(struct browser *b, int index)
{
	b->error[0] = '\0';
	if (index < 0 || (unsigned)index >= b->count) {
		b->selected = -1;
		return;
	}
	const struct browser_entry *e = &b->entry[index];
	if (b->kind == BROWSER_FOLDER && !e->dir)       /* (a file can't be what's chosen) */
		return;
	b->selected = index;
	if (b->kind == BROWSER_SAVE && !e->dir && !b->recent_view)
		snprintf(b->name, sizeof b->name, "%s", e->name);
}

void browser_move(struct browser *b, int delta)
{
	if (!b->count)
		return;
	int at = b->selected, last = (int)b->count - 1;
	int step = delta < 0 ? -1 : 1;
	if (at < 0) {
		at = delta > 0 ? 0 : last;
		delta -= step;
	}
	for (; delta && at + step >= 0 && at + step <= last; delta -= step)
		at += step;
	/* (over the files that can't be chosen, in a folder's) */
	while (b->kind == BROWSER_FOLDER && at >= 0 && at <= last && !b->entry[at].dir)
		at -= step;
	if (at >= 0 && at <= last)
		browser_select(b, at);
}

bool browser_find(struct browser *b, const char *prefix)
{
	size_t n = strlen(prefix);
	for (unsigned k = 0; n && k < b->count; k++)
		if (!strncasecmp(b->entry[k].name, prefix, n) && (b->kind != BROWSER_FOLDER || b->entry[k].dir)) {
			browser_select(b, (int)k);
			return true;
		}
	return false;
}

/* ---- choosing ---------------------------------------------------------------------- */

static bool save_target(const struct browser *b, char *out, size_t size)
{
	return !b->recent_view && browser_name_ok(b->name, NULL, 0) && join(out, size, b->dir, b->name);
}

bool browser_asks_replace(const struct browser *b)
{
	char target[BROWSER_PATH];
	return b->kind == BROWSER_SAVE && b->replace_for[0] && save_target(b, target, sizeof target) &&
	       !strcmp(target, b->replace_for);
}

bool browser_can_choose(const struct browser *b)
{
	switch (b->kind) {
	case BROWSER_FILE:
		return b->selected >= 0;
	case BROWSER_FOLDER:
		return b->recent_view ? b->selected >= 0 : true;
	case BROWSER_SAVE:
		return !b->recent_view && browser_name_ok(b->name, NULL, 0);
	}
	return false;
}

const char *browser_button(const struct browser *b)
{
	if (browser_asks_replace(b))
		return "Replace";
	if (b->kind == BROWSER_FILE && !b->recent_view && b->selected >= 0 && b->entry[b->selected].dir)
		return "Open";
	return b->button;
}

static void chosen(struct browser *b, const char *path)
{
	free(b->result);
	b->result = strdup(path);
	b->state = b->result ? BROWSER_CHOSEN : BROWSER_CANCELLED;
}

void browser_choose(struct browser *b)
{
	char path[BROWSER_PATH];
	if (!browser_can_choose(b))
		return;
	b->error[0] = '\0';
	if (b->kind == BROWSER_SAVE) {
		struct stat st;
		if (!save_target(b, path, sizeof path)) {
			say(b, "That path is too long.");
			return;
		}
		if (stat(path, &st) == 0) {
			if (S_ISDIR(st.st_mode)) {
				say(b, "There's a folder called \"%s\" already.", b->name);
				return;
			}
			if (!b->existing_ok && !browser_asks_replace(b)) {
				snprintf(b->replace_for, sizeof b->replace_for, "%s", path);
				return;
			}
		}
		if (access(b->dir, W_OK | X_OK)) {
			say(b, "Can't save in \"%s\": %s.", b->dir, strerror(errno));
			return;
		}
		chosen(b, path);
		return;
	}
	const struct browser_entry *e = b->selected >= 0 ? &b->entry[b->selected] : NULL;
	if (e && b->recent_view) {
		chosen(b, e->full);
		return;
	}
	if (e && !join(path, sizeof path, b->dir, e->name)) {
		say(b, "That path is too long.");
		return;
	}
	if (b->kind == BROWSER_FILE && e->dir) {
		enter(b, path, NULL);
		return;
	}
	chosen(b, e ? path : b->dir);
}

void browser_open_entry(struct browser *b, int index)
{
	if (index < 0 || (unsigned)index >= b->count)
		return;
	const struct browser_entry *e = &b->entry[index];
	if (b->recent_view || !e->dir) {
		if (b->kind == BROWSER_FOLDER && !b->recent_view)
			return;                         /* (a file isn't a folder to choose) */
		browser_select(b, index);
		browser_choose(b);
		return;
	}
	char path[BROWSER_PATH];
	if (join(path, sizeof path, b->dir, e->name))
		enter(b, path, NULL);
}

void browser_cancel(struct browser *b)
{
	b->state = BROWSER_CANCELLED;
}

char *browser_take(struct browser *b)
{
	char *path = b->result;
	b->result = NULL;
	return path;
}
