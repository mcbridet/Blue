/*
 * The launcher's machine (launcher.h): what's done in its window made into
 * the machine and kept in the settings file, what the window shows of it, the
 * eight drives (the shared folder's one), images dropped on it told apart,
 * new disks made, and when the startup disk is looked at again.
 */
#include <arpa/inet.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../src/disk.h"
#include "../src/display.h"
#include "../src/hfs.h"
#include "../src/hostlib.h"
#include "../src/launcher.h"
#include "../src/machinecfg.h"
#include "test.h"

static unsigned checks;                 /* how often the startup disk was looked at */
static bool check_result = true;

static bool check(const struct settings_machine *m, char *what, size_t size, unsigned *early_version, void *arg)
{
	*early_version = m->old_world == 1 && arg ? *(const unsigned *)arg : 0;
	checks++;
	snprintf(what, size, check_result ? "Starts up from drive %u." : "No ROM on %u drives.", m->drives);
	return check_result;
}

static char dir[512];

static char *path_in(const char *name)
{
	static char path[4][700];
	static unsigned n;
	char *p = path[n++ % 4];
	snprintf(p, 700, "%s/%s", dir, name);
	return p;
}

static void touch(const char *path)
{
	FILE *f = fopen(path, "w");
	CHECK(f != NULL);
	if (f) {
		fputs("x", f);
		fclose(f);
	}
}

static void test_names(void)
{
	/* a CD image's name may be a disk's: ISO 9660's mark in its sixteenth sector says */
	FILE *f = fopen(path_in("Mac OS CD.img"), "w");
	CHECK(f != NULL);
	if (f) {
		fseek(f, 16 * 2048, SEEK_SET);
		fputs("\001CD001\001", f);
		fclose(f);
	}
	CHECK(launcher_is_cd_image(path_in("Mac OS CD.img")));
	touch(path_in("hd.img"));
	CHECK(!launcher_is_cd_image(path_in("hd.img")));
	CHECK(launcher_is_cd_image("/a/Mac OS 9.iso") && launcher_is_cd_image("/a/b.TOAST") && launcher_is_cd_image("c.cue") &&
	      launcher_is_cd_image("/x/y.dmg") && launcher_is_cd_image("/x/y.chd"));
	CHECK(!launcher_is_cd_image("/a/hd.img") && !launcher_is_cd_image("/a/hd") && !launcher_is_cd_image("/a/iso/hd.img") &&
	      !launcher_is_cd_image("/a/b.iso.img"));
}

static bool file_says(const char *path, const char *text);

static void test_machine(struct launcher *l)
{
	struct ui_launcher ui;
	struct settings_machine *m;
	char settings[600];
	snprintf(settings, sizeof settings, "%s/Blue/settings.ini", dir);
	touch(path_in("hd.img"));
	touch(path_in("9.iso"));
	touch(path_in("f.img"));
	mkdir(path_in("Shared"), 0755);

	/* nothing chosen yet: the Mac's own settings are kept, in a file beside the settings; nowhere to start from */
	checks = 0;
	CHECK(launcher_init(l, settings, check, NULL));
	m = &l->file->machine;
	CHECK(!strcmp(l->path, settings));
	CHECK(!strcmp(m->nvram, path_in("Blue/blue.nvram")));
	launcher_describe(l, &ui);
	CHECK(ui.drives == 0 && !ui.can_start && strstr(ui.status, "Nothing to start up from") && checks == 0);
	CHECK(ui.ram_mb == 128 && ui.scale == 0 && ui.on[UI_SWITCH_NET] && ui.on[UI_SWITCH_STATUS_BAR] &&
	      !ui.on[UI_SWITCH_INTEGER_SCALE] && !ui.on[UI_SWITCH_SEAMLESS] && ui.on[UI_SWITCH_NVRAM]);
	CHECK(strstr(ui.kept, "Kept in ") && strstr(ui.kept, "Blue/settings.ini"));

	/* a disk, a CD, an empty CD-ROM drive: in order, shown by name and place, the startup disk looked at once */
	CHECK(launcher_do(l, UI_LAUNCH_ADD_DISK, 0, 0, path_in("hd.img")) == NULL);
	CHECK(launcher_do(l, UI_LAUNCH_ADD_CDROM, 0, 0, path_in("9.iso")) == NULL);
	CHECK(launcher_do(l, UI_LAUNCH_ADD_EMPTY_CDROM, 0, 0, NULL) == NULL);
	launcher_describe(l, &ui);
	CHECK(ui.drives == 3 && !ui.drive[0].cdrom && !strcmp(ui.drive[0].name, "hd.img") && !ui.drive[0].missing);
	CHECK(ui.drive[1].cdrom && !strcmp(ui.drive[1].name, "9.iso") && ui.drive[2].cdrom && !ui.drive[2].name[0]);
	CHECK(ui.can_start && !strcmp(ui.status, "Starts up from drive 3.") && checks == 1);
	launcher_describe(l, &ui);
	CHECK_EQ(checks, 1);                            /* (not again until the drives change) */
	CHECK(!ui.drives_full);

	/* Moving a drive swaps whole slots, including an empty CD drive. Invalid moves do nothing. */
	CHECK(!launcher_do(l, UI_LAUNCH_MOVE_DRIVE, 0, -1, NULL));
	CHECK(!launcher_do(l, UI_LAUNCH_MOVE_DRIVE, 2, 1, NULL));
	CHECK(!launcher_do(l, UI_LAUNCH_MOVE_DRIVE, -1, 1, NULL));
	CHECK(!launcher_do(l, UI_LAUNCH_MOVE_DRIVE, 0, 2, NULL));
	launcher_describe(l, &ui);
	CHECK_EQ(checks, 1);
	CHECK(!launcher_do(l, UI_LAUNCH_MOVE_DRIVE, 2, -1, NULL));
	launcher_describe(l, &ui);
	CHECK(checks == 2 && ui.drive[1].cdrom && !ui.drive[1].name[0] && !strcmp(ui.drive[2].name, "9.iso"));
	CHECK(!launcher_do(l, UI_LAUNCH_MOVE_DRIVE, 1, 1, NULL));

	/* Seven drives leave one slot for a shared folder. */
	for (unsigned k = 3; k < 7; k++)
		CHECK(!launcher_do(l, UI_LAUNCH_ADD_EMPTY_CDROM, 0, 0, NULL));
	CHECK(launcher_do(l, UI_LAUNCH_SHARE, 0, 0, path_in("Shared")) == NULL);
	launcher_describe(l, &ui);
	CHECK(ui.share && !strcmp(ui.folder.name, "Shared") && !ui.folder.missing && ui.drives_full);
	const char *msg = launcher_do(l, UI_LAUNCH_ADD_DISK, 0, 0, path_in("hd.img"));
	CHECK(msg && strstr(msg, "eight drives, and the shared folder"));
	CHECK_EQ(m->drives, 7);
	CHECK(launcher_do(l, UI_LAUNCH_SWITCH, UI_SWITCH_BOOT_FLOPPY, 1, NULL) && !m->boot_floppy);
	CHECK(launcher_do(l, UI_LAUNCH_REMOVE_SHARE, 0, 0, NULL) == NULL);
	CHECK(launcher_do(l, UI_LAUNCH_ADD_DISK, 0, 0, path_in("hd.img")) == NULL);
	msg = launcher_do(l, UI_LAUNCH_ADD_DISK, 0, 0, path_in("hd.img"));
	CHECK(msg && strstr(msg, "eight drives") && !strstr(msg, "shared"));
	msg = launcher_do(l, UI_LAUNCH_SHARE, 0, 0, path_in("Shared"));
	CHECK(msg && strstr(msg, "eight drives"));       /* (and no folder where there's no room) */
	CHECK(!m->share[0]);
	launcher_describe(l, &ui);
	CHECK(ui.drives == 8 && ui.drives_full && !strcmp(ui.drive[7].name, "hd.img"));
	for (unsigned k = 0; k < 4; k++)
		CHECK(!launcher_do(l, UI_LAUNCH_REMOVE, 3, 0, NULL));

	/* taking one away (the drives after it move up), and another image for one */
	CHECK(launcher_do(l, UI_LAUNCH_REMOVE, 1, 0, NULL) == NULL);
	CHECK(m->drives == 3 && m->drive[1].cdrom && !m->drive[1].path[0] && !m->drive[2].cdrom);
	CHECK(launcher_do(l, UI_LAUNCH_CHANGE, 1, 0, path_in("9.iso")) == NULL);
	CHECK(m->drive[1].cdrom && !strcmp(m->drive[1].path, path_in("9.iso")));
	CHECK(launcher_do(l, UI_LAUNCH_REMOVE, 7, 0, NULL) == NULL);   /* (no such drive: nothing) */
	CHECK_EQ(m->drives, 3);
	msg = launcher_do(l, UI_LAUNCH_ADD_DISK, 0, 0, NULL);          /* (no chooser: told so, nothing added) */
	CHECK(msg && strstr(msg, "no file chooser"));
	CHECK_EQ(m->drives, 3);

	/* floppies, in order, and taken away together */
	CHECK(launcher_do(l, UI_LAUNCH_ADD_FLOPPY, 0, 0, path_in("f.img")) == NULL);
	CHECK(launcher_do(l, UI_LAUNCH_ADD_FLOPPY, 0, 0, path_in("f.img")) == NULL);
	launcher_describe(l, &ui);
	CHECK(ui.floppies == 2 && !strcmp(ui.floppy[1].name, "f.img"));
	CHECK(launcher_do(l, UI_LAUNCH_REMOVE_FLOPPIES, 0, 0, NULL) == NULL);
	CHECK_EQ(m->floppies, 0);

	/* memory, the scale and the switches: as chosen; a switch not chosen is as it is without the file */
	CHECK(launcher_do(l, UI_LAUNCH_RAM, 0, 256, NULL) == NULL);
	CHECK(launcher_do(l, UI_LAUNCH_RAM, 0, 5000, NULL) == NULL);        /* (out of range: ignored) */
	CHECK(launcher_do(l, UI_LAUNCH_SCALE, 0, 3, NULL) == NULL);
	CHECK(launcher_do(l, UI_LAUNCH_SWITCH, UI_SWITCH_NET, 0, NULL) == NULL);
	CHECK(launcher_do(l, UI_LAUNCH_SWITCH, UI_SWITCH_INTEGER_SCALE, 1, NULL) == NULL);
	CHECK(m->ram_mb == 256 && m->scale == 3 && m->net == 0 && m->integer_scale == 1 && m->modem < 0 && m->gpu < 0);
	launcher_describe(l, &ui);
	CHECK(ui.ram_mb == 256 && ui.scale == 3 && !ui.on[UI_SWITCH_NET] && ui.on[UI_SWITCH_INTEGER_SCALE] &&
	      ui.on[UI_SWITCH_MODEM] && ui.on[UI_SWITCH_GPU]);
	unsigned before = checks;
	CHECK(launcher_do(l, UI_LAUNCH_SWITCH, UI_SWITCH_NVRAM, 0, NULL) == NULL);
	CHECK(!m->nvram[0]);
	launcher_describe(l, &ui);
	CHECK(!ui.on[UI_SWITCH_NVRAM] && checks == before + 1);              /* (boot-device may be in it: looked at again) */
	CHECK(launcher_do(l, UI_LAUNCH_SWITCH, UI_SWITCH_NVRAM, 1, NULL) == NULL);
	CHECK(!strcmp(m->nvram, l->nvram));

	/* the microphone and the right button are the file's, the same for every machine: on unless turned off, and kept */
	launcher_describe(l, &ui);
	CHECK(ui.on[UI_SWITCH_MIC] && ui.on[UI_SWITCH_RIGHT_CLICK]);
	CHECK(launcher_switch(l, UI_SWITCH_MIC) && launcher_switch(l, UI_SWITCH_RIGHT_CLICK));
	CHECK(launcher_do(l, UI_LAUNCH_SWITCH, UI_SWITCH_MIC, 0, NULL) == NULL);
	CHECK(launcher_do(l, UI_LAUNCH_SWITCH, UI_SWITCH_RIGHT_CLICK, 0, NULL) == NULL);
	CHECK(l->file->mic_off && l->file->right_click_off);
	CHECK(m->net == 0 && m->ram_mb == 256);                              /* (the machine's lines aren't touched) */
	launcher_describe(l, &ui);
	CHECK(!ui.on[UI_SWITCH_MIC] && !ui.on[UI_SWITCH_RIGHT_CLICK]);
	CHECK(!launcher_switch(l, UI_SWITCH_MIC) && !launcher_switch(l, UI_SWITCH_RIGHT_CLICK));
	CHECK(file_says(settings, "microphone = off") && file_says(settings, "right-click = off"));
	CHECK(launcher_do(l, UI_LAUNCH_SWITCH, UI_SWITCH_MIC, 1, NULL) == NULL);
	CHECK(!l->file->mic_off && l->file->right_click_off);                /* (each on its own) */
	CHECK(launcher_do(l, UI_LAUNCH_SWITCH, UI_SWITCH_RIGHT_CLICK, 1, NULL) == NULL);
	CHECK(!l->file->mic_off && !l->file->right_click_off);
	CHECK(file_says(settings, "microphone = on") && file_says(settings, "right-click = on"));

	/* starting the Mac without the launcher: the file's, off unless turned on; then it's skipped if the Mac can start */
	CHECK(!launcher_switch(l, UI_SWITCH_SKIP_LAUNCHER) && !launcher_skip(l));
	CHECK(launcher_do(l, UI_LAUNCH_SWITCH, UI_SWITCH_SKIP_LAUNCHER, 1, NULL) == NULL);
	launcher_describe(l, &ui);
	CHECK(ui.on[UI_SWITCH_SKIP_LAUNCHER] && l->file->skip_launcher && file_says(settings, "skip = on"));
	CHECK(launcher_skip(l) == l->can_start);
	CHECK(launcher_do(l, UI_LAUNCH_SWITCH, UI_SWITCH_SKIP_LAUNCHER, 0, NULL) == NULL);
	CHECK(!l->file->skip_launcher && !launcher_skip(l) && file_says(settings, "skip = off"));

	/* kept: read from the file, it's the same machine */
	struct settings *back = malloc(sizeof *back);
	char err[600];
	CHECK_EQ(settings_load(back, settings, err, sizeof err), 0);
	CHECK(back->machine.drives == 3 && back->machine.ram_mb == 256 && back->machine.scale == 3 &&
	      back->machine.net == 0 && !strcmp(back->machine.nvram, l->nvram) &&
	      !strcmp(back->machine.drive[0].path, path_in("hd.img")));
	CHECK(!launcher_do(l, UI_LAUNCH_MOVE_DRIVE, 1, -1, NULL));
	CHECK(machinecfg_restart_needed(&back->machine, m));
	CHECK_EQ(settings_load(back, settings, err, sizeof err), 0);
	CHECK(back->machine.drive[0].cdrom && !strcmp(back->machine.drive[0].path, path_in("9.iso")));
	CHECK(!back->machine.drive[1].cdrom && !strcmp(back->machine.drive[1].path, path_in("hd.img")));
	CHECK(!launcher_do(l, UI_LAUNCH_MOVE_DRIVE, 0, -1, NULL));
	CHECK(!machinecfg_restart_needed(&back->machine, m));
	CHECK(!launcher_do(l, UI_LAUNCH_MOVE_DRIVE, 0, 1, NULL));
	free(back);

	/* an image that's gone: shown so, it can't start, and says which; put back, it can */
	unlink(path_in("9.iso"));
	launcher_describe(l, &ui);
	CHECK(ui.drive[1].missing && !ui.can_start && strstr(ui.status, "\"9.iso\" isn't there"));
	touch(path_in("9.iso"));
	before = checks;
	launcher_describe(l, &ui);
	CHECK(!ui.drive[1].missing && ui.can_start && checks == before + 1);

	/* a startup disk the Mac can't use: said, from what the check says */
	check_result = false;
	launcher_do(l, UI_LAUNCH_REMOVE, 0, 0, NULL);
	launcher_describe(l, &ui);
	CHECK(!ui.can_start && strstr(ui.status, "No ROM on 2 drives."));
	check_result = true;

	/* the machine as it was kept, read by another launcher: the same */
	struct launcher *again = malloc(sizeof *again);
	CHECK(launcher_init(again, settings, check, NULL));
	CHECK(again->file->machine.drives == 2 && again->file->machine.ram_mb == 256);
	launcher_free(again);
	free(again);
	launcher_free(l);
}

