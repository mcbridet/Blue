#include "launcher.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "disk.h"
#include "floppy.h"
#include "hfsplus.h"
#include "machinecfg.h"
#include "net.h"
#include "oldworld.h"
#include "say.h"
#include "serial.h"
#include "usbhost.h"
#include "welcome.h"

_Static_assert(UI_LAUNCH_SERIAL_PATH == SERIAL_PATH, "the UI's serial device is the serial port's");

#define NO_CHOOSER "This computer has no file chooser to ask with (Blue uses zenity's or kdialog's): drop it on this " \
		   "window instead."

/* ---- showing the machine -------------------------------------------------------------- */

/* A path's last name, without trailing slashes ("" for "/") */
static void name_of(const char *path, char *out, size_t size)
{
	size_t n = strlen(path), start;
	while (n > 1 && path[n - 1] == '/')
		n--;
	for (start = n; start > 0 && path[start - 1] != '/';)
		start--;
	snprintf(out, size, "%.*s", (int)(n - start), path + start);
}

/* The folder a path is in, as it's shown: the home folder as ~ */
static void parent_of(const char *path, char *out, size_t size)
{
	char whole[SETTINGS_PATH];
	size_t n = strlen(path);
	snprintf(whole, sizeof whole, "%s", path);
	while (n > 1 && whole[n - 1] == '/')
		whole[--n] = '\0';
	char *slash = strrchr(whole, '/');
	if (!slash) {
		out[0] = '\0';
		return;
	}
	if (slash == whole)
		slash[1] = '\0';
	else
		*slash = '\0';
	const char *home = getenv("HOME");
	size_t h = home ? strlen(home) : 0;
	if (h > 1 && !strncmp(whole, home, h) && (!whole[h] || whole[h] == '/'))
		snprintf(out, size, "~%s", whole + h);
	else
		snprintf(out, size, "%s", whole);
}