/* Images dropped on the window: told apart */
static void test_drop(struct launcher *l)
{
	char settings[600], floppy[700];
	snprintf(settings, sizeof settings, "%s/Drop/settings.ini", dir);
	snprintf(floppy, sizeof floppy, "%s/Floppy.img", dir);
	CHECK_EQ(disk_create(floppy, 1440u << 10, "Floppy", false), 0);
	touch(path_in("Mac OS 9.iso"));
	touch(path_in("Disk.img"));
	CHECK(launcher_init(l, settings, check, NULL));
	CHECK(launcher_drop(l, path_in("Mac OS 9.iso")) == NULL);
	CHECK(launcher_drop(l, path_in("Disk.img")) == NULL);
	CHECK(launcher_drop(l, floppy) == NULL);
	CHECK(launcher_drop(l, dir) == NULL);                                   /* (a folder: shared) */
	struct settings_machine *m = &l->file->machine;
	CHECK(m->drives == 2 && m->drive[0].cdrom && !m->drive[1].cdrom);
	CHECK(m->floppies == 1 && !strcmp(m->floppy[0], floppy));
	CHECK(!strcmp(m->share, dir));
	CHECK(launcher_drop(l, NULL) == NULL);
	launcher_free(l);
}

/* A new disk: where it's put, replaced if the chooser's user said so, and what goes wrong */
static void test_new_disk(struct launcher *l)
{
	char settings[600], chosen[700];
	snprintf(settings, sizeof settings, "%s/New/settings.ini", dir);
	CHECK(launcher_init(l, settings, check, NULL));
	struct settings_machine *m = &l->file->machine;
	/* no place chosen (no chooser): in the folder Blue keeps new disks in, with a new name each time */
	CHECK(launcher_do(l, UI_LAUNCH_NEW_DISK, 0, 500, NULL) == NULL);
	CHECK(launcher_do(l, UI_LAUNCH_NEW_DISK, 0, 500, NULL) == NULL);
	CHECK_EQ(m->drives, 2);
	CHECK(!strcmp(m->drive[0].path, path_in("New/Disks/Macintosh HD.img")));
	CHECK(!strcmp(m->drive[1].path, path_in("New/Disks/Macintosh HD 2.img")));
	struct stat st;
	CHECK(stat(m->drive[0].path, &st) == 0 && st.st_size == 500 << 20);
	/* a place chosen: there, over what was there (the chooser asked) */
	snprintf(chosen, sizeof chosen, "%s/Chosen.img", dir);
	touch(chosen);
	CHECK(launcher_do(l, UI_LAUNCH_NEW_DISK, 1, 1024, chosen) == NULL);
	CHECK(m->drives == 3 && !strcmp(m->drive[2].path, chosen));
	CHECK(stat(chosen, &st) == 0 && st.st_size == 1024 << 20);
	uint8_t vh[2];
	int fd = open(chosen, O_RDONLY);
	CHECK(fd >= 0 && pread(fd, vh, 2, 1024) == 2 && vh[0] == 'B' && vh[1] == 'D');    /* (index 1: HFS+, in a wrapper) */
	CHECK(fd >= 0 && pread(fd, vh, 2, HFS_WRAPPER_OFFSET + 1024) == 2 && vh[0] == 'H' && vh[1] == '+');
	if (fd >= 0)
		close(fd);
	/* made bigger: HFS+ only, and only bigger */
	const char *msg;
	CHECK(launcher_do(l, UI_LAUNCH_RESIZE, 2, 2048, NULL) == NULL);
	struct ui_launcher shown;
	launcher_describe(l, &shown);
	CHECK(shown.drive[2].size == 2048ull << 20 && !shown.drive[2].busy);
	msg = launcher_do(l, UI_LAUNCH_RESIZE, 2, 1024, NULL);
	CHECK(msg && strstr(msg, "Chosen.img can't be made bigger: disks only get bigger"));
	msg = launcher_do(l, UI_LAUNCH_RESIZE, 0, 1024, NULL);
	CHECK(msg && strstr(msg, "Mac OS Standard (HFS)"));
	CHECK(stat(m->drive[0].path, &st) == 0 && st.st_size == 500 << 20);
	msg = launcher_do(l, UI_LAUNCH_NEW_DISK, 1, 16, NULL);
	CHECK(msg && strstr(msg, "20 MB or more") && m->drives == 3);
	/* no room: said, and nothing made */
	for (unsigned k = 3; k < 8; k++)
		CHECK(!launcher_do(l, UI_LAUNCH_ADD_EMPTY_CDROM, 0, 0, NULL));
	snprintf(chosen, sizeof chosen, "%s/Nope.img", dir);
	msg = launcher_do(l, UI_LAUNCH_NEW_DISK, 0, 500, chosen);
	CHECK(msg && strstr(msg, "eight drives"));
	CHECK(access(chosen, F_OK) != 0);
	/* where it can't be made: said, and not added */
	for (unsigned k = 3; k < 8; k++)
		CHECK(!launcher_do(l, UI_LAUNCH_REMOVE, 3, 0, NULL));
	snprintf(chosen, sizeof chosen, "%s/no/such/folder/Disk.img", dir);
	fprintf(stderr, "(the next line is expected)\n");
	msg = launcher_do(l, UI_LAUNCH_NEW_DISK, 0, 500, chosen);
	CHECK(msg && strstr(msg, "couldn't make the disk image"));
	CHECK_EQ(m->drives, 3);
	/* with nowhere to keep settings, there's no folder for it either: the chooser is the only way */
	struct launcher *none = malloc(sizeof *none);
	CHECK(launcher_init(none, "none", check, NULL));
	CHECK(!none->path[0] && !none->disks[0]);
	msg = launcher_do(none, UI_LAUNCH_NEW_DISK, 0, 500, NULL);
	CHECK(msg && strstr(msg, "no file chooser"));
	launcher_describe(none, &(struct ui_launcher){ 0 });
	launcher_free(none);
	free(none);
	launcher_free(l);
}

/* Whether the settings file says `text` (a line of it) */
static bool file_says(const char *path, const char *text)
{
	FILE *f = fopen(path, "r");
	char *buf = calloc(1, 1 << 16);
	size_t n = f ? fread(buf, 1, (1 << 16) - 1, f) : 0;
	bool yes = n && strstr(buf, text) != NULL;
	if (f)
		fclose(f);
	free(buf);
	return yes;
}

/* The menu's Settings in a run: the machine it started with, compared with what's chosen; kept only if it's the saved one */
static void test_attach(struct launcher *l)
{
	struct ui_launcher ui;
	char settings[600], session_file[600];
	snprintf(settings, sizeof settings, "%s/Attach/settings.ini", dir);
	snprintf(session_file, sizeof session_file, "%s/Attach/session.ini", dir);
	mkdir(path_in("Attach"), 0755);
	touch(path_in("Attach/hd.img"));
	touch(path_in("Attach/other.img"));
	struct settings *file = calloc(1, sizeof *file);
	struct settings_machine running;
	settings_init(file);
	settings_machine_init(&running);
	running.drives = 1;
	snprintf(running.drive[0].path, SETTINGS_PATH, "%s", path_in("Attach/hd.img"));
	file->machine = running;

	/* a run that's the saved machine: it's running, so it can start; nothing's to be applied */
	checks = 0;
	launcher_attach(l, file, settings, false, &running, check, NULL);
	launcher_describe(l, &ui);
	CHECK(ui.running && !ui.pending && !ui.armed && ui.can_start && !ui.news[0] && checks == 0);
	CHECK(strstr(ui.kept, "Kept in") && strstr(ui.kept, "Attach/settings.ini"));

	/* the window's own are changed as the run goes on: nothing to apply */
	CHECK(launcher_do(l, UI_LAUNCH_SCALE, 0, 3, NULL) == NULL);
	CHECK(launcher_do(l, UI_LAUNCH_SWITCH, UI_SWITCH_STATUS_BAR, 0, NULL) == NULL);
	CHECK(launcher_do(l, UI_LAUNCH_SWITCH, UI_SWITCH_INTEGER_SCALE, 1, NULL) == NULL);
	CHECK(launcher_do(l, UI_LAUNCH_SWITCH, UI_SWITCH_SEAMLESS, 1, NULL) == NULL);
	CHECK(!ui.on[UI_SWITCH_SWAP_OPTION_COMMAND]);
	CHECK(launcher_do(l, UI_LAUNCH_SWITCH, UI_SWITCH_SWAP_OPTION_COMMAND, 1, NULL) == NULL);
	launcher_describe(l, &ui);
	CHECK(ui.on[UI_SWITCH_SWAP_OPTION_COMMAND] && file_says(settings, "swap-option-command = on"));
	CHECK(!ui.pending && ui.scale == 3 && !ui.on[UI_SWITCH_STATUS_BAR] && ui.on[UI_SWITCH_INTEGER_SCALE] &&
	      ui.on[UI_SWITCH_SEAMLESS]);
	CHECK(file_says(settings, "scale = 3") && file_says(settings, "seamless = on"));        /* (and they're kept) */
	CHECK(!launcher_switch(l, UI_SWITCH_STATUS_BAR) && launcher_switch(l, UI_SWITCH_INTEGER_SCALE) &&
	      launcher_switch(l, UI_SWITCH_SEAMLESS));

	/* the rest wait for a restart: pending, with the machine as it'll be kept */
	CHECK(launcher_do(l, UI_LAUNCH_RAM, 0, 256, NULL) == NULL);
	launcher_describe(l, &ui);
	CHECK(ui.pending && ui.can_start && ui.ram_mb == 256 && !strcmp(ui.news, ""));
	CHECK(checks == 1 && strstr(ui.status, "Starts up from"));      /* (what it would start from, asked for once) */
	launcher_describe(l, &ui);
	CHECK(checks == 1);
	CHECK(file_says(settings, "ram = 256"));
	CHECK_EQ(running.ram_mb, 0);                            /* (what it started with stays what it was) */
	CHECK(launcher_do(l, UI_LAUNCH_RAM, 0, MACHINECFG_DEFAULT_RAM_MB, NULL) == NULL);
	launcher_describe(l, &ui);
	CHECK(!ui.pending);                                     /* (put back: 128 is what it started with) */
	CHECK(!ui.on[UI_SWITCH_G4]);
	CHECK(launcher_do(l, UI_LAUNCH_SWITCH, UI_SWITCH_G4, 1, NULL) == NULL);
	launcher_describe(l, &ui);
	CHECK(ui.pending && ui.on[UI_SWITCH_G4] && running.g4 < 0 && file_says(settings, "cpu = g4"));
	CHECK(launcher_do(l, UI_LAUNCH_SWITCH, UI_SWITCH_G4, 0, NULL) == NULL);
	launcher_describe(l, &ui);
	CHECK(!ui.pending && !ui.on[UI_SWITCH_G4] && file_says(settings, "cpu = g3"));
	const enum ui_launch_switch speed[] = { UI_SWITCH_FAST_START, UI_SWITCH_FAST_MEMORY, UI_SWITCH_LOOP_OPTIMISATION,
		UI_SWITCH_JIT, UI_SWITCH_IDLE_SLEEP };
	const char *off[] = { "fast-start = off", "fast-memory = off", "loop-optimisation = off", "jit = off", "idle-sleep = off" };
	for (unsigned k = 0; k < sizeof speed / sizeof *speed; k++) {
		CHECK(ui.on[speed[k]]);
		CHECK(!launcher_do(l, UI_LAUNCH_SWITCH, speed[k], 0, NULL));
		launcher_describe(l, &ui);
		CHECK(ui.pending && !ui.on[speed[k]] && file_says(settings, off[k]));
		if (speed[k] == UI_SWITCH_JIT)
			CHECK(ui.on[UI_SWITCH_FAST_MEMORY] && ui.on[UI_SWITCH_LOOP_OPTIMISATION]);
		CHECK(!launcher_do(l, UI_LAUNCH_SWITCH, speed[k], 1, NULL));
		launcher_describe(l, &ui);
		CHECK(!ui.pending && ui.on[speed[k]]);
	}

	/* a drive changed: the startup disk is looked at again, and what that says is said */
	CHECK(launcher_do(l, UI_LAUNCH_CHANGE, 0, 0, path_in("Attach/other.img")) == NULL);
	launcher_describe(l, &ui);
	CHECK(ui.pending && ui.can_start && checks == 2 && strstr(ui.status, "Starts up from"));
	check_result = false;
	CHECK(launcher_do(l, UI_LAUNCH_CHANGE, 0, 0, path_in("Attach/hd.img")) == NULL);
	CHECK(launcher_do(l, UI_LAUNCH_ADD_EMPTY_CDROM, 0, 0, NULL) == NULL);
	launcher_describe(l, &ui);
	CHECK(ui.pending && !ui.can_start && strstr(ui.status, "No ROM"));
	check_result = true;
	CHECK(launcher_do(l, UI_LAUNCH_REMOVE, 1, 0, NULL) == NULL);
	launcher_describe(l, &ui);
	CHECK(!ui.pending && ui.can_start);

	/* the news is what the last thing done said (and what's said when it can't be done) */
	for (unsigned k = 1; k < 8; k++)
		CHECK(!launcher_do(l, UI_LAUNCH_ADD_EMPTY_CDROM, 0, 0, NULL));
	const char *msg = launcher_do(l, UI_LAUNCH_ADD_EMPTY_CDROM, 0, 0, NULL);
	CHECK(msg != NULL);
	launcher_describe(l, &ui);
	CHECK(msg && !strcmp(ui.news, msg));
	l->news[0] = '\0';
	l->armed = true;
	launcher_describe(l, &ui);
	CHECK(ui.armed && !ui.news[0]);

	/* an image that's gone: it can't be started again, whatever the check says */
	CHECK(unlink(path_in("Attach/hd.img")) == 0);
	launcher_describe(l, &ui);
	CHECK(!ui.can_start && strstr(ui.status, "isn't there"));
	launcher_free(l);                                       /* (the run's settings aren't the launcher's to free) */
	CHECK(file->machine.drives == 8);
	free(file);

	/* a run that was started with options: what's chosen is its own, and the saved machine stays as it was */
	file = calloc(1, sizeof *file);
	settings_init(file);
	file->machine = running;
	launcher_attach(l, file, NULL, true, &running, check, NULL);
	CHECK(launcher_do(l, UI_LAUNCH_RAM, 0, 512, NULL) == NULL);
	CHECK(launcher_do(l, UI_LAUNCH_SCALE, 0, 2, NULL) == NULL);
	launcher_describe(l, &ui);
	CHECK(ui.running && ui.pending && ui.ram_mb == 512 && strstr(ui.kept, "This run only"));
	CHECK(access(session_file, F_OK) != 0);
	/* ... even with a place for it, as the run is only that (the file's path isn't passed for it: but if it were) */
	snprintf(l->path, sizeof l->path, "%s", session_file);
	CHECK(launcher_do(l, UI_LAUNCH_RAM, 0, 64, NULL) == NULL);
	CHECK(access(session_file, F_OK) != 0);
	launcher_free(l);
	free(file);
}