static bool is_dir(const char *path)
{
	struct stat st;
	return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

/* What the window shows of an image (or of a folder, with `folder`): its name, where it is, and whether it's there */
static void show_item(struct ui_launch_item *it, bool cdrom, const char *path, bool folder)
{
	memset(it, 0, sizeof *it);
	it->cdrom = cdrom;
	if (!path[0])
		return;
	name_of(path, it->name, sizeof it->name);
	parent_of(path, it->where, sizeof it->where);
	it->missing = folder ? !is_dir(path) : access(path, R_OK) != 0;
}

/* A switch of the machine's: a line of the settings (-1: none, the option as it is without), or NVRAM's, a path */
static int8_t switch_get(const struct settings_machine *m, enum ui_launch_switch which)
{
	switch (which) {
	case UI_SWITCH_INTEGER_SCALE: return m->integer_scale;
	case UI_SWITCH_STATUS_BAR: return m->status_bar;
	case UI_SWITCH_SEAMLESS: return m->seamless;
	case UI_SWITCH_SWAP_OPTION_COMMAND: return m->swap_option_command == 1;
	case UI_SWITCH_NET: return m->net;
	case UI_SWITCH_MODEM: return m->modem;
	case UI_SWITCH_SOUND: return m->sound;
	case UI_SWITCH_GPU: return m->gpu;
	case UI_SWITCH_G4: return m->g4 == 1;
	case UI_SWITCH_FAST_START: return m->fast_start;
	case UI_SWITCH_IDLE_SLEEP: return m->idle_sleep;
	case UI_SWITCH_JIT: return m->jit;
	case UI_SWITCH_FAST_MEMORY: return m->fast_memory;
	case UI_SWITCH_LOOP_OPTIMISATION: return m->loop_optimisation;
	case UI_SWITCH_OLD_WORLD: return m->old_world == 1;
	case UI_SWITCH_BOOT_FLOPPY: return m->boot_floppy;
	case UI_SWITCH_NVRAM: return m->nvram[0] != '\0';
	default: return -1;
	}
}

static void switch_set(struct settings_machine *m, enum ui_launch_switch which, bool on)
{
	switch (which) {
	case UI_SWITCH_INTEGER_SCALE: m->integer_scale = on; break;
	case UI_SWITCH_STATUS_BAR: m->status_bar = on; break;
	case UI_SWITCH_SEAMLESS: m->seamless = on; break;
	case UI_SWITCH_SWAP_OPTION_COMMAND: m->swap_option_command = on; break;
	case UI_SWITCH_NET: m->net = on; break;
	case UI_SWITCH_MODEM: m->modem = on; break;
	case UI_SWITCH_SOUND: m->sound = on; break;
	case UI_SWITCH_GPU: m->gpu = on; break;
	case UI_SWITCH_G4: m->g4 = on; break;
	case UI_SWITCH_FAST_START: m->fast_start = on; break;
	case UI_SWITCH_IDLE_SLEEP: m->idle_sleep = on; break;
	case UI_SWITCH_JIT: m->jit = on; break;
	case UI_SWITCH_FAST_MEMORY: m->fast_memory = on; break;
	case UI_SWITCH_LOOP_OPTIMISATION: m->loop_optimisation = on; break;
	case UI_SWITCH_OLD_WORLD:
		m->old_world = on;
		if (!on)
			m->boot_floppy = false;
		break;
	case UI_SWITCH_BOOT_FLOPPY: m->boot_floppy = on; break;
	default: break;
	}
}

/* ... as the window shows it: without a line, a switch is on, but for whole-number scaling and seamless mode */
static bool switch_on(const struct settings_machine *m, enum ui_launch_switch which)
{
	int8_t v = switch_get(m, which);
	return v < 0 ? (which != UI_SWITCH_INTEGER_SCALE && which != UI_SWITCH_SEAMLESS) : v != 0;
}

bool launcher_switch(const struct launcher *l, enum ui_launch_switch which)
{
	if (which == UI_SWITCH_MIC)
		return !l->file->mic_off;
	if (which == UI_SWITCH_RIGHT_CLICK)
		return !l->file->right_click_off;
	if (which == UI_SWITCH_SKIP_LAUNCHER)
		return l->file->skip_launcher;
	return switch_on(&l->file->machine, which);
}

/* For a missing startup file or phone book, say which page can fix it. */
static bool all_there(const struct settings_machine *m, char *name, size_t size, const char **page)
{
	*page = NULL;
	for (unsigned k = 0; k < m->drives; k++) {
		if (m->drive[k].path[0] && access(m->drive[k].path, R_OK)) {
			name_of(m->drive[k].path, name, size);
			return false;
		}
	}
	for (unsigned k = 0; k < m->floppies; k++) {
		if (access(m->floppy[k], R_OK)) {
			name_of(m->floppy[k], name, size);
			return false;
		}
	}
	if (m->share[0] && !is_dir(m->share)) {
		name_of(m->share, name, size);
		return false;
	}
	const char *files[UI_FILES] = { m->rom, NULL, m->phonebook, m->old_world == 1 ? m->enabler : NULL };
	for (unsigned k = 0; k < UI_FILES; k++) {
		if (files[k] && files[k][0] && access(files[k], R_OK)) {
			name_of(files[k], name, size);
			*page = k == UI_FILE_PHONEBOOK ? "Modem" : "Mac & Startup";
			return false;
		}
	}
	return true;
}

/* Whether it can start, and what from (or why not): asked again when the drives change */
static void refresh(struct launcher *l)
{
	const struct settings_machine *m = &l->file->machine;
	char name[200];
	const char *page;
	bool missing = !all_there(m, name, sizeof name, &page);
	if (missing != l->missing) {
		l->missing = missing;
		l->check_due = true;
	}
	if (missing) {
		/* A missing auxiliary file doesn't stop us identifying the disk. */
		if (l->check_due) {
			l->early_version = 0;
			if (page && m->old_world == 1 && l->check)
				l->check(m, l->status, sizeof l->status, &l->early_version, l->arg);
			l->check_due = false;
		}
		l->can_start = false;
		snprintf(l->status, sizeof l->status, "\"%s\" isn't there: put it back, or %s%s.", name,
			 page ? "choose another or clear it in " : "take it out of the list", page ? page : "");
		return;
	}
	if (!l->check_due)
		return;
	l->check_due = false;
	l->early_version = 0;
	if (!m->drives && !m->boot_floppy) {
		l->can_start = false;
		snprintf(l->status, sizeof l->status,
			 "Nothing to start up from: add a disk with Mac OS on it, or a Mac OS CD.");
		return;
	}
	l->can_start = !l->check || l->check(m, l->status, sizeof l->status, &l->early_version, l->arg);
	if (m->old_world == 1 && !m->rom[0]) {
		l->can_start = false;
		snprintf(l->status, sizeof l->status, "Old World Mode needs a startup ROM. Choose patched Mac OS ROM 1.7.1.");
	}
	if (l->can_start && !l->status[0])
		snprintf(l->status, sizeof l->status, "Starts the Mac up.");
}

static void describe_devices(struct launcher *l, struct ui_launcher *out);

void launcher_describe(struct launcher *l, struct ui_launcher *out)
{
	const struct settings_machine *m = &l->file->machine;
	memset(out, 0, sizeof *out);
	out->drives = m->drives;
	for (unsigned k = 0; k < m->drives; k++) {
		struct ui_launch_item *it = &out->drive[k];
		struct stat st;
		show_item(it, m->drive[k].cdrom, m->drive[k].path, false);
		if (!it->cdrom && !it->missing && !stat(m->drive[k].path, &st) && S_ISREG(st.st_mode))
			it->size = (uint64_t)st.st_size;
		for (unsigned j = 0; l->running && j < l->running->drives; j++)
			it->busy |= !strcmp(l->running->drive[j].path, m->drive[k].path);
	}
	out->drives_full = m->drives + m->boot_floppy + (m->share[0] ? 1 : 0) >= UI_LAUNCH_DRIVES;
	out->floppies = m->floppies;
	for (unsigned k = 0; k < m->floppies; k++)
		show_item(&out->floppy[k], false, m->floppy[k], false);
	out->share = m->share[0] != '\0';
	show_item(&out->folder, false, m->share, true);
	out->ram_mb = m->ram_mb ? m->ram_mb : MACHINECFG_DEFAULT_RAM_MB;
	out->throttle_mhz = m->throttle_mhz;
	out->keyboard = m->keyboard ? m->keyboard : KEYBOARD_DEFAULT;
	out->scale = m->scale > 0 ? m->scale : 0;
	for (unsigned k = 0; k < UI_SWITCHES; k++)
		out->on[k] = switch_on(m, (enum ui_launch_switch)k);
	out->on[UI_SWITCH_MIC] = !l->file->mic_off;
	out->on[UI_SWITCH_RIGHT_CLICK] = !l->file->right_click_off;
	out->on[UI_SWITCH_SKIP_LAUNCHER] = l->file->skip_launcher;
	out->running = l->running != NULL;
	out->pending = l->running && machinecfg_restart_needed(l->running, m);
	if (out->pending && !l->status[0])      /* (a run says what it would start from once it would be started again) */
		l->check_due = true;
	refresh(l);
	if (m->old_world == 1)
		oldworld_enabler_hint(l->early_version, l->can_start && !m->enabler[0], out->enabler_hint, sizeof out->enabler_hint);
	out->gpu_disabled = !oldworld_rave(m->old_world == 1, l->early_version);
	out->can_start = l->can_start;
	snprintf(out->status, sizeof out->status, "%s", l->status);
	out->armed = l->armed;
	snprintf(out->news, sizeof out->news, "%s", l->news);
	say(out->disks, sizeof out->disks, "%s", l->disks);
	out->machines = settings_machine_count(l->file);
	snprintf(out->machine[0], sizeof out->machine[0], "%s", settings_machine_label(&l->file->machine));
	for (unsigned k = 1; k < out->machines; k++) {          /* (the others by name: an insertion sort) */
		const char *name = settings_machine_label(settings_machine_nth(l->file, k));
		unsigned at = k;
		while (at > 1 && strcasecmp(out->machine[at - 1], name) > 0) {
			memcpy(out->machine[at], out->machine[at - 1], sizeof out->machine[0]);
			at--;
		}
		snprintf(out->machine[at], sizeof out->machine[0], "%s", name);
	}
	out->machines_edit = !l->session && !l->running;
	for (unsigned k = 0; k < UI_RECENT_KINDS && k < SETTINGS_RECENTS; k++)     /* (those that are there still, that fit) */
		for (unsigned j = 0; j < l->file->recents[k] && out->recents[k] < UI_RECENTS; j++) {
			const char *path = l->file->recent[k][j];
			if (strlen(path) < UI_RECENT_PATH && access(path, F_OK) == 0)
				memcpy(out->recent[k][out->recents[k]++], path, strlen(path) + 1);
		}
	const char *files[UI_FILES] = { m->rom, m->nvram, m->phonebook, m->enabler };
	for (unsigned k = 0; k < UI_FILES; k++) {
		snprintf(out->file[k], sizeof out->file[k], "%s", files[k]);
		out->file_missing[k] = k != UI_FILE_NVRAM && (k != UI_FILE_ENABLER || m->old_world == 1) &&
				       files[k][0] && access(files[k], R_OK) != 0;
	}
	describe_devices(l, out);
	if (l->session) {
		snprintf(out->kept, sizeof out->kept,
			 "This run only: it was started with options, so the saved machine stays as it was.");
	} else if (l->path[0] && l->problem[0]) {
		say(out->kept, sizeof out->kept, "Not kept: %s", l->problem);
	} else if (l->path[0]) {
		char parent[SETTINGS_PATH], name[SETTINGS_PATH];
		parent_of(l->path, parent, sizeof parent);
		name_of(l->path, name, sizeof name);
		say(out->kept, sizeof out->kept, "Kept in %s/%s", parent, name);
	} else {
		snprintf(out->kept, sizeof out->kept, "Not kept: Blue has no place for its settings (no home folder)");
	}
}

/* ---- the machine ---------------------------------------------------------------------- */



static void directory_of(const char *path, char *out, size_t size)
{
	snprintf(out, size, "%s", path);
	char *slash = strrchr(out, '/');
	if (slash && slash != out)
		*slash = '\0';
	else if (!slash)
		snprintf(out, size, ".");
}

/* Where Blue keeps what it makes (the Mac's NVRAM, new disks), beside the settings' place */
static void places(struct launcher *l)
{
	char file[SETTINGS_PATH], dir[SETTINGS_PATH];
	if (!settings_default_path(file, sizeof file))
		return;
	directory_of(file, dir, sizeof dir);
	say(l->nvram, sizeof l->nvram, "%s/blue.nvram", dir);
	say(l->disks, sizeof l->disks, "%s/Disks", dir);
}

bool launcher_init(struct launcher *l, const char *option, launcher_check check, void *arg)
{
	memset(l, 0, sizeof *l);
	l->file = calloc(1, sizeof *l->file);
	if (!l->file)
		return false;
	l->owned = true;
	l->check = check;
	l->arg = arg;
	l->check_due = true;
	settings_init(l->file);
	settings_run_path(option, true, true, false, l->path, sizeof l->path);
	char err[1200];
	if (l->path[0] && settings_load(l->file, l->path, err, sizeof err)) {
		/* (a file that can't be read is left alone, not written over) */
		say(l->problem, sizeof l->problem, "%s", err);
		settings_init(l->file);
		l->path[0] = '\0';
	}
	if (l->path[0]) {
		char dir[SETTINGS_PATH];
		directory_of(l->path, dir, sizeof dir);
		say(l->nvram, sizeof l->nvram, "%s/blue.nvram", dir);
		say(l->disks, sizeof l->disks, "%s/Disks", dir);
	}
	/* a machine that was never chosen keeps Mac OS's own settings (its startup disk, say) */
	if (!settings_machine_given(&l->file->machine) && l->nvram[0])
		snprintf(l->file->machine.nvram, sizeof l->file->machine.nvram, "%s", l->nvram);
	return true;
}

void launcher_attach(struct launcher *l, struct settings *file, const char *path, bool session,
		     const struct settings_machine *running, launcher_check check, void *arg)
{
	memset(l, 0, sizeof *l);
	l->file = file;
	l->check = check;
	l->arg = arg;
	l->can_start = true;            /* (it's running: asked again when the drives change) */
	l->running = running;
	l->session = session;
	if (path)
		snprintf(l->path, sizeof l->path, "%s", path);
	places(l);
}

static void usb_close(struct launcher *l);

void launcher_free(struct launcher *l)
{
	usb_close(l);
	if (l->owned)
		free(l->file);
	l->file = NULL;
}

/* The settings, kept (what couldn't be is said in the window) */
static void keep(struct launcher *l)
{
	char err[1200];
	if (!l->path[0] || l->session)
		return;
	if (settings_save(l->file, l->path, err, sizeof err))
		say(l->problem, sizeof l->problem, "%s", err);
	else
		l->problem[0] = '\0';
}

enum add { ADDED, NO_ROOM, TOO_LONG };

static bool has_room(const struct settings_machine *m)
{
	return m->drives + m->boot_floppy + (m->share[0] ? 1 : 0) < SETTINGS_DRIVES;
}

static enum add add_drive(struct settings_machine *m, bool cdrom, const char *path)
{
	if (!has_room(m))
		return NO_ROOM;
	if (strlen(path) >= SETTINGS_PATH)
		return TOO_LONG;
	struct settings_drive *d = &m->drive[m->drives++];
	d->cdrom = cdrom;
	memcpy(d->path, path, strlen(path) + 1);
	return ADDED;
}

/* Why a drive wasn't added, or NULL */
static const char *why_not(const struct settings_machine *m, enum add result)
{
	if (result == NO_ROOM)
		return m->share[0] ? "The Mac has eight drives, and the shared folder is one of them: take one away first." :
				     "The Mac has eight drives: take one away first.";
	if (result == TOO_LONG)
		return "That file's path is too long for Blue's settings.";
	return NULL;
}

/* Makes the machine's paths whole (so that it starts the same from wherever Blue is started next) */
static const char *whole(struct settings_machine *m)
{
	return settings_machine_absolute(m) ? NULL : "That path is too long for Blue's settings.";
}

/* A folder and those above it, made if need be */
static int make_folders(const char *dir)
{
	char path[SETTINGS_PATH];
	snprintf(path, sizeof path, "%s", dir);
	for (char *p = path + 1;; p++) {
		if (*p == '/' || !*p) {
			char c = *p;
			*p = '\0';
			if (mkdir(path, 0755) && errno != EEXIST)
				return -1;
			*p = c;
			if (!c)
				return 0;
		}
	}
}

/*
 * A new disk image `mb` MB in size (HFS+ with `extended`, else HFS) at `chosen`, or where Blue keeps them if
 * there's none; added as a drive
 */
static const char *new_disk(struct launcher *l, int mb, bool extended, const char *chosen)
{
	static char message[SETTINGS_PATH + 200];
	struct settings_machine *m = &l->file->machine;
	char path[SETTINGS_PATH];
	if (mb < 1 || (uint64_t)mb << 20 > DISK_MAX_SIZE)
		return NULL;
	if (extended && (uint64_t)mb << 20 < DISK_MIN_HFSPLUS)
		return "A Mac OS Extended disk is 20 MB or more.";
	if (!has_room(m))
		return why_not(m, NO_ROOM);
	if (chosen) {
		struct stat st;
		if (strlen(chosen) >= sizeof path)
			return why_not(m, TOO_LONG);
		snprintf(path, sizeof path, "%s", chosen);
		if (stat(path, &st) == 0 && S_ISREG(st.st_mode))
			unlink(path);           /* (the chooser asked whether to replace it) */
	} else {
		if (!l->disks[0])
			return NO_CHOOSER;
		if (make_folders(l->disks)) {
			snprintf(message, sizeof message, "Blue can't make the folder %s for new disks: %s.", l->disks,
				 strerror(errno));
			return message;
		}
		for (unsigned n = 1;; n++) {
			if (n > 99)
				return "There are too many disk images in Blue's folder for new ones.";
			if (n == 1)
				say(path, sizeof path, "%s/Macintosh HD.img", l->disks);
			else
				say(path, sizeof path, "%s/Macintosh HD %u.img", l->disks, n);
			if (access(path, F_OK))
				break;
		}
	}
	if (disk_create(path, (uint64_t)mb << 20, "Macintosh HD", extended)) {
		snprintf(message, sizeof message, "Blue couldn't make the disk image %s (the terminal says why).", path);
		return message;
	}
	enum add result = add_drive(m, false, path);
	l->check_due = true;
	const char *msg = why_not(m, result);
	return msg ? msg : whole(m);
}

/* Drive `index`'s disk image made `mb` MB, and its volume with it (disk_grow()) */
static const char *resize_disk(struct launcher *l, int index, int mb)
{
	static char message[SETTINGS_PATH + 600];
	const struct settings_machine *m = &l->file->machine;
	char name[256], why[400];
	if (index < 0 || (unsigned)index >= m->drives || m->drive[index].cdrom || mb < 1)
		return NULL;
	const char *path = m->drive[index].path;
	name_of(path, name, sizeof name);
	for (unsigned k = 0; l->running && k < l->running->drives; k++)
		if (!strcmp(l->running->drive[k].path, path)) {
			snprintf(message, sizeof message, "%s can't be made bigger while the Mac has it: shut down, and "
				 "resize it before Blue starts the Mac again.", name);
			return message;
		}
	if (disk_grow(path, (uint64_t)mb << 20, false, why, sizeof why)) {
		snprintf(message, sizeof message, "%s can't be made bigger: %s.", name, why);
		return message;
	}
	l->check_due = true;
	return NULL;
}

/* A path as typed, as a whole one: ~ is the home folder, and another that doesn't start with a slash is from where Blue is */
static bool expand(char *out, size_t size, const char *in)
{
	const char *home = getenv("HOME");
	int n;
	if (in[0] == '~' && (!in[1] || in[1] == '/') && home && home[0]) {
		n = snprintf(out, size, "%s%s", home, in + 1);
	} else if (in[0] == '/') {
		n = snprintf(out, size, "%s", in);
	} else {
		char here[SETTINGS_PATH];
		if (!getcwd(here, sizeof here))
			return false;
		n = snprintf(out, size, "%s/%s", here, in);
	}
	return n >= 0 && (size_t)n < size;
}

/*
 * A path chosen: the ROM, enabler or phone book, which are there, or the file Mac OS's settings
 * are kept in, which needs only a folder to be in (an empty path: none). Else why not.
 */
static const char *set_file(struct launcher *l, int which, const char *text)
{
	static char problem[SETTINGS_PATH + 100];
	struct settings_machine *m = &l->file->machine;
	char *fields[UI_FILES] = { m->rom, m->nvram, m->phonebook, m->enabler };
	char *field = fields[which];
	char path[SETTINGS_PATH], dir[SETTINGS_PATH], name[SETTINGS_PATH];
	struct stat st;
	while (*text == ' ')
		text++;
	size_t n = strlen(text);
	while (n && text[n - 1] == ' ')
		n--;
	if (!n) {
		field[0] = '\0';
		return NULL;
	}
	char typed[SETTINGS_PATH];
	if (n >= sizeof typed)
		return "That path is too long.";
	memcpy(typed, text, n);
	typed[n] = '\0';
	if (!expand(path, sizeof path, typed))
		return "That path is too long.";
	const bool there = stat(path, &st) == 0;
	if (which == UI_FILE_NVRAM) {
		if (there && S_ISDIR(st.st_mode))
			return "That's a folder: choose a file to keep Mac OS's settings in.";
		directory_of(path, dir, sizeof dir);
		if (!is_dir(dir))
			return "The folder for that file isn't there.";
	} else if (!there || !S_ISREG(st.st_mode)) {
		name_of(path, name, sizeof name);
		snprintf(problem, sizeof problem, there ? "\"%s\" isn't a file." : "\"%s\" isn't there.", name);
		return problem;
	}
	memcpy(field, path, strlen(path) + 1);
	return NULL;
}

/* ---- machines -------------------------------------------------------------------------- */

/* `name` without the spaces round it */
static void trimmed(char *out, size_t size, const char *name)
{
	while (*name == ' ')
		name++;
	size_t n = strlen(name);
	while (n && name[n - 1] == ' ')
		n--;
	snprintf(out, size, "%.*s", (int)n, name);
}

/*
 * Where a machine's Mac OS settings (NVRAM) go, if it's to have them: beside the first's (the settings' folder), in
 * a file of the machine's name that isn't there yet. "" if there's no place.
 */
static void own_nvram(const struct launcher *l, const char *name, char *out, size_t size)
{
	char folder[SETTINGS_PATH], safe[SETTINGS_NAME];
	out[0] = '\0';
	if (!l->nvram[0])
		return;
	directory_of(l->nvram, folder, sizeof folder);
	snprintf(safe, sizeof safe, "%s", name);
	for (char *p = safe; *p; p++)
		if ((unsigned char)*p < 0x20 || strchr("/\\:*?\"<>|", *p))
			*p = '_';
	for (unsigned n = 1; n < 100; n++) {
		if (n == 1)
			say(out, size, "%s/%s.nvram", folder, safe);
		else
			say(out, size, "%s/%s %u.nvram", folder, safe, n);
		if (access(out, F_OK))
			return;
	}
	out[0] = '\0';
}

/* A copy of a file, if it's there (a duplicated machine's NVRAM: its own to change) */
static void copy_file(const char *from, const char *to)
{
	FILE *in = fopen(from, "rb"), *out = in ? fopen(to, "wb") : NULL;
	char buf[8192];
	size_t n;
	while (in && out && (n = fread(buf, 1, sizeof buf, in)) > 0)
		fwrite(buf, 1, n, out);
	if (in)
		fclose(in);
	if (out)
		fclose(out);
}

/* One of the machines asked for: the one chosen is changed (or another is); else why not */
static const char *machine_op(struct launcher *l, enum ui_launch_what what, const char *text)
{
	static char why[200];
	struct settings *f = l->file;
	char name[SETTINGS_NAME];
	trimmed(name, sizeof name, text ? text : "");
	if (l->session)
		return "A run started with options has only the machine those options make.";
	if (l->running)
		return "The machine is chosen before the Mac starts, in the launcher.";
	switch (what) {
	case UI_LAUNCH_MACHINE_SWITCH: {
		int k = settings_machine_find(f, name);
		if (k < 0)
			return "There's no machine called that.";
		if (k > 0)
			settings_machine_choose(f, (unsigned)k);
		break;
	}
	case UI_LAUNCH_MACHINE_NEW:
	case UI_LAUNCH_MACHINE_DUPLICATE: {
		struct settings_machine *made = malloc(sizeof *made);
		if (!made)
			return "Blue is out of memory.";
		if (what == UI_LAUNCH_MACHINE_NEW)
			settings_machine_init(made);
		else
			*made = f->machine;
		snprintf(made->name, sizeof made->name, "%s", name);
		if (what == UI_LAUNCH_MACHINE_NEW || f->machine.nvram[0]) {
			own_nvram(l, name, made->nvram, sizeof made->nvram);
			if (what == UI_LAUNCH_MACHINE_DUPLICATE && made->nvram[0])
				copy_file(f->machine.nvram, made->nvram);
		}
		bool added = settings_machine_add(f, made, why, sizeof why);
		free(made);
		if (!added)
			return why;
		settings_machine_choose(f, (unsigned)settings_machine_find(f, name));
		break;
	}
	case UI_LAUNCH_MACHINE_RENAME:
		if (!settings_machine_rename(f, 0, name, why, sizeof why))
			return why;
		break;
	case UI_LAUNCH_MACHINE_DELETE: {
		if (!f->spares)
			return "It's the only machine: there's none to be the machine instead.";
		unsigned first = 1;             /* (the first of the others by name becomes the one chosen) */
		for (unsigned k = 2; k <= f->spares; k++)
			if (strcasecmp(f->spare[k - 1].name, f->spare[first - 1].name) < 0)
				first = k;
		settings_machine_choose(f, first);
		settings_machine_remove(f, first);      /* (what was chosen is in its place) */
		break;
	}
	default:
		break;
	}
	l->check_due = true;
	return NULL;
}

/* ---- Network, Modem and USB & Serial: forwarded ports, the modem's address, USB devices ---------------------- */

/* Settings can stage a mode change while a different mode is running. */
static bool usb_disabled(const struct launcher *l)
{
	return !oldworld_usb(l->file->machine.old_world == 1, l->check_due || !l->can_start ? 0 : l->early_version) ||
	       (l->running && !oldworld_usb(l->running->old_world == 1, l->running_version));
}

/* The rows of the USB list: the host's devices (those the Mac connects marked), then the Mac's that aren't plugged in */
static void describe_usb(struct launcher *l, struct ui_launcher *out)
{
	const struct settings_machine *m = &l->file->machine;
	bool matched[SETTINGS_USBS] = { false };
	out->usbs_saved = m->usbs;
	snprintf(out->usb_why, sizeof out->usb_why, "%s", l->usb_why);
	for (unsigned k = 0; k < l->usbs && out->usbs < UI_LAUNCH_USBS; k++) {
		const struct usbhost_info *i = &l->usb[k].info;
		struct ui_launch_usb *u = &out->usb[out->usbs++];
		char vidpid[SETTINGS_USB_SPEC];
		snprintf(vidpid, sizeof vidpid, "%04x:%04x", i->vendor, i->product);
		int at = settings_usb_find(m, vidpid);
		if (at < 0)
			at = settings_usb_find(m, i->id);
		u->present = true;
		u->saved = at >= 0;
		if (at >= 0)
			matched[at] = true;
		snprintf(u->spec, sizeof u->spec, "%s", at >= 0 ? m->usb[at].spec : vidpid);
		snprintf(u->name, sizeof u->name, "%s", i->name[0] ? i->name : "(no name)");
		snprintf(u->about, sizeof u->about, "%s, %s", vidpid, usbhost_speed_name(i->speed));
		u->connected = l->usb[k].connected;
		u->password = i->held && !i->keyboard && geteuid() != 0;
		if (!u->saved && !usbhost_keyboard_refused(i, u->why_not, sizeof u->why_not) && m->usbs >= SETTINGS_USBS)
			snprintf(u->why_not, sizeof u->why_not, "The Mac has two USB ports, and two devices are chosen already: "
				 "take one away first");
	}
	for (unsigned k = 0; k < m->usbs && out->usbs < UI_LAUNCH_USBS; k++) {
		if (matched[k])
			continue;
		struct ui_launch_usb *u = &out->usb[out->usbs++];
		u->saved = true;
		snprintf(u->spec, sizeof u->spec, "%s", m->usb[k].spec);
		snprintf(u->name, sizeof u->name, "%s", m->usb[k].name[0] ? m->usb[k].name : m->usb[k].spec);
	}
}

static void describe_devices(struct launcher *l, struct ui_launcher *out)
{
	const struct settings_machine *m = &l->file->machine;
	out->forwards = m->forwards;
	for (unsigned k = 0; k < m->forwards; k++) {
		const struct settings_forward *f = &m->forward[k];
		out->forward[k].udp = f->udp;
		snprintf(out->forward[k].address, sizeof out->forward[k].address, "%s", f->address);
		out->forward[k].host_port = f->host_port;
		out->forward[k].guest_port = f->guest_port;
	}
	snprintf(out->modem_listen, sizeof out->modem_listen, "%s", m->modem_listen);
	say(out->serial, sizeof out->serial, "%s", m->serial);
	out->serials = l->serials;
	memcpy(out->serial_name, l->serial_name, sizeof out->serial_name);
	out->usb_disabled = usb_disabled(l);
	if (!out->usb_disabled)
		describe_usb(l, out);
	if (!l->net_looked) {
		l->net_ok = net_available(l->net_why, sizeof l->net_why);
		l->net_looked = true;
	}
	if (!l->net_ok)
		snprintf(out->net_info, sizeof out->net_info, "The Mac's network needs libslirp, which Blue can't load: %s.",
			 l->net_why);
	else if (!switch_on(m, UI_SWITCH_NET))
		snprintf(out->net_info, sizeof out->net_info,
			 "The network is off for this Mac (Settings): nothing is behind its Ethernet, and forwarded ports do nothing.");
	else
		snprintf(out->net_info, sizeof out->net_info,
			 "Mac OS gets " NET_GUEST_ADDRESS " by DHCP. It sees your computer as " NET_GATEWAY_ADDRESS ", and "
			 NET_DNS_ADDRESS " answers DNS.");
	out->net_problem = !l->net_ok || !switch_on(m, UI_SWITCH_NET);
}

/* The launcher's own libusb lists the host's devices, started when first wanted (and let go of before a Mac starts) */
static unsigned own_usb_list(void *arg, struct launcher_usb *out, unsigned max, char *why, size_t why_size)
{
	struct launcher *l = arg;
	struct usbhost_info info[UI_LAUNCH_USBS];
	if (!l->usb_own) {
		l->usb_own = usbhost_start(why, why_size);
		if (!l->usb_own)
			return 0;
	}
	unsigned n = usbhost_list(l->usb_own, info, max < UI_LAUNCH_USBS ? max : UI_LAUNCH_USBS);
	if (n > max)
		n = max;
	for (unsigned k = 0; k < n; k++)
		out[k] = (struct launcher_usb){ .info = info[k] };
	return n;
}

static void usb_close(struct launcher *l)
{
	if (l->usb_own)
		usbhost_stop(l->usb_own);
	l->usb_own = NULL;
}

void launcher_usb_source(struct launcher *l, launcher_usb_list list, void *arg)
{
	l->usb_list = list;
	l->usb_arg = arg;
}

static void usb_refresh(struct launcher *l)
{
	const unsigned room = UI_LAUNCH_USBS - SETTINGS_USBS;           /* (and room for the Mac's that aren't plugged in) */
	l->usbs = 0;
	l->usb_why[0] = '\0';
	l->usbs = l->usb_list ? l->usb_list(l->usb_arg, l->usb, room, l->usb_why, sizeof l->usb_why) :
				own_usb_list(l, l->usb, room, l->usb_why, sizeof l->usb_why);
	if (l->usbs > room)
		l->usbs = room;
	if (!l->usbs && !l->usb_why[0])
		snprintf(l->usb_why, sizeof l->usb_why, "No USB devices are plugged in to your computer.");
}

/* A port forwarded to the Mac, typed ("tcp 8080 80"): kept if it's one that can be and is free on the host; else why not */
static const char *forward_add(struct launcher *l, const char *text)
{
	static char why[300];
	struct settings_forward f;
	struct net_forward n;
	if (!settings_forward_parse(text, &f, why, sizeof why) || !settings_forward_add(&l->file->machine, &f, why, sizeof why))
		return why;
	/* (settings_forward_add() has kept it: taken back if the host can't have the port) */
	if (!machinecfg_forward_net(&f, &n) || !net_forward_check(&n, why, sizeof why)) {
		settings_forward_remove(&l->file->machine, l->file->machine.forwards - 1);
		return why[0] ? why : "That isn't an address of this computer's.";
	}
	return NULL;
}

/* The address the modem answers calls on, typed ("" for none) */
static const char *modem_listen(struct launcher *l, const char *text)
{
	static char why[200];
	char spec[SETTINGS_LISTEN + 8];
	while (*text == ' ')
		text++;
	snprintf(spec, sizeof spec, "%s", text);
	size_t n = strlen(spec);
	while (n && spec[n - 1] == ' ')
		spec[--n] = '\0';
	if (spec[0] && !settings_listen_ok(spec, why, sizeof why))
		return why;
	say(l->file->machine.modem_listen, sizeof l->file->machine.modem_listen, "%s", spec);
	return NULL;
}

/* The host's serial devices, listed again for USB & Serial */
static void serial_refresh(struct launcher *l)
{
	static char names[UI_LAUNCH_SERIALS][SERIAL_PATH];
	l->serials = serial_list(names, UI_LAUNCH_SERIALS);
	for (unsigned k = 0; k < l->serials; k++)
		say(l->serial_name[k], sizeof l->serial_name[k], "%s", names[k]);
}

/* The host device the Mac's serial port is on, typed or chosen ("" for none) */
static const char *serial_set(struct launcher *l, const char *text)
{
	static char why[200];
	char spec[SETTINGS_SERIAL + 8];
	while (*text == ' ')
		text++;
	say(spec, sizeof spec, "%s", text);
	size_t n = strlen(spec);
	while (n && spec[n - 1] == ' ')
		spec[--n] = '\0';
	if (spec[0] && !serial_spec_ok(spec, why, sizeof why))
		return why;
	say(l->file->machine.serial, sizeof l->file->machine.serial, "%s", spec);
	return NULL;
}

/* A USB device the Mac connects at startup, or doesn't any longer (`spec` is a row's) */
static const char *usb_set(struct launcher *l, const char *spec, bool on)
{
	static char why[200];
	struct settings_machine *m = &l->file->machine;
	if (!on) {
		settings_usb_remove(m, spec);
		return NULL;
	}
	const char *name = "";
	for (unsigned k = 0; k < l->usbs; k++)
		if (usbhost_matches(&l->usb[k].info, spec))
			name = l->usb[k].info.name;
	return settings_usb_add(m, spec, name, why, sizeof why) ? NULL : why;
}

/* What was chosen, as it's kept (a whole path): among those used lately */
static void remember(struct launcher *l, enum ui_launch_what what, int index)
{
	const struct settings_machine *m = &l->file->machine;
	switch (what) {
	case UI_LAUNCH_ADD_DISK:
	case UI_LAUNCH_ADD_CDROM:
	case UI_LAUNCH_NEW_DISK:
		if (m->drives)
			settings_recent_add(l->file, m->drive[m->drives - 1].cdrom ? SETTINGS_RECENT_CDROM : SETTINGS_RECENT_DISK,
					    m->drive[m->drives - 1].path);
		break;
	case UI_LAUNCH_CHANGE:
		if (index >= 0 && (unsigned)index < m->drives)
			settings_recent_add(l->file, m->drive[index].cdrom ? SETTINGS_RECENT_CDROM : SETTINGS_RECENT_DISK,
					    m->drive[index].path);
		break;
	case UI_LAUNCH_ADD_FLOPPY:
		if (m->floppies)
			settings_recent_add(l->file, SETTINGS_RECENT_FLOPPY, m->floppy[m->floppies - 1]);
		break;
	case UI_LAUNCH_SHARE:
		settings_recent_add(l->file, SETTINGS_RECENT_FOLDER, m->share);
		break;
	default:
		break;
	}
}

const char *launcher_do(struct launcher *l, enum ui_launch_what what, int index, int value, const char *path)
{
	struct settings_machine *m = &l->file->machine;
	const char *msg = NULL;
	switch (what) {
	case UI_LAUNCH_ADD_DISK:
	case UI_LAUNCH_ADD_CDROM:
		if (!path)
			return NO_CHOOSER;
		msg = why_not(m, add_drive(m, what == UI_LAUNCH_ADD_CDROM, path));
		l->check_due = true;
		break;
	case UI_LAUNCH_ADD_EMPTY_CDROM:
		msg = why_not(m, add_drive(m, true, ""));
		l->check_due = true;
		break;
	case UI_LAUNCH_CHANGE:
		if (!path)
			return NO_CHOOSER;
		if (index < 0 || (unsigned)index >= m->drives)
			return NULL;
		if (strlen(path) >= SETTINGS_PATH)
			return why_not(m, TOO_LONG);
		memcpy(m->drive[index].path, path, strlen(path) + 1);
		l->check_due = true;
		break;
	case UI_LAUNCH_MOVE_DRIVE: {
		if (index < 0 || (unsigned)index >= m->drives || (value != -1 && value != 1))
			return NULL;
		int to = index + value;
		if (to < 0 || (unsigned)to >= m->drives)
			return NULL;
		struct settings_drive moved = m->drive[index];
		m->drive[index] = m->drive[to];
		m->drive[to] = moved;
		l->check_due = true;
		break;
	}
	case UI_LAUNCH_REMOVE:
		if (index < 0 || (unsigned)index >= m->drives)
			return NULL;
		for (unsigned k = (unsigned)index; k + 1 < m->drives; k++)
			m->drive[k] = m->drive[k + 1];
		m->drives--;
		l->check_due = true;
		break;
	case UI_LAUNCH_ADD_FLOPPY:
		if (!path)
			return NO_CHOOSER;
		if (m->floppies == SETTINGS_FLOPPIES)
			return "The Mac has no use for more than sixteen floppy disks at once: take some away first.";
		if (strlen(path) >= SETTINGS_PATH)
			return why_not(m, TOO_LONG);
		memcpy(m->floppy[m->floppies++], path, strlen(path) + 1);
		l->check_due = true;
		break;
	case UI_LAUNCH_REMOVE_FLOPPIES:
		m->floppies = 0;
		m->boot_floppy = false;
		l->check_due = true;
		break;
	case UI_LAUNCH_SHARE:
		if (!path)
			return NO_CHOOSER;
		if (!m->share[0] && !has_room(m))
			return why_not(m, NO_ROOM);
		if (strlen(path) >= SETTINGS_PATH)
			return why_not(m, TOO_LONG);
		memcpy(m->share, path, strlen(path) + 1);
		l->check_due = true;
		break;
	case UI_LAUNCH_REMOVE_SHARE:
		m->share[0] = '\0';
		l->check_due = true;
		break;
	case UI_LAUNCH_THROTTLE:
		if (cpu_preset_index((unsigned)value) >= 0)
			m->throttle_mhz = (unsigned)value;
		break;
	case UI_LAUNCH_KEYBOARD:
		if (value > 0 && keyboard_index((unsigned)value) >= 0)
			m->keyboard = (uint8_t)value;
		break;
	case UI_LAUNCH_RAM:
		if (value >= 8 && value <= 1024)
			m->ram_mb = (unsigned)value;
		break;
	case UI_LAUNCH_SCALE:
		if (value >= 0 && value <= 4)
			m->scale = (int8_t)value;
		break;
	case UI_LAUNCH_SWITCH:
		if (index == UI_SWITCH_NVRAM) {
			if (value && l->nvram[0])
				snprintf(m->nvram, sizeof m->nvram, "%s", l->nvram);
			else
				m->nvram[0] = '\0';
			l->check_due = true;    /* (boot-device, in it, may name another disk) */
		} else if (index == UI_SWITCH_MIC) {
			l->file->mic_off = value == 0;          /* (the file's own, for every machine) */
		} else if (index == UI_SWITCH_RIGHT_CLICK) {
			l->file->right_click_off = value == 0;
		} else if (index == UI_SWITCH_SKIP_LAUNCHER) {
			l->file->skip_launcher = value != 0;
		} else if (index >= 0 && index < UI_SWITCHES) {
			if (index == UI_SWITCH_BOOT_FLOPPY && value && !m->boot_floppy && !has_room(m))
				return why_not(m, NO_ROOM);
			switch_set(m, (enum ui_launch_switch)index, value != 0);
			if (index == UI_SWITCH_OLD_WORLD || index == UI_SWITCH_BOOT_FLOPPY)
				l->check_due = true;
		}
		break;
	case UI_LAUNCH_NEW_DISK:
		msg = new_disk(l, value, index == 1, path);
		break;
	case UI_LAUNCH_RESIZE:
		msg = resize_disk(l, index, value);
		break;
	case UI_LAUNCH_MACHINE_SWITCH:
	case UI_LAUNCH_MACHINE_NEW:
	case UI_LAUNCH_MACHINE_DUPLICATE:
	case UI_LAUNCH_MACHINE_RENAME:
	case UI_LAUNCH_MACHINE_DELETE:
		msg = machine_op(l, what, path);
		break;
	case UI_LAUNCH_FORWARD_ADD:
		if (!path)
			return NULL;
		msg = forward_add(l, path);
		break;
	case UI_LAUNCH_FORWARD_REMOVE:
		if (index < 0 || !settings_forward_remove(m, (unsigned)index))
			return NULL;
		break;
	case UI_LAUNCH_MODEM_LISTEN:
		if (!path)
			return NULL;
		msg = modem_listen(l, path);
		break;
	case UI_LAUNCH_USB_SET:
		if (usb_disabled(l))
			return "USB passthrough requires Mac OS 8.1 or later.";
		if (!path)
			return NULL;
		msg = usb_set(l, path, value != 0);
		break;
	case UI_LAUNCH_USB_REFRESH:
		if (!usb_disabled(l))
			usb_refresh(l);
		serial_refresh(l);
		return NULL;                    /* (nothing changed in the machine: nothing to keep or say) */
	case UI_LAUNCH_SERIAL:
		if (!path)
			return NULL;
		msg = serial_set(l, path);
		break;
	case UI_LAUNCH_CHOOSE_FILE:
	case UI_LAUNCH_SET_FILE:
		if (index < 0 || index >= UI_FILES)
			return NULL;
		if (!path)
			return NO_CHOOSER;
		msg = set_file(l, index, path);
		l->check_due = true;            /* (a ROM file, or NVRAM's boot-device, changes what it starts from) */
		break;
	default:
		return NULL;
	}
	const bool done = !msg;
	if (!msg)
		msg = whole(m);
	if (done && !msg)
		remember(l, what, index);
	keep(l);
	say(l->news, sizeof l->news, "%s", msg ? msg : "");
	return msg;
}

/* ---- images ---------------------------------------------------------------------------- */

bool launcher_is_cd_image(const char *path)
{
	static const char *const extensions[] = { "iso", "toast", "cue", "nrg", "mds", "ccd", "chd", "dmg", "cdr" };
	char name[SETTINGS_PATH];
	name_of(path, name, sizeof name);
	const char *dot = strrchr(name, '.');
	for (unsigned k = 0; dot && k < sizeof extensions / sizeof extensions[0]; k++)
		if (!strcasecmp(dot + 1, extensions[k]))
			return true;
	/* (a CD image of any name has ISO 9660's "CD001" in its sixteenth sector, as a Mac OS CD's hybrid does) */
	FILE *f = fopen(path, "rb");
	char id[5] = "";
	bool cd = f && fseek(f, 16 * 2048 + 1, SEEK_SET) == 0 && fread(id, 1, sizeof id, f) == sizeof id &&
		  !memcmp(id, "CD001", sizeof id);
	if (f)
		fclose(f);
	return cd;
}

const char *launcher_drop(struct launcher *l, const char *path)
{
	char why[200];
	if (!path)
		return NULL;
	if (is_dir(path))
		return launcher_do(l, UI_LAUNCH_SHARE, 0, 0, path);
	if (floppy_check(path, why, sizeof why) == 0)
		return launcher_do(l, UI_LAUNCH_ADD_FLOPPY, 0, 0, path);
	return launcher_do(l, launcher_is_cd_image(path) ? UI_LAUNCH_ADD_CDROM : UI_LAUNCH_ADD_DISK, 0, 0, path);
}

/* ---- the window ------------------------------------------------------------------------ */

bool launcher_skip(struct launcher *l)
{
	if (!l->file->skip_launcher)
		return false;
	refresh(l);
	return l->can_start;
}

enum launcher_result launcher_run(struct launcher *l, struct display *d, unsigned width, unsigned height)
{
	struct ui_launcher shown, now;
	bool have = false;
	display_follow(d, true);
	display_shortcuts(d, true);     /* (there's no Mac OS for Command-Q to go to) */
	welcome_background(d, width, height);
	for (;;) {
		launcher_describe(l, &now);
		if (!have || memcmp(&shown, &now, sizeof now) != 0) {
			shown = now;
			have = true;
			display_launcher_state(d, &shown);
		}
		display_wait(d, 250000000u);
		struct display_event ev;
		while (display_poll(d, &ev)) {
			const char *msg = NULL;
			if (ev.type == DISPLAY_EVENT_QUIT || ev.type == DISPLAY_EVENT_CLOSE) {
				return LAUNCHER_QUIT;
			} else if (ev.type == DISPLAY_EVENT_RESIZE && ev.x > 0 && ev.y > 0 && ev.x <= 8192 && ev.y <= 8192) {
				width = (unsigned)ev.x;
				height = (unsigned)ev.y;
				welcome_background(d, width, height);
			} else if (ev.type == DISPLAY_EVENT_DROP_FILE) {
				msg = launcher_drop(l, ev.path);
			} else if (ev.type == DISPLAY_EVENT_MENU_ACTION && ev.action == UI_LAUNCH) {
				enum ui_launch_what what = (enum ui_launch_what)ev.button;
				if (what == UI_LAUNCH_QUIT) {
					return LAUNCHER_QUIT;
				} else if (what == UI_LAUNCH_START) {
					launcher_describe(l, &now);
					if (l->can_start) {
						keep(l);
						usb_close(l);   /* (the Mac's has libusb of its own) */
						display_launcher_state(d, NULL);
						return LAUNCHER_START;
					}
					msg = l->status;
				} else {
					msg = launcher_do(l, what, ev.x, ev.value, ev.path);
				}
			}
			if (msg)
				display_prompt(d, msg, "OK", NULL);
		}
	}
}