/* The Files page's: a ROM file and a phone book that are there, a settings file that needs only its folder, and none */
static void test_files(struct launcher *l)
{
	struct ui_launcher ui;
	char settings[600];
	snprintf(settings, sizeof settings, "%s/Files/settings.ini", dir);
	mkdir(path_in("Files"), 0755);
	mkdir(path_in("Files/Folder"), 0755);
	touch(path_in("Files/Mac OS ROM"));
	touch(path_in("Files/numbers.txt"));
	touch(path_in("hd.img"));
	CHECK(launcher_init(l, settings, check, NULL));
	struct settings_machine *m = &l->file->machine;
	CHECK(launcher_do(l, UI_LAUNCH_ADD_DISK, 0, 0, path_in("hd.img")) == NULL);
	checks = 0;
	launcher_describe(l, &ui);
	CHECK(checks == 1);

	CHECK_EQ(ui.throttle_mhz, 0);
	for (int i = 1; i < CPU_PRESETS; i++) {
		unsigned mhz = cpu_presets[i].mhz, fraction = 0;
		CHECK(cpu_preset_index(mhz) == i);
		CHECK(!launcher_do(l, UI_LAUNCH_THROTTLE, 0, (int)mhz, NULL));
		launcher_describe(l, &ui);
		CHECK_EQ(ui.throttle_mhz, mhz);
		uint64_t ns = 0;
		for (unsigned j = 0; j < mhz; j++)
			ns += throttle_ns(mhz, 1, &fraction);
		CHECK_EQ(ns, mhz <= 40 ? 1600 : 1000);
		CHECK_EQ(fraction, 0);
	}
	CHECK(file_says(settings, "cpu-throttle = 1000"));
	CHECK(!launcher_do(l, UI_LAUNCH_THROTTLE, 0, 0, NULL));
	CHECK(!file_says(settings, "cpu-throttle = 1000"));

	CHECK_EQ(ui.keyboard, KEYBOARD_DEFAULT);
	for (int i = 0; i < KEYBOARD_KINDS; i++) {
		char line[64];
		CHECK(!launcher_do(l, UI_LAUNCH_KEYBOARD, 0, keyboard_kinds[i].handler, NULL));
		launcher_describe(l, &ui);
		CHECK_EQ(ui.keyboard, keyboard_kinds[i].handler);
		snprintf(line, sizeof line, "keyboard = %s\n", keyboard_kinds[i].name);
		CHECK(file_says(settings, line));
	}
	CHECK(!launcher_do(l, UI_LAUNCH_KEYBOARD, 0, 3, NULL));         /* (not a keyboard: the guest chooses it) */
	launcher_describe(l, &ui);
	CHECK_EQ(ui.keyboard, 4);

	/* the ROM file: it must be there, and a file; typed as ~ or from where Blue is, it's made whole */
	unsigned version = 0x753;
	l->arg = &version;
	CHECK(launcher_do(l, UI_LAUNCH_SWITCH, UI_SWITCH_OLD_WORLD, 1, NULL) == NULL);
	launcher_describe(l, &ui);
	CHECK(!ui.can_start && ui.on[UI_SWITCH_OLD_WORLD] && strstr(ui.status, "ROM"));
	CHECK(strstr(ui.enabler_hint, "7.5.3") && strstr(ui.enabler_hint, "System.Enabler.356_patched_75x76x.bin"));
	CHECK(file_says(settings, "old-world = on"));
	const char *msg = launcher_do(l, UI_LAUNCH_SET_FILE, UI_FILE_ROM, 0, path_in("Files/nothing"));
	CHECK(msg && strstr(msg, "isn't there") && strstr(msg, "nothing") && !m->rom[0]);
	msg = launcher_do(l, UI_LAUNCH_SET_FILE, UI_FILE_ROM, 0, path_in("Files/Folder"));
	CHECK(msg && strstr(msg, "isn't a file") && !m->rom[0]);
	CHECK(launcher_do(l, UI_LAUNCH_SET_FILE, UI_FILE_ROM, 0, path_in("Files/Mac OS ROM")) == NULL);
	CHECK(!strcmp(m->rom, path_in("Files/Mac OS ROM")));
	CHECK(file_says(settings, "rom = ") && file_says(settings, "Files/Mac OS ROM"));
	launcher_describe(l, &ui);
	CHECK(checks == 3 && !strcmp(ui.file[UI_FILE_ROM], m->rom) && !ui.file_missing[UI_FILE_ROM]);      /* (looked at again) */
	CHECK(ui.can_start);
	CHECK(strstr(ui.enabler_hint, "already") && strstr(ui.enabler_hint, "blank"));
	touch(path_in("Other Enabler.bin"));
	CHECK(launcher_do(l, UI_LAUNCH_CHOOSE_FILE, UI_FILE_ENABLER, 0, path_in("Other Enabler.bin")) == NULL);
	launcher_describe(l, &ui);
	CHECK(!strcmp(ui.file[UI_FILE_ENABLER], path_in("Other Enabler.bin")) && !strcmp(ui.file[UI_FILE_ROM], m->rom));
	CHECK(file_says(settings, "enabler = ") && file_says(settings, "Other Enabler.bin"));
	version = 0x712;
	CHECK(!launcher_do(l, UI_LAUNCH_ADD_FLOPPY, 0, 0, path_in("hd.img")));
	CHECK(!launcher_do(l, UI_LAUNCH_SWITCH, UI_SWITCH_BOOT_FLOPPY, 1, NULL));
	launcher_describe(l, &ui);
	CHECK(ui.on[UI_SWITCH_BOOT_FLOPPY] && file_says(settings, "boot-floppy = on"));
	CHECK(strstr(ui.enabler_hint, "7.1.2") && strstr(ui.enabler_hint, "_71x.bin"));
	CHECK(unlink(path_in("Other Enabler.bin")) == 0);
	launcher_describe(l, &ui);
	CHECK(!ui.can_start && ui.file_missing[UI_FILE_ENABLER] && strstr(ui.status, "Mac & Startup"));
	CHECK(strstr(ui.enabler_hint, "_71x.bin"));
	CHECK(launcher_do(l, UI_LAUNCH_SWITCH, UI_SWITCH_OLD_WORLD, 0, NULL) == NULL);
	launcher_describe(l, &ui);
	CHECK(ui.can_start && !ui.file_missing[UI_FILE_ENABLER]);
	CHECK(!ui.enabler_hint[0]);
	CHECK(!ui.on[UI_SWITCH_BOOT_FLOPPY] && !file_says(settings, "boot-floppy = on"));
	CHECK(!launcher_do(l, UI_LAUNCH_REMOVE_FLOPPIES, 0, 0, NULL));
	CHECK(launcher_do(l, UI_LAUNCH_SET_FILE, UI_FILE_ENABLER, 0, "") == NULL && !m->enabler[0] && m->rom[0]);
	CHECK(launcher_do(l, UI_LAUNCH_SET_FILE, UI_FILE_ROM, 0, "") == NULL && !m->rom[0]);              /* (none) */
	CHECK(launcher_do(l, UI_LAUNCH_SET_FILE, UI_FILE_ROM, 0, "  ~/Files/Mac OS ROM  ") == NULL);
	CHECK(!strcmp(m->rom, path_in("Files/Mac OS ROM")));
	char here[700];
	CHECK(getcwd(here, sizeof here) != NULL);
	CHECK(chdir(path_in("Files")) == 0);
	CHECK(launcher_do(l, UI_LAUNCH_SET_FILE, UI_FILE_PHONEBOOK, 0, "numbers.txt") == NULL);
	CHECK(chdir(here) == 0);
	char got[PATH_MAX], want[PATH_MAX];                                     /* (getcwd() gives macOS's /private/var for /var) */
	CHECK(realpath(m->phonebook, got) && realpath(path_in("Files/numbers.txt"), want) && !strcmp(got, want));
	CHECK(m->phonebook[0] == '/');

	/* the settings file (NVRAM): not there is all right, if its folder is; a folder isn't it */
	CHECK(launcher_do(l, UI_LAUNCH_SET_FILE, UI_FILE_NVRAM, 0, path_in("Files/my.nvram")) == NULL);
	CHECK(!strcmp(m->nvram, path_in("Files/my.nvram")));
	launcher_describe(l, &ui);
	CHECK(ui.on[UI_SWITCH_NVRAM] && !ui.file_missing[UI_FILE_NVRAM]);       /* (the switch is that it's set) */
	msg = launcher_do(l, UI_LAUNCH_SET_FILE, UI_FILE_NVRAM, 0, path_in("Files/Folder"));
	CHECK(msg && strstr(msg, "folder") && !strcmp(m->nvram, path_in("Files/my.nvram")));
	msg = launcher_do(l, UI_LAUNCH_SET_FILE, UI_FILE_NVRAM, 0, path_in("Files/no/such/my.nvram"));
	CHECK(msg && strstr(msg, "folder") && strstr(msg, "isn't there"));
	CHECK(launcher_do(l, UI_LAUNCH_SET_FILE, UI_FILE_NVRAM, 0, "") == NULL && !m->nvram[0]);
	launcher_describe(l, &ui);
	CHECK(!ui.on[UI_SWITCH_NVRAM]);

	/* chosen with the browser: the same, but without a path there's no chooser to say; one that's not a file's index does nothing */
	CHECK(launcher_do(l, UI_LAUNCH_CHOOSE_FILE, UI_FILE_ROM, 0, NULL) != NULL);
	CHECK(launcher_do(l, UI_LAUNCH_CHOOSE_FILE, UI_FILE_ROM, 0, path_in("Files/Mac OS ROM")) == NULL && m->rom[0]);
	CHECK(launcher_do(l, UI_LAUNCH_SET_FILE, UI_FILES, 0, "x") == NULL);
	CHECK(launcher_do(l, UI_LAUNCH_SET_FILE, -1, 0, "x") == NULL);
	char too_long[SETTINGS_PATH + 8];
	memset(too_long, 'a', sizeof too_long - 1);
	too_long[0] = '/';
	too_long[sizeof too_long - 1] = '\0';
	msg = launcher_do(l, UI_LAUNCH_SET_FILE, UI_FILE_ROM, 0, too_long);
	CHECK(msg && strstr(msg, "too long") && !strcmp(m->rom, path_in("Files/Mac OS ROM")));

	/* a ROM file or phone book that's gone stops it, with where to put it right */
	CHECK(unlink(path_in("Files/numbers.txt")) == 0);
	launcher_describe(l, &ui);
	CHECK(!ui.can_start && ui.file_missing[UI_FILE_PHONEBOOK] && strstr(ui.status, "numbers.txt") &&
	      strstr(ui.status, "Modem"));
	touch(path_in("Files/numbers.txt"));
	CHECK(unlink(path_in("Files/Mac OS ROM")) == 0);
	launcher_describe(l, &ui);
	CHECK(!ui.can_start && ui.file_missing[UI_FILE_ROM] && strstr(ui.status, "Mac OS ROM") && strstr(ui.status, "Mac & Startup"));
	CHECK(launcher_do(l, UI_LAUNCH_SET_FILE, UI_FILE_ROM, 0, "") == NULL);
	launcher_describe(l, &ui);
	CHECK(ui.can_start);
	launcher_free(l);
}

/* What's used is kept among what was used lately, newest first, by kind, and offered if it's still there */
static void test_recent(struct launcher *l)
{
	struct ui_launcher ui;
	char settings[600], floppy[700];
	snprintf(settings, sizeof settings, "%s/Recent/settings.ini", dir);
	snprintf(floppy, sizeof floppy, "%s/Recent/Floppy.img", dir);
	mkdir(path_in("Recent"), 0755);
	mkdir(path_in("Recent/Shared"), 0755);
	CHECK_EQ(disk_create(floppy, 1440u << 10, "Floppy", false), 0);
	touch(path_in("Recent/one.img"));
	touch(path_in("Recent/two.img"));
	touch(path_in("Recent/Mac.iso"));
	CHECK(launcher_init(l, settings, check, NULL));
	const struct settings *f = l->file;
	CHECK(launcher_do(l, UI_LAUNCH_ADD_EMPTY_CDROM, 0, 0, NULL) == NULL);          /* (an empty drive has no image to keep) */
	CHECK(launcher_do(l, UI_LAUNCH_REMOVE, 0, 0, NULL) == NULL);
	for (unsigned k = 0; k < SETTINGS_RECENTS; k++)
		CHECK_EQ(f->recents[k], 0);
	CHECK(launcher_do(l, UI_LAUNCH_ADD_DISK, 0, 0, path_in("Recent/one.img")) == NULL);
	CHECK(launcher_do(l, UI_LAUNCH_ADD_DISK, 0, 0, path_in("Recent/two.img")) == NULL);
	CHECK(launcher_do(l, UI_LAUNCH_ADD_CDROM, 0, 0, path_in("Recent/Mac.iso")) == NULL);
	CHECK(launcher_do(l, UI_LAUNCH_ADD_FLOPPY, 0, 0, floppy) == NULL);
	CHECK(launcher_do(l, UI_LAUNCH_SHARE, 0, 0, path_in("Recent/Shared")) == NULL);
	CHECK_EQ(f->recents[SETTINGS_RECENT_DISK], 2);
	CHECK(!strcmp(f->recent[SETTINGS_RECENT_DISK][0], path_in("Recent/two.img")) &&
	      !strcmp(f->recent[SETTINGS_RECENT_DISK][1], path_in("Recent/one.img")));
	CHECK(f->recents[SETTINGS_RECENT_CDROM] == 1 && !strcmp(f->recent[SETTINGS_RECENT_CDROM][0], path_in("Recent/Mac.iso")));
	CHECK(f->recents[SETTINGS_RECENT_FLOPPY] == 1 && !strcmp(f->recent[SETTINGS_RECENT_FLOPPY][0], floppy));
	CHECK(f->recents[SETTINGS_RECENT_FOLDER] == 1 && !strcmp(f->recent[SETTINGS_RECENT_FOLDER][0], path_in("Recent/Shared")));
	CHECK(file_says(settings, "[recent]") && file_says(settings, "disk = ") && file_says(settings, "Recent/two.img"));
	/* another image for a drive is used too (a CD's, as a CD) */
	CHECK(launcher_do(l, UI_LAUNCH_CHANGE, 0, 0, path_in("Recent/one.img")) == NULL);
	CHECK(!strcmp(f->recent[SETTINGS_RECENT_DISK][0], path_in("Recent/one.img")) && f->recents[SETTINGS_RECENT_DISK] == 2);
	CHECK(launcher_do(l, UI_LAUNCH_CHANGE, 2, 0, path_in("Recent/two.img")) == NULL);       /* (the CD-ROM drive, the third) */
	CHECK(!strcmp(f->recent[SETTINGS_RECENT_CDROM][0], path_in("Recent/two.img")) && f->recents[SETTINGS_RECENT_CDROM] == 2);
	/* a new disk made, and a drop (which is told by what it is) */
	CHECK(launcher_do(l, UI_LAUNCH_REMOVE, 2, 0, NULL) == NULL);
	CHECK(launcher_do(l, UI_LAUNCH_NEW_DISK, 0, 500, NULL) == NULL);
	CHECK(strstr(f->recent[SETTINGS_RECENT_DISK][0], "Macintosh HD.img") != NULL);
	CHECK(launcher_do(l, UI_LAUNCH_REMOVE_SHARE, 0, 0, NULL) == NULL);             /* (the share took a drive's place) */
	touch(path_in("Recent/dropped.iso"));
	CHECK(launcher_drop(l, path_in("Recent/dropped.iso")) == NULL);
	CHECK(!strcmp(f->recent[SETTINGS_RECENT_CDROM][0], path_in("Recent/dropped.iso")));
	/* what couldn't be added isn't kept (the eight drives are there) */
	for (unsigned k = 4; k < 8; k++)
		CHECK(!launcher_do(l, UI_LAUNCH_ADD_EMPTY_CDROM, 0, 0, NULL));
	unsigned before = f->recents[SETTINGS_RECENT_DISK];
	touch(path_in("Recent/fourth.img"));
	const char *no_room = launcher_do(l, UI_LAUNCH_ADD_DISK, 0, 0, path_in("Recent/fourth.img"));
	CHECK(no_room && strstr(no_room, "eight drives"));
	CHECK_EQ(f->recents[SETTINGS_RECENT_DISK], before);
	for (unsigned k = 0; k < f->recents[SETTINGS_RECENT_DISK]; k++)
		CHECK(!strstr(f->recent[SETTINGS_RECENT_DISK][k], "fourth.img"));

	/* shown: only what's there; the files are asked of, not changed */
	launcher_describe(l, &ui);
	CHECK(ui.recents[SETTINGS_RECENT_FLOPPY] == 1 && !strcmp(ui.recent[SETTINGS_RECENT_FLOPPY][0], floppy));
	unsigned shown = ui.recents[SETTINGS_RECENT_DISK];
	CHECK(unlink(path_in("Recent/one.img")) == 0);
	launcher_describe(l, &ui);
	CHECK(ui.recents[SETTINGS_RECENT_DISK] + 1 == shown);
	CHECK(f->recents[SETTINGS_RECENT_DISK] >= shown);                       /* (still remembered: it may come back) */
	for (unsigned k = 0; k < ui.recents[SETTINGS_RECENT_DISK]; k++)
		CHECK(strcmp(ui.recent[SETTINGS_RECENT_DISK][k], path_in("Recent/one.img")));
	/* and kept in the file for the next time */
	struct launcher *again = malloc(sizeof *again);
	CHECK(launcher_init(again, settings, check, NULL));
	CHECK(again->file->recents[SETTINGS_RECENT_CDROM] == f->recents[SETTINGS_RECENT_CDROM] &&
	      !strcmp(again->file->recent[SETTINGS_RECENT_CDROM][0], path_in("Recent/dropped.iso")));
	launcher_free(again);
	free(again);
	launcher_free(l);
}

/* Machines: made, switched between, copied, renamed and deleted, each kept in the file, with its own NVRAM */
static void test_machines(struct launcher *l)
{
	struct ui_launcher ui;
	char settings[600];
	snprintf(settings, sizeof settings, "%s/Machines/settings.ini", dir);
	touch(path_in("hd.img"));
	touch(path_in("9.iso"));
	CHECK(launcher_init(l, settings, check, NULL));
	const struct settings *f = l->file;
	launcher_describe(l, &ui);
	CHECK(ui.machines == 1 && !strcmp(ui.machine[0], "Mac") && ui.machines_edit);

	/* another made from the one that has no name: that's "Mac", then (in the file too), and the other is the one chosen */
	CHECK(launcher_do(l, UI_LAUNCH_ADD_DISK, 0, 0, path_in("hd.img")) == NULL);
	CHECK(launcher_do(l, UI_LAUNCH_MACHINE_NEW, 0, 0, "Unnamed's other") == NULL);
	CHECK(!strcmp(f->machine.name, "Unnamed's other") && !strcmp(f->spare[0].name, "Mac") && f->spare[0].drives == 1);
	CHECK(file_says(settings, "[machine Mac]") && !file_says(settings, "[machine ]"));
	CHECK(launcher_do(l, UI_LAUNCH_MACHINE_SWITCH, 0, 0, "Mac") == NULL && f->spares == 1 && !strcmp(f->spare[0].name, "Unnamed's other"));
	CHECK(launcher_do(l, UI_LAUNCH_MACHINE_DELETE, 0, 0, NULL) == NULL);                   /* (back to the one) */
	CHECK(f->spares == 0 && !strcmp(f->machine.name, "Unnamed's other"));
	CHECK(launcher_do(l, UI_LAUNCH_MACHINE_RENAME, 0, 0, "Mac") == NULL);
	CHECK(launcher_do(l, UI_LAUNCH_REMOVE, 0, 0, NULL) == NULL);                            /* (what it had: nothing) */
	CHECK(launcher_do(l, UI_LAUNCH_ADD_DISK, 0, 0, path_in("hd.img")) == NULL);

	/* named, then another made: it's the one chosen, with nothing in it, and its own NVRAM file's place */
	CHECK(launcher_do(l, UI_LAUNCH_MACHINE_RENAME, 0, 0, "Mac OS 9") == NULL);
	CHECK(launcher_do(l, UI_LAUNCH_SWITCH, UI_SWITCH_SWAP_OPTION_COMMAND, 1, NULL) == NULL);
	CHECK(launcher_do(l, UI_LAUNCH_MACHINE_NEW, 0, 0, "  Mac OS 8.6  ") == NULL);
	CHECK(!launcher_switch(l, UI_SWITCH_SWAP_OPTION_COMMAND) && f->spare[0].swap_option_command == 1);
	CHECK(!strcmp(f->machine.name, "Mac OS 8.6") && f->machine.drives == 0 && f->spares == 1);
	CHECK(!strcmp(f->spare[0].name, "Mac OS 9") && f->spare[0].drives == 1);
	CHECK(!strcmp(f->machine.nvram, path_in("Machines/Mac OS 8.6.nvram")));
	CHECK(file_says(settings, "[machine Mac OS 9]") && file_says(settings, "name = Mac OS 8.6"));
	checks = 0;
	launcher_describe(l, &ui);
	CHECK(!ui.can_start && strstr(ui.status, "Nothing to start up from") && ui.machines == 2);
	CHECK(!strcmp(ui.machine[0], "Mac OS 8.6") && !strcmp(ui.machine[1], "Mac OS 9"));
	/* a name that's another's, or no name, or one with a ]: said, and nothing made */
	const char *msg = launcher_do(l, UI_LAUNCH_MACHINE_NEW, 0, 0, "mac os 9");
	CHECK(msg && strstr(msg, "called that") && f->spares == 1);
	msg = launcher_do(l, UI_LAUNCH_MACHINE_NEW, 0, 0, "   ");
	CHECK(msg && strstr(msg, "name") && f->spares == 1);
	msg = launcher_do(l, UI_LAUNCH_MACHINE_NEW, 0, 0, "a]b");
	CHECK(msg && strstr(msg, "]") && f->spares == 1);
	msg = launcher_do(l, UI_LAUNCH_MACHINE_RENAME, 0, 0, "MAC OS 9");
	CHECK(msg && strstr(msg, "called that") && !strcmp(f->machine.name, "Mac OS 8.6"));

	/* going between them: what each has, and the startup disk looked at again */
	CHECK(launcher_do(l, UI_LAUNCH_ADD_CDROM, 0, 0, path_in("9.iso")) == NULL);
	CHECK(launcher_do(l, UI_LAUNCH_MACHINE_SWITCH, 0, 0, "mac os 9") == NULL);
	CHECK(!strcmp(f->machine.name, "Mac OS 9") && f->machine.drives == 1 && !f->machine.drive[0].cdrom);
	CHECK(!strcmp(f->spare[0].name, "Mac OS 8.6") && f->spare[0].drives == 1 && f->spare[0].drive[0].cdrom);
	launcher_describe(l, &ui);
	CHECK(ui.can_start && checks > 0 && !strcmp(ui.machine[0], "Mac OS 9") && !strcmp(ui.machine[1], "Mac OS 8.6"));
	msg = launcher_do(l, UI_LAUNCH_MACHINE_SWITCH, 0, 0, "Nothing");
	CHECK(msg && strstr(msg, "no machine"));
	CHECK(launcher_do(l, UI_LAUNCH_MACHINE_SWITCH, 0, 0, "Mac OS 9") == NULL);        /* (the one chosen: as it is) */
	CHECK(!strcmp(f->machine.name, "Mac OS 9"));

	/* a copy: what the one chosen has, with an NVRAM of its own that has what the first's had */
	char nvram[SETTINGS_PATH];
	snprintf(nvram, sizeof nvram, "%s", f->machine.nvram);
	CHECK(nvram[0]);
	FILE *n = fopen(nvram, "w");
	CHECK(n != NULL);
	if (n) {
		fputs("Mac OS's settings", n);
		fclose(n);
	}
	CHECK(launcher_do(l, UI_LAUNCH_MACHINE_DUPLICATE, 0, 0, "Mac OS 9 copy") == NULL);
	CHECK(!strcmp(f->machine.name, "Mac OS 9 copy") && f->machine.drives == 1 && f->spares == 2);
	CHECK(!strcmp(f->machine.nvram, path_in("Machines/Mac OS 9 copy.nvram")) && strcmp(f->machine.nvram, nvram));
	CHECK(file_says(f->machine.nvram, "Mac OS's settings"));
	CHECK(file_says(nvram, "Mac OS's settings"));                                      /* (the first's is as it was) */

	/* deleted: the first of the others by name is the one chosen, and the images and NVRAM files stay */
	CHECK(launcher_do(l, UI_LAUNCH_MACHINE_DELETE, 0, 0, NULL) == NULL);
	CHECK(f->spares == 1 && !strcmp(f->machine.name, "Mac OS 8.6") && !strcmp(f->spare[0].name, "Mac OS 9"));
	CHECK(access(path_in("Machines/Mac OS 9 copy.nvram"), F_OK) == 0 && access(path_in("hd.img"), F_OK) == 0);
	CHECK(launcher_do(l, UI_LAUNCH_MACHINE_DELETE, 0, 0, NULL) == NULL);
	CHECK(f->spares == 0 && !strcmp(f->machine.name, "Mac OS 9"));
	msg = launcher_do(l, UI_LAUNCH_MACHINE_DELETE, 0, 0, NULL);                         /* (the only one) */
	CHECK(msg && strstr(msg, "only") && f->spares == 0);

	/* kept for the next time, in the file's order */
	CHECK(launcher_do(l, UI_LAUNCH_MACHINE_NEW, 0, 0, "Second") == NULL);
	struct launcher *again = malloc(sizeof *again);
	CHECK(launcher_init(again, settings, check, NULL));
	CHECK(!strcmp(again->file->machine.name, "Second") && again->file->spares == 1 &&
	      !strcmp(again->file->spare[0].name, "Mac OS 9"));
	launcher_free(again);
	free(again);

	/* a run's: the machines are chosen before the Mac starts, and a session has only its own */
	struct settings_machine running = f->machine;
	struct settings *file = calloc(1, sizeof *file);
	settings_init(file);
	file->machine = running;
	launcher_attach(l, file, settings, false, &running, check, NULL);
	msg = launcher_do(l, UI_LAUNCH_MACHINE_NEW, 0, 0, "Another");
	CHECK(msg && strstr(msg, "before") && file->spares == 0);
	launcher_describe(l, &ui);
	CHECK(!ui.machines_edit);
	launcher_attach(l, file, NULL, true, &running, check, NULL);
	msg = launcher_do(l, UI_LAUNCH_MACHINE_NEW, 0, 0, "Another");
	CHECK(msg && strstr(msg, "options") && file->spares == 0);
	free(file);
	launcher_free(l);
}

/* ---- the Devices page: forwarded ports, the modem's address and the USB devices ---- */

/* A free port of the host's: asked of the system, and let go of */
static unsigned free_port(void)
{
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	struct sockaddr_in sin = { .sin_family = AF_INET, .sin_addr = { htonl(0x7F000001) } };
	socklen_t len = sizeof sin;
	unsigned port = 0;
	if (fd >= 0 && bind(fd, (struct sockaddr *)&sin, sizeof sin) == 0 && getsockname(fd, (struct sockaddr *)&sin, &len) == 0)
		port = ntohs(sin.sin_port);
	if (fd >= 0)
		close(fd);
	return port;
}

/* The host's USB devices, as a test has them: what's plugged in, and what's on the Mac's ports */
static struct launcher_usb host_usb[4];
static unsigned host_usbs;
static unsigned usb_listed;

static unsigned usb_source(void *arg, struct launcher_usb *out, unsigned max, char *why, size_t why_size)
{
	(void)arg;
	usb_listed++;
	if (!host_usbs)
		snprintf(why, why_size, "libusb isn't there");
	for (unsigned k = 0; k < host_usbs && k < max; k++)
		out[k] = host_usb[k];
	return host_usbs < max ? host_usbs : max;
}

static void plug(unsigned k, const char *id, unsigned vendor, unsigned product, unsigned speed, const char *name, bool held)
{
	host_usb[k] = (struct launcher_usb){ .info = { .vendor = (uint16_t)vendor, .product = (uint16_t)product, .speed = speed, .held = held } };
	snprintf(host_usb[k].info.id, sizeof host_usb[k].info.id, "%s", id);
	snprintf(host_usb[k].info.name, sizeof host_usb[k].info.name, "%s", name);
}

static void test_devices(struct launcher *l)
{
	struct ui_launcher ui;
	struct settings_machine *m;
	char settings[600], text[200];
	snprintf(settings, sizeof settings, "%s/Devices/settings.ini", dir);
	mkdir(path_in("Devices"), 0755);
	touch(path_in("Devices/hd.img"));
	CHECK(launcher_init(l, settings, check, NULL));
	m = &l->file->machine;
	CHECK(launcher_do(l, UI_LAUNCH_ADD_DISK, 0, 0, path_in("Devices/hd.img")) == NULL);

	/* nothing yet: no ports forwarded, no address, no devices, and the network said in words */
	launcher_describe(l, &ui);
	CHECK(ui.forwards == 0 && !ui.modem_listen[0] && ui.usbs == 0 && ui.usbs_saved == 0);
	CHECK(strstr(ui.net_info, "10.0.2.15") || strstr(ui.net_info, "libslirp"));

	/* a forwarded port: kept as typed, this computer only unless it says; the same again, or nonsense, is said */
	unsigned p1 = free_port(), p2 = free_port(), p3 = free_port();
	CHECK(p1 && p2 && p3 && p1 != p2 && p2 != p3 && p1 != p3);
	snprintf(text, sizeof text, "tcp %u 80", p1);
	CHECK(launcher_do(l, UI_LAUNCH_FORWARD_ADD, 0, 0, text) == NULL);
	CHECK(m->forwards == 1 && m->forward[0].host_port == p1 && m->forward[0].guest_port == 80 && !m->forward[0].udp &&
	      !strcmp(m->forward[0].address, "127.0.0.1"));
	snprintf(text, sizeof text, "forward = tcp %u 80", p1);
	CHECK(file_says(settings, text));
	const char *msg = launcher_do(l, UI_LAUNCH_FORWARD_ADD, 0, 0, text + 10);
	CHECK(msg && strstr(msg, "forwarded already") && m->forwards == 1);
	snprintf(text, sizeof text, "udp 0.0.0.0:%u 5000", p2);
	CHECK(launcher_do(l, UI_LAUNCH_FORWARD_ADD, 0, 0, text) == NULL && m->forwards == 2);
	CHECK(m->forward[1].udp && !strcmp(m->forward[1].address, "0.0.0.0"));
	msg = launcher_do(l, UI_LAUNCH_FORWARD_ADD, 0, 0, "tcp 80");
	CHECK(msg && strstr(msg, "tcp 8080 80") && m->forwards == 2);
	msg = launcher_do(l, UI_LAUNCH_FORWARD_ADD, 0, 0, "tcp 70000 80");
	CHECK(msg && strstr(msg, "1 to 65535") && m->forwards == 2);
	/* a port the host can't give isn't kept: one that's used */
	int held = socket(AF_INET, SOCK_STREAM, 0);
	struct sockaddr_in sin = { .sin_family = AF_INET, .sin_addr = { htonl(0x7F000001) } };
	socklen_t len = sizeof sin;
	CHECK(held >= 0 && bind(held, (struct sockaddr *)&sin, sizeof sin) == 0 && listen(held, 1) == 0 &&
	      getsockname(held, (struct sockaddr *)&sin, &len) == 0);
	snprintf(text, sizeof text, "tcp %u 80", ntohs(sin.sin_port));
	msg = launcher_do(l, UI_LAUNCH_FORWARD_ADD, 0, 0, text);
	CHECK(msg && strstr(msg, "using it already") && m->forwards == 2);
	close(held);
	CHECK(launcher_do(l, UI_LAUNCH_FORWARD_ADD, 0, 0, NULL) == NULL);
	launcher_describe(l, &ui);
	CHECK(ui.forwards == 2 && ui.forward[0].host_port == p1 && !ui.forward[0].udp && ui.forward[1].udp &&
	      !strcmp(ui.forward[1].address, "0.0.0.0") && ui.forward[1].guest_port == 5000);
	/* ... taken away by its number (one that isn't there does nothing) */
	CHECK(launcher_do(l, UI_LAUNCH_FORWARD_REMOVE, 5, 0, NULL) == NULL && m->forwards == 2);
	CHECK(launcher_do(l, UI_LAUNCH_FORWARD_REMOVE, -1, 0, NULL) == NULL && m->forwards == 2);
	CHECK(launcher_do(l, UI_LAUNCH_FORWARD_REMOVE, 0, 0, NULL) == NULL);
	CHECK(m->forwards == 1 && m->forward[0].udp && m->forward[0].host_port == p2);
	/* as many as there's room for */
	unsigned added = 1;
	for (unsigned k = 0; k < SETTINGS_FORWARDS + 2; k++) {
		snprintf(text, sizeof text, "tcp %u 80", free_port());
		if (!launcher_do(l, UI_LAUNCH_FORWARD_ADD, 0, 0, text))
			added++;
	}
	CHECK_EQ(m->forwards, SETTINGS_FORWARDS);
	msg = launcher_do(l, UI_LAUNCH_FORWARD_ADD, 0, 0, "tcp 54321 80");
	CHECK(msg && strstr(msg, "as many"));
	while (m->forwards > 1)
		CHECK(launcher_do(l, UI_LAUNCH_FORWARD_REMOVE, 1, 0, NULL) == NULL);
	(void)added;

	/* the modem's address: kept as typed (spaces round it go), none with nothing, a fault said */
	CHECK(launcher_do(l, UI_LAUNCH_MODEM_LISTEN, 0, 0, "  0.0.0.0:2323 ") == NULL && !strcmp(m->modem_listen, "0.0.0.0:2323"));
	CHECK(file_says(settings, "modem-listen = 0.0.0.0:2323"));
	msg = launcher_do(l, UI_LAUNCH_MODEM_LISTEN, 0, 0, "somewhere");
	CHECK(msg && strstr(msg, "isn't a port") && !strcmp(m->modem_listen, "0.0.0.0:2323"));
	CHECK(launcher_do(l, UI_LAUNCH_MODEM_LISTEN, 0, 0, "6000") == NULL && !strcmp(m->modem_listen, "6000"));
	launcher_describe(l, &ui);
	CHECK(!strcmp(ui.modem_listen, "6000"));
	CHECK(launcher_do(l, UI_LAUNCH_MODEM_LISTEN, 0, 0, "   ") == NULL && !m->modem_listen[0]);
	CHECK(launcher_do(l, UI_LAUNCH_MODEM_LISTEN, 0, 0, NULL) == NULL);

	struct settings_machine was;
	/* the serial port's device: kept as typed (spaces round it go), a pseudo-terminal, none, a fault said */
	CHECK(launcher_do(l, UI_LAUNCH_SERIAL, 0, 0, "  /dev/cu.usbserial-1410 ") == NULL &&
	      !strcmp(m->serial, "/dev/cu.usbserial-1410"));
	CHECK(file_says(settings, "port = /dev/cu.usbserial-1410"));
	msg = launcher_do(l, UI_LAUNCH_SERIAL, 0, 0, "COM1");
	CHECK(msg && strstr(msg, "device's path") && !strcmp(m->serial, "/dev/cu.usbserial-1410"));
	CHECK(launcher_do(l, UI_LAUNCH_SERIAL, 0, 0, "imagewriter") == NULL);
	CHECK(!strcmp(m->serial, "imagewriter") && file_says(settings, "port = imagewriter"));
	CHECK(launcher_do(l, UI_LAUNCH_SERIAL, 0, 0, "pty") == NULL && !strcmp(m->serial, "pty"));
	launcher_describe(l, &ui);
	CHECK(!strcmp(ui.serial, "pty"));
	CHECK(launcher_do(l, UI_LAUNCH_SERIAL, 0, 0, "   ") == NULL && !m->serial[0]);
	CHECK(launcher_do(l, UI_LAUNCH_SERIAL, 0, 0, NULL) == NULL);
	/* ... and the Mac needs a restart for the port, as it has it in its device tree */
	was = *m;
	CHECK(launcher_do(l, UI_LAUNCH_SERIAL, 0, 0, "pty") == NULL);
	CHECK(machinecfg_restart_needed(&was, m));
	CHECK(launcher_do(l, UI_LAUNCH_SERIAL, 0, 0, "") == NULL);
	CHECK(!machinecfg_restart_needed(&was, m));

	/* the machine needs a restart for the modem's address, not for the ports forwarded or the devices */
	was = *m;
	CHECK(launcher_do(l, UI_LAUNCH_MODEM_LISTEN, 0, 0, "7000") == NULL);
	CHECK(machinecfg_restart_needed(&was, m));
	was = *m;
	snprintf(text, sizeof text, "tcp %u 80", p3);
	CHECK(launcher_do(l, UI_LAUNCH_FORWARD_ADD, 0, 0, text) == NULL);
	CHECK(!machinecfg_restart_needed(&was, m));

	/* USB: nothing listed until it's asked, then what the source gives, the Mac's chosen ones marked */
	launcher_usb_source(l, usb_source, NULL);
	host_usbs = 0;
	usb_listed = 0;
	launcher_describe(l, &ui);
	CHECK(ui.usbs == 0 && usb_listed == 0);
	CHECK(launcher_do(l, UI_LAUNCH_USB_REFRESH, 0, 0, NULL) == NULL && usb_listed == 1);
	launcher_describe(l, &ui);
	CHECK(ui.usbs == 0 && strstr(ui.usb_why, "libusb isn't there"));
	plug(0, "1-2", 0x046d, 0xc077, USB_SPEED_LOW, "Logitech USB Receiver", false);
	plug(1, "1-3.1", 0x0781, 0x5581, USB_SPEED_FULL, "SanDisk Ultra", true);
	plug(2, "2-1", 0x1234, 0x5678, USB_SPEED_HIGH, "A fast thing", false);
	host_usbs = 3;
	CHECK(launcher_do(l, UI_LAUNCH_USB_REFRESH, 0, 0, NULL) == NULL);
	launcher_describe(l, &ui);
	CHECK(ui.usbs == 3 && !ui.usb_why[0] && ui.usbs_saved == 0);
	CHECK(!strcmp(ui.usb[0].spec, "046d:c077") && !strcmp(ui.usb[0].name, "Logitech USB Receiver") &&
	      !strcmp(ui.usb[0].about, "046d:c077, low speed") && ui.usb[0].present && !ui.usb[0].saved && !ui.usb[0].why_not[0]);
	CHECK(ui.usb[1].password == (geteuid() != 0) && !ui.usb[1].why_not[0]);
	CHECK(!ui.usb[2].why_not[0] && strstr(ui.usb[2].about, "high speed"));     /* (Mac OS has it at full speed) */
	/* chosen: kept by VID:PID, with its name */
	CHECK(launcher_do(l, UI_LAUNCH_USB_SET, 0, 1, "046d:c077") == NULL);
	CHECK(m->usbs == 1 && !strcmp(m->usb[0].spec, "046d:c077") && !strcmp(m->usb[0].name, "Logitech USB Receiver"));
	CHECK(file_says(settings, "device = 046d:c077 Logitech USB Receiver"));
	launcher_describe(l, &ui);
	CHECK(ui.usbs_saved == 1 && ui.usb[0].saved && !ui.usb[1].saved);
	CHECK(launcher_do(l, UI_LAUNCH_USB_SET, 0, 1, "0781:5581") == NULL && m->usbs == 2);
	launcher_describe(l, &ui);
	CHECK(ui.usbs_saved == 2 && strstr(ui.usb[2].why_not, "two USB ports"));    /* (the fast one: no room for it) */
	msg = launcher_do(l, UI_LAUNCH_USB_SET, 0, 1, "1-5");
	CHECK(msg && strstr(msg, "two USB ports") && m->usbs == 2);
	msg = launcher_do(l, UI_LAUNCH_USB_SET, 0, 1, "nonsense");
	CHECK(msg && strstr(msg, "VID:PID") && m->usbs == 2);
	/* a keyboard macOS's driver has isn't taken by the helper, which would ask for a password for nothing: it can't be ticked */
	plug(3, "1-7", 0x3434, 0x01a1, USB_SPEED_FULL, "Keychron Q10", true);
	host_usb[3].info.keyboard = true;
	host_usbs = 4;
	CHECK(launcher_do(l, UI_LAUNCH_USB_SET, 0, 0, "0781:5581") == NULL && m->usbs == 1);
	CHECK(launcher_do(l, UI_LAUNCH_USB_REFRESH, 0, 0, NULL) == NULL);
	launcher_describe(l, &ui);
	CHECK(ui.usbs == 4 && !strcmp(ui.usb[3].name, "Keychron Q10") && !ui.usb[3].saved);
	if (geteuid() != 0) {
		CHECK(strstr(ui.usb[3].why_not, "keyboard") && strstr(ui.usb[3].why_not, "sudo") && !ui.usb[3].password);
	} else {
		CHECK(!ui.usb[3].why_not[0]);                           /* (as root, it's taken as it is) */
	}
	CHECK(launcher_do(l, UI_LAUNCH_USB_SET, 0, 1, "0781:5581") == NULL && m->usbs == 2);
	host_usbs = 2;
	CHECK(launcher_do(l, UI_LAUNCH_USB_REFRESH, 0, 0, NULL) == NULL);

	/* one that's saved and unplugged stays in the list, by the name it had */
	host_usbs = 2;
	CHECK(launcher_do(l, UI_LAUNCH_USB_REFRESH, 0, 0, NULL) == NULL);
	host_usb[0] = host_usb[1];
	host_usbs = 1;
	CHECK(launcher_do(l, UI_LAUNCH_USB_REFRESH, 0, 0, NULL) == NULL);
	launcher_describe(l, &ui);
	CHECK(ui.usbs == 2 && ui.usb[0].present && ui.usb[0].saved && !ui.usb[1].present && ui.usb[1].saved &&
	      !strcmp(ui.usb[1].spec, "046d:c077") && !strcmp(ui.usb[1].name, "Logitech USB Receiver") && !ui.usb[1].about[0]);
	/* ... and is taken out of it by its row's spec */
	CHECK(launcher_do(l, UI_LAUNCH_USB_SET, 0, 0, "046d:c077") == NULL && m->usbs == 1);
	launcher_describe(l, &ui);
	CHECK(ui.usbs == 1 && !strcmp(ui.usb[0].spec, "0781:5581") && ui.usb[0].saved);
	CHECK(launcher_do(l, UI_LAUNCH_USB_SET, 0, 0, "046d:c077") == NULL && m->usbs == 1);      /* (not there: nothing) */
	/* a device saved by where it's plugged in is the one in that place, and its row sets that */
	CHECK(launcher_do(l, UI_LAUNCH_USB_SET, 0, 0, "0781:5581") == NULL && m->usbs == 0);
	CHECK(launcher_do(l, UI_LAUNCH_USB_SET, 0, 1, "1-3.1") == NULL && m->usbs == 1 && !strcmp(m->usb[0].spec, "1-3.1"));
	launcher_describe(l, &ui);
	CHECK(ui.usbs == 1 && ui.usb[0].present && ui.usb[0].saved && !strcmp(ui.usb[0].spec, "1-3.1") && ui.usbs_saved == 1);
	/* An unknown or pre-8.1 startup system keeps saved devices but skips
	 * host access. Both the running and staged systems must support USB. */
	unsigned listed = usb_listed;
	CHECK(!launcher_do(l, UI_LAUNCH_SWITCH, UI_SWITCH_OLD_WORLD, 1, NULL));
	CHECK(!launcher_do(l, UI_LAUNCH_USB_REFRESH, 0, 0, NULL));
	launcher_describe(l, &ui);
	CHECK(ui.usb_disabled && !ui.usbs && !ui.usbs_saved && usb_listed == listed);
	CHECK(launcher_do(l, UI_LAUNCH_USB_SET, 0, 0, "1-3.1") != NULL);
	CHECK(m->usbs == 1 && file_says(settings, "device = 1-3.1"));
	unsigned version = 0x753;
	l->arg = &version;
	strcpy(m->rom, path_in("Devices/hd.img"));
	l->check_due = true;
	launcher_describe(l, &ui);
	CHECK(ui.usb_disabled && !ui.gpu_disabled);
	version = 0x810;
	l->check_due = true;
	launcher_describe(l, &ui);
	CHECK(!ui.usb_disabled && !ui.gpu_disabled && ui.usbs_saved == 1);
	CHECK(!launcher_do(l, UI_LAUNCH_USB_REFRESH, 0, 0, NULL));
	CHECK(usb_listed > listed);
	listed = usb_listed;
	l->arg = NULL;
	m->rom[0] = '\0';
	CHECK(!launcher_do(l, UI_LAUNCH_SWITCH, UI_SWITCH_OLD_WORLD, 0, NULL));
	static struct settings_machine running;
	running = *m;
	running.old_world = 1;
	l->running = &running;
	CHECK(!launcher_do(l, UI_LAUNCH_USB_REFRESH, 0, 0, NULL));
	launcher_describe(l, &ui);
	CHECK(ui.usb_disabled && !ui.usbs && usb_listed == listed);
	l->running_version = 0x810;
	launcher_describe(l, &ui);
	CHECK(!ui.usb_disabled && ui.usbs_saved == 1);
	l->running = NULL;
	launcher_describe(l, &ui);
	CHECK(!ui.usb_disabled && ui.usbs == 1 && ui.usb[0].saved);
	CHECK(launcher_do(l, UI_LAUNCH_USB_SET, 0, 0, "1-3.1") == NULL && m->usbs == 0);

	/* the network in words: off, it says so (and that the ports do nothing) */
	launcher_describe(l, &ui);
	bool slirp = !ui.net_problem;
	CHECK(!slirp || (strstr(ui.net_info, "10.0.2.15") && strstr(ui.net_info, "10.0.2.2") && strstr(ui.net_info, "10.0.2.3")));
	CHECK(launcher_do(l, UI_LAUNCH_SWITCH, UI_SWITCH_NET, 0, NULL) == NULL);
	launcher_describe(l, &ui);
	CHECK(ui.net_problem && (strstr(ui.net_info, "is off") || strstr(ui.net_info, "libslirp")));
	CHECK(launcher_do(l, UI_LAUNCH_SWITCH, UI_SWITCH_NET, 1, NULL) == NULL);

	/* the host's serial devices are listed when the page asks (the USB devices' refresh), whatever the host has */
	CHECK(launcher_do(l, UI_LAUNCH_USB_REFRESH, 0, 0, NULL) == NULL);
	launcher_describe(l, &ui);
	CHECK(ui.serials <= UI_LAUNCH_SERIALS);
	for (unsigned k = 0; k < ui.serials; k++)
		CHECK(!strncmp(ui.serial_name[k], "/dev/", 5));

	/* all of it kept, and read back: ports, address and devices */
	CHECK(launcher_do(l, UI_LAUNCH_USB_SET, 0, 1, "1-3.1") == NULL);
	CHECK(launcher_do(l, UI_LAUNCH_SERIAL, 0, 0, "/dev/ttyUSB7") == NULL);
	struct launcher *again = malloc(sizeof *again);
	CHECK(launcher_init(again, settings, check, NULL));
	CHECK(again->file->machine.forwards == m->forwards && again->file->machine.forwards >= 2 &&
	      !strcmp(again->file->machine.modem_listen, "7000") && again->file->machine.usbs == 1 &&
	      !strcmp(again->file->machine.usb[0].spec, "1-3.1") && !strcmp(again->file->machine.serial, "/dev/ttyUSB7"));
	launcher_free(again);
	free(again);

	/* a machine of its own has its own (a new one has none), and going back finds them there */
	CHECK(launcher_do(l, UI_LAUNCH_MACHINE_NEW, 0, 0, "Server") == NULL);
	CHECK(m->forwards == 0 && !m->modem_listen[0] && m->usbs == 0 && !m->serial[0]);
	CHECK(launcher_do(l, UI_LAUNCH_MACHINE_SWITCH, 0, 0, "Mac") == NULL);
	CHECK(m->forwards >= 2 && !strcmp(m->modem_listen, "7000") && m->usbs == 1 && !strcmp(m->serial, "/dev/ttyUSB7"));
	CHECK(launcher_do(l, UI_LAUNCH_MACHINE_DUPLICATE, 0, 0, "Copy") == NULL);
	CHECK(m->forwards >= 2 && !strcmp(m->modem_listen, "7000") && m->usbs == 1 &&
	      !strcmp(m->serial, "/dev/ttyUSB7"));                                              /* (a copy has them too) */

	/* the launcher's own libusb, without a source: it lists what the host has, if it can, and lets go of it */
	launcher_usb_source(l, NULL, NULL);
	CHECK(launcher_do(l, UI_LAUNCH_USB_REFRESH, 0, 0, NULL) == NULL);
	launcher_describe(l, &ui);
	CHECK(ui.usbs <= UI_LAUNCH_USBS && (ui.usbs || ui.usb_why[0]));
	launcher_free(l);
	CHECK(l->usb_own == NULL);
}

/* ---- the window: the launcher in a real window (SDL's dummy video driver), clicked with SDL's events ---- */

struct window_test {
	struct launcher *l;
	const char *settings;
	unsigned width, height;
	int (*push)(void *event);       /* SDL_PushEvent */
	bool clicked_empty_cd;          /* the file had the drive after a click */
	bool missed_quit;
	bool no_window;
	atomic_bool over;               /* the window's gone */
};

/* An SDL mouse event (a 56-byte union): type, then its fields at SDL2's offsets */
static void push_mouse(struct window_test *t, uint32_t type, int x, int y)
{
	uint8_t e[56];
	memset(e, 0, sizeof e);
	memcpy(e, &type, 4);
	if (type == 0x400) {                                    /* SDL_MOUSEMOTION */
		memcpy(e + 20, &x, 4);
		memcpy(e + 24, &y, 4);
	} else {                                                /* SDL_MOUSEBUTTONDOWN, SDL_MOUSEBUTTONUP */
		e[16] = 1;                                      /* (the left button) */
		e[17] = type == 0x401;                          /* (pressed or released) */
		e[18] = 1;
		memcpy(e + 20, &x, 4);
		memcpy(e + 24, &y, 4);
	}
	t->push(e);
}

static void click_at(struct window_test *t, int x, int y)
{
	push_mouse(t, 0x400, x, y);
	usleep(150000);
	push_mouse(t, 0x401, x, y);
	usleep(150000);
	push_mouse(t, 0x402, x, y);
	usleep(250000);
}

/*
 * What a user does: clicks Empty CD-ROM Drive, then Quit (the box is in the window's middle). The
 * window takes a moment to be there, so each is clicked again (a second later) until it's had its effect.
 */
static void *clicker(void *arg)
{
	struct window_test *t = arg;
	const int cx = (int)t->width / 2, cy = (int)t->height / 2;
	for (int attempt = 0; attempt < 10 && !t->clicked_empty_cd && !atomic_load(&t->over); attempt++) {
		usleep(1000000);
		click_at(t, cx + 55, cy - 88);         /* Empty CD-ROM Drive with the list empty */
		t->clicked_empty_cd = file_says(t->settings, "cdrom =");
	}
	for (int attempt = 0; attempt < 10 && !atomic_load(&t->over); attempt++) {
		click_at(t, cx - 303, cy + 225);        /* Quit */
		usleep(500000);
	}
	if (!atomic_load(&t->over)) {
		uint32_t quit[14] = { 0x100 };          /* SDL_QUIT: fail instead of hanging if the button moved */
		t->missed_quit = true;
		t->push(quit);
	}
	return NULL;
}

static int window_body(void *arg)
{
	struct window_test *t = arg;
	struct display *d = display_open("Blue", t->width, t->height, false, DISPLAY_SCALE_OWN);
	if (!d) {
		t->no_window = true;
		return -1;
	}
	if (!launcher_init(t->l, t->settings, check, NULL))
		return -1;
	enum launcher_result r = launcher_run(t->l, d, t->width, t->height);
	display_close(d);
	atomic_store(&t->over, true);
	return r == LAUNCHER_QUIT ? 0 : 1;
}

static void test_window(struct launcher *l)
{
	static struct window_test t;
	pthread_t thread;
	char settings[600];
	snprintf(settings, sizeof settings, "%s/Window/settings.ini", dir);
	void *sdl = hostlib_open(HOSTLIB_SDL2);
	if (!sdl) {
		printf("launcher: no SDL2: the window isn't tried\n");
		return;
	}
	t = (struct window_test){ .l = l, .settings = settings, .width = 760, .height = 540 };
	atomic_init(&t.over, false);
	*(void **)&t.push = dlsym(sdl, "SDL_PushEvent");
	if (!t.push)
		return;
	setenv("SDL_VIDEODRIVER", "dummy", 1);
	setenv("SDL_AUDIODRIVER", "dummy", 1);
	CHECK(pthread_create(&thread, NULL, clicker, &t) == 0);
	int rc = display_main(window_body, &t);
	pthread_join(thread, NULL);
	unsetenv("SDL_VIDEODRIVER");
	unsetenv("SDL_AUDIODRIVER");
	if (t.no_window) {
		printf("launcher: no window here (dummy video driver): the window isn't tried\n");
		return;
	}
	CHECK_EQ(rc, 0);
	CHECK(!t.missed_quit);
	CHECK(t.clicked_empty_cd);                              /* (Empty CD-ROM Drive, clicked, made a drive, kept) */
	CHECK(file_says(settings, "cdrom ="));
	launcher_free(l);
}

void test_launcher(void)
{
	const char *tmp = getenv("TMPDIR");
	char *home = getenv("HOME"), saved_home[512] = "";
	snprintf(saved_home, sizeof saved_home, "%s", home ? home : "");
	snprintf(dir, sizeof dir, "%s/blue-launcher-XXXXXX", tmp && tmp[0] ? tmp : "/tmp");
	if (!mkdtemp(dir)) {
		CHECK(!"mkdtemp");
		return;
	}
	setenv("HOME", dir, 1);                 /* (the folders are shown with ~) */
	struct launcher *l = malloc(sizeof *l);
	test_names();
	test_machine(l);
	test_drop(l);
	test_new_disk(l);
	test_attach(l);
	test_files(l);
	test_recent(l);
	test_machines(l);
	test_devices(l);
	test_window(l);
	free(l);
	char cmd[700];
	snprintf(cmd, sizeof cmd, "rm -rf '%s'", dir);
	if (system(cmd))
		CHECK(!"rm");
	if (saved_home[0])
		setenv("HOME", saved_home, 1);
}
