/*
 * Blue's settings file (settings.h): the mappings of the game controllers
 * read and written (and what Blue doesn't know kept), a pad type's found by
 * its GUID or its name, the default for the rest; the file written whole,
 * to a new file then renamed, in folders made for it; where it goes.
 */
#include <dirent.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../src/machinecfg.h"
#include "../src/settings.h"
#include "test.h"

static const char text[] =
	"# someone's comment\n"
	"[Viewer]\n"
	"  window = 800x600   # (Blue doesn't know it)\n"
	"\n"
	"[controller]\n"
	"a = Space\n"
	"B = command-Q\n"
	"leftstickmode = mouse\n"
	"\n"
	"[controller 030000005e040000e002000003090000]\n"
	"name = Xbox Wireless Controller\n"
	"x = Control-Click\n"
	"rightstickmode = Keys\n"
	"rightstickup = W\n"
	"\n"
	"[controller Test Pad]\n"
	"start = Return\n";

static void test_parse(void)
{
	struct settings *s = malloc(sizeof *s);
	char warn[160];
	settings_init(s);
	CHECK(pad_maps_equal(&s->all, &pad_default_map));
	settings_parse(s, text, warn, sizeof warn);
	CHECK(!warn[0]);
	CHECK(s->all.control[PAD_A].key == 0x31 && s->all.control[PAD_B].modifiers == PAD_MOD_COMMAND);
	CHECK(s->all.stick[0] == PAD_STICK_MOUSE && s->all.stick[1] == PAD_STICK_MOUSE);
	CHECK(s->all.control[PAD_Y].key == pad_default_map.control[PAD_Y].key);        /* (no line: Blue's) */
	CHECK_EQ(s->pads, 2);

	/* a type's own: by its GUID (in any case), else its name; the rest, the one for all */
	bool own;
	const struct pad_map *m = settings_pad_map(s, "030000005E040000E002000003090000", "Some Pad", &own);
	CHECK(own && m->control[PAD_X].function == PAD_DO_MOUSE && m->control[PAD_X].modifiers == PAD_MOD_CONTROL);
	CHECK(m->stick[1] == PAD_STICK_KEYS && m->control[PAD_RSTICK_UP].key == 0x0D);
	CHECK(m->control[PAD_A].key == pad_default_map.control[PAD_A].key);    /* (its own: Blue's, not all's) */
	CHECK(!strcmp(s->pad[0].name, "Xbox Wireless Controller"));
	m = settings_pad_map(s, NULL, "Test Pad", &own);
	CHECK(own && m->control[PAD_START].key == 0x24);
	m = settings_pad_map(s, "", "test pad", &own);
	CHECK(own);
	m = settings_pad_map(s, "0300000000000000", "Other", &own);
	CHECK(!own && m == &s->all);

	/* written and read again: the same, and what Blue doesn't know kept */
	size_t len = settings_format(s, NULL, 0);
	char *out = malloc(len + 1);
	CHECK_EQ(settings_format(s, out, len + 1), len);
	CHECK(strstr(out, "[Viewer]\n  window = 800x600   # (Blue doesn't know it)\n") != NULL);
	CHECK(strstr(out, "\n[controller]\n") && strstr(out, "\nb = Command-Q\n") &&
	      strstr(out, "\nleftstickmode = Mouse\n") && strstr(out, "\nrightstickleft = Left Arrow\n"));
	CHECK(strstr(out, "\n[controller 030000005e040000e002000003090000]\nname = Xbox Wireless Controller\n"));
	CHECK(!strstr(out, "someone's comment"));
	CHECK(strstr(out, "\n[sound]\n") && strstr(out, "\nmicrophone = on\n"));
	CHECK(strstr(out, "\n[mouse]\n") && strstr(out, "\nright-click = on\n"));     /* (on unless it's said off) */
	struct settings *again = malloc(sizeof *again);
	settings_init(again);
	settings_parse(again, out, warn, sizeof warn);
	CHECK(!warn[0]);
	CHECK(pad_maps_equal(&again->all, &s->all) && again->pads == 2 &&
	      pad_maps_equal(&again->pad[0].map, &s->pad[0].map) && pad_maps_equal(&again->pad[1].map, &s->pad[1].map));
	char *twice = malloc(len + 1);
	settings_format(again, twice, len + 1);
	CHECK(!strcmp(out, twice));                     /* (the same each time: no lines gather) */
	char small[64];
	CHECK_EQ(settings_format(s, small, sizeof small), len);
	CHECK_EQ(strlen(small), sizeof small - 1);
	free(twice);
	free(out);

	/* sound input: on unless the file says off */
	settings_parse(again, "[sound]\nMicrophone = off\n", warn, sizeof warn);
	CHECK(again->mic_off && !warn[0]);
	size_t mlen = settings_format(again, NULL, 0);
	char *mic = malloc(mlen + 1);
	settings_format(again, mic, mlen + 1);
	CHECK(strstr(mic, "\nmicrophone = off\n") != NULL);
	free(mic);
	settings_parse(again, "[sound]\nmicrophone = maybe\n", warn, sizeof warn);
	CHECK(again->mic_off && strstr(warn, "[sound]"));
	settings_parse(again, "[Sound]\nmicrophone = on\n", warn, sizeof warn);
	CHECK(!again->mic_off);

	/* starting the Mac without the launcher: off unless the file says on */
	CHECK(!again->skip_launcher);
	settings_parse(again, "[Launcher]\nSkip = on\n", warn, sizeof warn);
	CHECK(again->skip_launcher && !warn[0]);
	size_t slen = settings_format(again, NULL, 0);
	char *skip = malloc(slen + 1);
	settings_format(again, skip, slen + 1);
	CHECK(strstr(skip, "\n[launcher]\n") != NULL && strstr(skip, "\nskip = on\n") != NULL);
	free(skip);
	settings_parse(again, "[launcher]\nskip = sometimes\n", warn, sizeof warn);
	CHECK(again->skip_launcher && strstr(warn, "[launcher]"));     /* (as it was) */
	settings_parse(again, "[launcher]\nskip = off\n", warn, sizeof warn);
	CHECK(!again->skip_launcher && !warn[0]);

	/* the right button as a Control-click: on unless the file says off (and kept, written, read again) */
	CHECK(!again->right_click_off);
	settings_parse(again, "[Mouse]\nRight-Click = off\n", warn, sizeof warn);
	CHECK(again->right_click_off && !warn[0]);
	size_t rlen = settings_format(again, NULL, 0);
	char *right = malloc(rlen + 1);
	settings_format(again, right, rlen + 1);
	CHECK(strstr(right, "\n[mouse]\n") && strstr(right, "\nright-click = off\n"));
	settings_init(again);
	settings_parse(again, right, warn, sizeof warn);
	CHECK(again->right_click_off && !warn[0]);
	free(right);
	settings_parse(again, "[mouse]\nright-click = maybe\n", warn, sizeof warn);
	CHECK(again->right_click_off && strstr(warn, "[mouse]"));       /* (a bad value changes nothing) */
	settings_parse(again, "[mouse]\nright-click = on\n", warn, sizeof warn);
	CHECK(!again->right_click_off && !warn[0]);

	/* a type's own set, changed, and taken away (by its GUID or its name) */
	struct pad_map map = pad_default_map;
	map.control[PAD_A] = pad_key_action(0x0C, PAD_MOD_COMMAND);
	CHECK(settings_set_pad_map(again, "abcd", "New Pad", &map));
	CHECK_EQ(again->pads, 3);
	m = settings_pad_map(again, "ABCD", NULL, &own);
	CHECK(own && m->control[PAD_A].key == 0x0C && !strcmp(again->pad[2].name, "New Pad"));
	map.control[PAD_A] = pad_key_action(0x0D, 0);
	CHECK(settings_set_pad_map(again, "abcd", "New Pad", &map));
	CHECK(again->pads == 3 && settings_pad_map(again, "abcd", NULL, NULL)->control[PAD_A].key == 0x0D);
	CHECK(settings_set_pad_map(again, "", "Test Pad", NULL));
	CHECK(settings_set_pad_map(again, "abcd", "New Pad", NULL));
	CHECK_EQ(again->pads, 1);
	settings_pad_map(again, NULL, "Test Pad", &own);
	CHECK(!own);
	for (unsigned k = again->pads; k < SETTINGS_PADS; k++) {
		char id[16];
		snprintf(id, sizeof id, "pad%u", k);
		CHECK(settings_set_pad_map(again, id, id, &map));
	}
	CHECK(!settings_set_pad_map(again, "one too many", "", &map));

	/* what it can't make sense of: said (the first), and left out */
	settings_init(again);
	settings_parse(again, "[machine]\ncpu-throttle = unlimited\nslow-68k = on\n68k-mhz = 16\n"
		"[machine A]\n68k-mhz = 16\nslow-68k = on\n[machine B]\nslow-68k = off\n68k-mhz = 40\n"
		"[machine C]\nslow-68k = on\n", warn, sizeof warn);
	CHECK(!warn[0] && !again->machine.throttle_mhz && again->spares == 3);
	CHECK(again->spare[0].throttle_mhz == 16 && !again->spare[1].throttle_mhz && again->spare[2].throttle_mhz == 8);
	settings_parse(again, "[machine]\ncpu-throttle = 233\ncpu-throttle = 234\n", warn, sizeof warn);
	CHECK(strstr(warn, "cpu-throttle") && again->machine.throttle_mhz == 233);
	settings_parse(again, "[machine]\nkeyboard = standard\nkeyboard = dvorak\n", warn, sizeof warn);
	CHECK(strstr(warn, "keyboard") && again->machine.keyboard == 1);
	settings_init(again);
	settings_parse(again, "[controller]\na = Return\nb = Hyper-Q\nfoo = Space\nx\n", warn, sizeof warn);
	CHECK(!strcmp(warn, "line 3: not a key, a click or Nothing"));
	CHECK(again->all.control[PAD_B].key == pad_default_map.control[PAD_B].key);
	settings_parse(again, "a = Return\n", warn, sizeof warn);
	CHECK(!strcmp(warn, "line 1: not in a [section]"));
	settings_parse(again, "[controller]\nleftstickmode = sideways\n", warn, sizeof warn);
	CHECK(!strcmp(warn, "line 2: a stick is Keys or Mouse"));
	settings_parse(again, "[controller\r\na = Q\r\n", warn, sizeof warn);
	CHECK(!strcmp(warn, "line 1: a section without its ]"));
	settings_parse(again, "[CONTROLLER]\r\nA = Q\r\n", warn, sizeof warn);
	CHECK(!warn[0] && again->all.control[PAD_A].key == 0x0C);
	free(again);
	free(s);
}

static char *read_file(const char *path)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return NULL;
	char *buf = calloc(1, 1 << 16);
	size_t n = fread(buf, 1, (1 << 16) - 1, f);
	buf[n] = '\0';
	fclose(f);
	return buf;
}

static unsigned files_in(const char *dir)
{
	unsigned n = 0;
	DIR *d = opendir(dir);
	for (struct dirent *e; d && (e = readdir(d));)
		n += e->d_name[0] != '.';
	if (d)
		closedir(d);
	return n;
}

static void test_file(void)
{
	char dir[512], path[600], sub[600], err[1200];
	const char *tmp = getenv("TMPDIR");
	snprintf(dir, sizeof dir, "%s/blue-settings-XXXXXX", tmp && tmp[0] ? tmp : "/tmp");
	if (!mkdtemp(dir)) {
		CHECK(!"mkdtemp");
		return;
	}
	struct settings *s = malloc(sizeof *s), *t = malloc(sizeof *t);
	/* none yet: Blue's defaults */
	snprintf(path, sizeof path, "%s/blue/settings.ini", dir);
	CHECK_EQ(settings_load(s, path, err, sizeof err), 0);
	CHECK(!err[0] && pad_maps_equal(&s->all, &pad_default_map) && !s->pads);
	/* written: its folder made; read back the same */
	settings_parse(s, text, err, sizeof err);
	CHECK_EQ(settings_save(s, path, err, sizeof err), 0);
	snprintf(sub, sizeof sub, "%s/blue", dir);
	CHECK_EQ(files_in(sub), 1);
	CHECK_EQ(settings_load(t, path, err, sizeof err), 0);
	CHECK(!err[0] && pad_maps_equal(&t->all, &s->all) && t->pads == 2);
	struct stat st;
	CHECK(stat(path, &st) == 0 && (st.st_mode & 0777) == 0644);

	/* written again, whole, as a new file put in its place: what had it open still sees the old one */
	int fd = open(path, O_RDONLY);
	char *before = read_file(path);
	s->all.control[PAD_A] = pad_key_action(0x0C, PAD_MOD_COMMAND);
	CHECK_EQ(settings_save(s, path, err, sizeof err), 0);
	char *after = read_file(path), old[256] = "";
	CHECK(fd >= 0 && pread(fd, old, sizeof old - 1, 0) > 0);
	CHECK(before && after && !strncmp(old, before, strlen(old)) && strcmp(before, after));
	CHECK(strstr(after, "\na = Command-Q\n") != NULL);
	CHECK_EQ(files_in(sub), 1);                     /* (nothing left beside it) */
	if (fd >= 0)
		close(fd);
	free(before);
	free(after);

	/* where it can't go: said, and nothing left behind */
	snprintf(sub, sizeof sub, "%s/blue/settings.ini/inside.ini", dir);
	CHECK_EQ(settings_save(s, sub, err, sizeof err), -1);
	CHECK(strstr(err, "inside.ini") != NULL);
	snprintf(sub, sizeof sub, "%s/blue", dir);
	CHECK_EQ(files_in(sub), 1);
	/* ... and what can't be read */
	CHECK_EQ(settings_load(t, sub, err, sizeof err), -1);
	CHECK(err[0]);
	/* ... and what can, but not all of it: said */
	FILE *f = fopen(path, "w");
	fputs("[controller]\na = Wibble\n", f);
	fclose(f);
	CHECK_EQ(settings_load(t, path, err, sizeof err), 0);
	CHECK(strstr(err, "line 2: not a key, a click or Nothing (left out)") != NULL);
	unlink(path);
	rmdir(sub);
	rmdir(dir);
	free(s);
	free(t);
}

/* Where it goes: the platform's place */
static void test_default_path(void)
{
	char path[600], *home = getenv("HOME"), *xdg = getenv("XDG_CONFIG_HOME");
	char saved_home[512] = "", saved_xdg[512] = "";
	snprintf(saved_home, sizeof saved_home, "%s", home ? home : "");
	snprintf(saved_xdg, sizeof saved_xdg, "%s", xdg ? xdg : "");
	setenv("HOME", "/Users/someone", 1);
	setenv("XDG_CONFIG_HOME", "/elsewhere/config", 1);
	CHECK(settings_default_path(path, sizeof path));
#ifdef __APPLE__
	CHECK(!strcmp(path, "/Users/someone/Library/Application Support/Blue/settings.ini"));
#elif defined(__HAIKU__)
	CHECK(!strcmp(path, "/Users/someone/config/settings/Blue/settings.ini"));
#else
	CHECK(!strcmp(path, "/elsewhere/config/blue/settings.ini"));
	unsetenv("XDG_CONFIG_HOME");
	CHECK(settings_default_path(path, sizeof path));
	CHECK(!strcmp(path, "/Users/someone/.config/blue/settings.ini"));
#endif
	unsetenv("XDG_CONFIG_HOME");
	unsetenv("HOME");
	CHECK(!settings_default_path(path, sizeof path));
	if (saved_home[0])
		setenv("HOME", saved_home, 1);
	if (saved_xdg[0])
		setenv("XDG_CONFIG_HOME", saved_xdg, 1);
}

/* The machine: its sections read and written, put under the options given, and into them */
static const char machine_text[] =
	"[Machine]\n"
	"RAM = 256\n"
	"rom = /roms/Mac OS ROM\n"
	"old-world = on\n"
	"slow-68k = on\n"
	"swap-option-command = on\n"
	"keyboard = Extended-ISO\n"
	"68k-mhz = 40\n"
	"enabler = /Other Folder/System Enabler.bin\n"
	"nvram = /Users/me/blue.nvram\n"
	"gpu = off\n"
	"\n"
	"[drives]\n"
	"# the startup disk first\n"
	"disk = /Volumes/Mac/Mac OS 9.img\n"
	"cdrom = /iso/9.2.2.iso\n"
	"CDROM =\n"
	"disk = /disks/second.img\n"
	"boot-floppy = on\n"
	"floppy = /flop/one.img\n"
	"floppy = /flop/two.img\n"
	"share = /Users/me/Shared\n"
	"\n"
	"[display]\n"
	"scale = Auto\n"
	"integer-scale = ON\n"
	"status-bar = off\n"
	"seamless = on\n"
	"\n"
	"[network]\n"
	"net = on\n"
	"modem = off\n"
	"modem-phonebook = /Users/me/numbers.txt\n"
	"\n"
	"[sound]\n"
	"output = off\n"
	"microphone = off\n";

static void test_machine(void)
{
	char warn[160];
	struct settings *s = malloc(sizeof *s), *again = malloc(sizeof *again);

	/* nothing given: nothing written */
	settings_init(s);
	CHECK(!settings_machine_given(&s->machine));
	size_t len = settings_format(s, NULL, 0);
	char *out = malloc(len + 1);
	settings_format(s, out, len + 1);
	CHECK(!strstr(out, "[machine]") && !strstr(out, "[drives]") && !strstr(out, "[display]") &&
	      !strstr(out, "[network]") && !strstr(out, "output ="));
	free(out);

	/* read: in any case, drives and floppies in order, an empty CD-ROM drive, a path with spaces */
	settings_parse(s, machine_text, warn, sizeof warn);
	const struct settings_machine *m = &s->machine;
	CHECK(!warn[0] && settings_machine_given(m));
	CHECK(m->ram_mb == 256 && !strcmp(m->rom, "/roms/Mac OS ROM") && !strcmp(m->nvram, "/Users/me/blue.nvram"));
	CHECK(m->old_world == 1 && !strcmp(m->enabler, "/Other Folder/System Enabler.bin"));
	CHECK(m->gpu == 0 && m->net == 1 && m->modem == 0 && m->sound == 0 && m->status_bar == 0 &&
	      m->integer_scale == 1 && m->seamless == 1 && m->scale == 0);
	CHECK_EQ(m->drives, 4);
	CHECK(!m->drive[0].cdrom && !strcmp(m->drive[0].path, "/Volumes/Mac/Mac OS 9.img"));
	CHECK(m->drive[1].cdrom && !strcmp(m->drive[1].path, "/iso/9.2.2.iso"));
	CHECK(m->drive[2].cdrom && !m->drive[2].path[0]);
	CHECK(!m->drive[3].cdrom && !strcmp(m->drive[3].path, "/disks/second.img"));
	CHECK_EQ(m->floppies, 2);
	CHECK(!strcmp(m->floppy[0], "/flop/one.img") && !strcmp(m->floppy[1], "/flop/two.img"));
	CHECK(!strcmp(m->share, "/Users/me/Shared") && !strcmp(m->phonebook, "/Users/me/numbers.txt"));
	CHECK(s->mic_off);                                      /* ([sound] as before) */

	/* written and read again: the same; the same each time */
	len = settings_format(s, NULL, 0);
	out = malloc(len + 1);
	settings_format(s, out, len + 1);
	CHECK(strstr(out, "\n[machine]\n") && strstr(out, "\nram = 256\n") && strstr(out, "\ngpu = off\n"));
	CHECK(strstr(out, "\nold-world = on\n"));
	CHECK(strstr(out, "\nenabler = /Other Folder/System Enabler.bin\n"));
	CHECK(strstr(out, "\ndisk = /Volumes/Mac/Mac OS 9.img\ncdrom = /iso/9.2.2.iso\ncdrom =\ndisk = /disks/second.img\n"
			  "boot-floppy = on\nfloppy = /flop/one.img\nfloppy = /flop/two.img\nshare = /Users/me/Shared\n"));
	CHECK(strstr(out, "\nscale = auto\ninteger-scale = on\nstatus-bar = off\nseamless = on\n"));
	CHECK(strstr(out, "\nnet = on\nmodem = off\nmodem-phonebook = /Users/me/numbers.txt\n"));
	CHECK(strstr(out, "\nmicrophone = off\n") && strstr(out, "\noutput = off\n"));
	settings_init(again);
	settings_parse(again, out, warn, sizeof warn);
	CHECK(again->machine.boot_floppy);
	CHECK(again->machine.swap_option_command == 1);
	CHECK(again->machine.keyboard == 5 && strstr(out, "\nkeyboard = extended-iso\n"));
	CHECK(again->machine.throttle_mhz == 40 && strstr(out, "cpu-throttle = 40") && !strstr(out, "slow-68k"));
	CHECK(!warn[0] && again->machine.drives == 4 && again->machine.floppies == 2 && again->machine.ram_mb == 256 &&
	      again->machine.drive[2].cdrom && !again->machine.drive[2].path[0]);
	char *twice = malloc(len + 1);
	settings_format(again, twice, len + 1);
	CHECK(!strcmp(out, twice));
	free(twice);
	free(out);

	/* read over what's there: the drives and floppies of the text are the ones, not more */
	settings_parse(again, machine_text, warn, sizeof warn);
	CHECK(again->machine.drives == 4 && again->machine.floppies == 2);
	settings_parse(again, "[drives]\ndisk = /only.img\n", warn, sizeof warn);
	CHECK(again->machine.drives == 1 && again->machine.floppies == 0 && !strcmp(again->machine.drive[0].path, "/only.img"));

	/* what Blue's older versions and this one's other sections don't know is kept beside them */
	settings_init(again);
	settings_parse(again, "[Viewer]\nwindow = big\n[drives]\ndisk = /a.img\n", warn, sizeof warn);
	CHECK(!warn[0] && again->machine.drives == 1);
	len = settings_format(again, NULL, 0);
	out = malloc(len + 1);
	settings_format(again, out, len + 1);
	CHECK(strstr(out, "[Viewer]\nwindow = big\n") && strstr(out, "\ndisk = /a.img\n"));
	free(out);

	/* what it can't make sense of: said (the first), and left out */
	settings_init(again);
	settings_parse(again, "[machine]\ncpu = g5\n", warn, sizeof warn);
	CHECK(!strcmp(warn, "line 2: [machine] cpu: g3 or g4") && again->machine.g4 < 0);
	settings_parse(again, "[machine]\nram = 4\nram = 2048\nram = lots\ngpu = maybe\n", warn, sizeof warn);
	CHECK(!strcmp(warn, "line 2: [machine] ram: 8 to 1024 (MB)") && !again->machine.ram_mb && again->machine.gpu < 0);
	settings_parse(again, "[machine]\nram = 512\nflavour = mint\n", warn, sizeof warn);
	CHECK(!strcmp(warn, "line 3: not a setting of [machine]") && again->machine.ram_mb == 512);
	settings_parse(again, "[display]\nscale = 5\n", warn, sizeof warn);
	CHECK(!strcmp(warn, "line 2: [display] scale: Auto, 1, 2, 3 or 4") && again->machine.scale < 0);
	settings_parse(again, "[display]\nscale = 3\nstatus-bar = sometimes\n", warn, sizeof warn);
	CHECK(!strcmp(warn, "line 3: [display] status-bar: on or off") && again->machine.scale == 3 &&
	      again->machine.status_bar < 0);
	settings_parse(again, "[drives]\ndisk =\n", warn, sizeof warn);
	CHECK(!strcmp(warn, "line 2: [drives] disk: an image's path") && !again->machine.drives);
	settings_parse(again, "[drives]\ndisk = 1\ndisk = 2\ndisk = 3\ncdrom = 4\ncdrom = 5\n"
		      "cdrom =\ndisk = 7\ncdrom = 8\ncdrom = 9\n", warn, sizeof warn);
	CHECK(!strcmp(warn, "line 10: [drives] cdrom: too many drives") && again->machine.drives == 8);
	CHECK(again->machine.drive[7].cdrom && !strcmp(again->machine.drive[7].path, "8"));
	settings_parse(again, "[sound]\noutput = loud\n", warn, sizeof warn);
	CHECK(!strcmp(warn, "line 2: [sound] output: on or off") && again->machine.sound < 0);
	char *long_path = malloc(SETTINGS_PATH + 64);
	memset(long_path, 'x', SETTINGS_PATH + 32);
	memcpy(long_path, "[machine]\nrom = /", 17);
	long_path[SETTINGS_PATH + 32] = '\0';
	settings_parse(again, long_path, warn, sizeof warn);
	CHECK(!strcmp(warn, "line 2: [machine] rom: too long a path") && !again->machine.rom[0]);
	free(long_path);

	/* the options over the file's: each given thing, and the drives (or floppies) as a whole */
	struct settings_machine base, over;
	memcpy(&base, &s->machine, sizeof base);
	settings_machine_init(&over);
	CHECK(!settings_machine_given(&over));
	settings_machine_overlay(&base, &over);                 /* (nothing given: nothing changes) */
	CHECK(base.ram_mb == 256 && base.drives == 4 && base.floppies == 2 && base.net == 1 && base.scale == 0);
	over.ram_mb = 64;
	snprintf(over.enabler, sizeof over.enabler, "/alternate.bin");
	over.net = 0;
	over.scale = 2;
	snprintf(over.share, sizeof over.share, "/other/folder");
	over.drives = 1;
	over.drive[0] = (struct settings_drive){ true, "/new.iso" };
	CHECK(settings_machine_given(&over));
	settings_machine_overlay(&base, &over);
	CHECK(base.ram_mb == 64 && base.net == 0 && base.scale == 2 && !strcmp(base.share, "/other/folder"));
	CHECK(!strcmp(base.enabler, "/alternate.bin"));
	CHECK(base.drives == 1 && base.drive[0].cdrom && !strcmp(base.drive[0].path, "/new.iso"));
	CHECK(base.floppies == 2 && base.modem == 0 && !strcmp(base.rom, "/roms/Mac OS ROM"));   /* (not given: the file's) */
	CHECK(base.boot_floppy);
	over.floppies = 1;
	snprintf(over.floppy[0], sizeof over.floppy[0], "installer.img");
	settings_machine_overlay(&base, &over);
	CHECK(!base.boot_floppy); /* ordinary --floppy replaces the saved startup queue */

	/* made absolute for the file: from the folder Blue is in */
	char cwd[SETTINGS_PATH], want[SETTINGS_PATH + 16];
	CHECK(getcwd(cwd, sizeof cwd) != NULL);
	settings_machine_init(&over);
	snprintf(over.nvram, sizeof over.nvram, "blue.nvram");
	snprintf(over.enabler, sizeof over.enabler, "enabler.bin");
	snprintf(over.share, sizeof over.share, "./Shared");
	snprintf(over.phonebook, sizeof over.phonebook, "/already/absolute.txt");
	over.drives = 2;
	snprintf(over.drive[0].path, sizeof over.drive[0].path, "../disk.img");
	over.drive[1].cdrom = true;                             /* (an empty drive stays empty) */
	over.floppies = 1;
	snprintf(over.floppy[0], sizeof over.floppy[0], "f.img");
	CHECK(settings_machine_absolute(&over));
	snprintf(want, sizeof want, "%s/blue.nvram", cwd);
	CHECK(!strcmp(over.nvram, want));
	snprintf(want, sizeof want, "%s/enabler.bin", cwd);
	CHECK(!strcmp(over.enabler, want));
	snprintf(want, sizeof want, "%s/Shared", cwd);
	CHECK(!strcmp(over.share, want) && !strcmp(over.phonebook, "/already/absolute.txt"));
	snprintf(want, sizeof want, "%s/../disk.img", cwd);
	CHECK(!strcmp(over.drive[0].path, want) && !over.drive[1].path[0]);
	snprintf(want, sizeof want, "%s/f.img", cwd);
	CHECK(!strcmp(over.floppy[0], want));
	memset(over.share, 'y', sizeof over.share - 1);
	over.share[sizeof over.share - 1] = '\0';
	over.share[0] = '.';
	CHECK(!settings_machine_absolute(&over));               /* (too long once it's whole) */

	free(again);
	free(s);
}

/* The options: what they say as a machine, and a machine put into them, the options' own coming first */
static void test_machine_options(void)
{
	struct nk_boot_options opt = { .ram_size = 128u << 20 };
	struct settings_machine given;

	/* nothing given: nothing in the machine (RAM and the scale have values anyway) */
	CHECK(machinecfg_from_options(&given, &opt, NULL, NULL, false, false));
	CHECK(!settings_machine_given(&given));
	opt.g4 = true;
	CHECK(machinecfg_from_options(&given, &opt, NULL, NULL, false, false));
	CHECK(settings_machine_given(&given) && given.g4 == 1);
	machinecfg_reset(&opt);
	CHECK(!opt.g4);
	opt.no_fast_start = opt.no_fast_memory = opt.no_loop_optimisation = true;
	opt.interp = opt.no_idle = true;
	CHECK(machinecfg_from_options(&given, &opt, NULL, NULL, false, false));
	CHECK(settings_machine_given(&given) && !given.fast_start && !given.fast_memory && !given.loop_optimisation);
	CHECK(given.jit == 0 && given.idle_sleep == 0);
	machinecfg_reset(&opt);
	CHECK(!opt.no_fast_start && !opt.no_fast_memory && !opt.no_loop_optimisation);
	CHECK(!opt.interp && !opt.no_idle);
	machinecfg_apply(&given, &opt, NULL, NULL);
	CHECK(opt.no_fast_start && opt.no_fast_memory && opt.no_loop_optimisation);
	CHECK(opt.interp && opt.no_idle);
	machinecfg_reset(&opt);

	/* what --disk, --cdrom, --cdrom-drive, --floppy and the others say */
	opt.ram_size = 64u << 20;
	opt.disks = 3;
	opt.disk[0] = "/a.img";
	opt.disk[1] = "/b.iso";
	opt.cdrom[1] = true;
	opt.disk[2] = NULL;
	opt.cdrom[2] = true;
	opt.floppies = 1;
	opt.floppy[0] = "/f.img";
	opt.nvram = "/n.nvram";
	opt.scale = 2;
	opt.no_net = true;
	opt.old_world = true;
	opt.enabler = "/other/enabler";
	opt.integer_scale = true;
	opt.swap_option_command = true;
	opt.keyboard = 4;
	CHECK(machinecfg_from_options(&given, &opt, "/rom", "/share", true, true));
	CHECK(given.swap_option_command == 1 && given.keyboard == 4);
	CHECK(given.ram_mb == 64 && given.scale == 2 && given.net == 0 && given.integer_scale == 1 && given.gpu < 0 &&
	      given.modem < 0 && given.sound < 0 && given.status_bar < 0);
	CHECK(given.drives == 3 && !given.drive[0].cdrom && !strcmp(given.drive[0].path, "/a.img") &&
	      given.drive[1].cdrom && !strcmp(given.drive[1].path, "/b.iso") && given.drive[2].cdrom &&
	      !given.drive[2].path[0]);
	CHECK(given.floppies == 1 && !strcmp(given.floppy[0], "/f.img") && !strcmp(given.nvram, "/n.nvram"));
	CHECK(!strcmp(given.rom, "/rom") && !strcmp(given.share, "/share"));
	CHECK(given.old_world == 1 && !strcmp(given.enabler, opt.enabler));
	/* ... without --ram and --scale given, their values aren't (they're the options' own defaults) */
	CHECK(machinecfg_from_options(&given, &opt, NULL, NULL, false, false));
	CHECK(!given.ram_mb && given.scale < 0 && !given.rom[0] && !given.share[0]);
	/* ... and a path too long for the file: said, with the rest as it was */
	static char long_path[SETTINGS_PATH + 8];
	memset(long_path, 'z', sizeof long_path - 1);
	opt.nvram = long_path;
	CHECK(!machinecfg_from_options(&given, &opt, NULL, NULL, false, false));

	/* the saved machine, and options that give some of it: theirs come first */
	struct settings *file = malloc(sizeof *file);
	char warn[160];
	settings_init(file);
	settings_parse(file, machine_text, warn, sizeof warn);
	struct nk_boot_options run = { .ram_size = 128u << 20 };
	const char *rom = NULL, *share = NULL;
	struct settings_machine whole = file->machine;
	machinecfg_apply(&whole, &run, &rom, &share);           /* (no options: all of it) */
	CHECK(run.old_world && run.enabler && !strcmp(run.enabler, "/Other Folder/System Enabler.bin"));
	CHECK_EQ(run.throttle_mhz, 40);
	CHECK(run.swap_option_command && run.keyboard == 5);
	CHECK_EQ(run.ram_size, 256u << 20);
	CHECK(!strcmp(rom, "/roms/Mac OS ROM") && !strcmp(share, "/Users/me/Shared") && !strcmp(run.nvram, "/Users/me/blue.nvram"));
	CHECK(run.disks == 4 && !run.cdrom[0] && run.cdrom[1] && run.cdrom[2] && !run.cdrom[3]);
	CHECK(!strcmp(run.disk[0], "/Volumes/Mac/Mac OS 9.img") && !strcmp(run.disk[1], "/iso/9.2.2.iso") &&
	      run.disk[2] == NULL && !strcmp(run.disk[3], "/disks/second.img"));
	CHECK(run.boot_floppy && run.floppies == 2 && !strcmp(run.floppy[1], "/flop/two.img"));
	CHECK(run.scale == 0 && run.integer_scale && run.no_status_bar && run.no_gpu && run.no_modem && run.no_sound &&
	      !run.no_net);
	CHECK(!strcmp(run.modem_phonebook, "/Users/me/numbers.txt"));

	struct nk_boot_options cmd = { .ram_size = 32u << 20, .disks = 1, .no_net = true };
	cmd.disk[0] = "/cmd.img";
	CHECK(machinecfg_from_options(&given, &cmd, NULL, NULL, true, false));
	whole = file->machine;
	whole.g4 = 1;
	settings_machine_overlay(&whole, &given);
	rom = NULL;
	share = NULL;
	machinecfg_apply(&whole, &cmd, &rom, &share);
	CHECK(cmd.g4);
	given.g4 = 0;
	settings_machine_overlay(&whole, &given);
	machinecfg_apply(&whole, &cmd, &rom, &share);
	CHECK(!cmd.g4);
	CHECK_EQ(cmd.ram_size, 32u << 20);                      /* (--ram) over the file's 256 */
	CHECK(cmd.disks == 1 && !strcmp(cmd.disk[0], "/cmd.img"));      /* (its drive, not the file's four) */
	CHECK(cmd.floppies == 2 && !strcmp(cmd.floppy[0], "/flop/one.img"));    /* (no floppy given: the file's) */
	CHECK(cmd.no_net && cmd.no_gpu && !strcmp(share, "/Users/me/Shared"));
	free(file);
}

/* The forwarded ports, USB devices and the modem's address between the options and a machine */
static void test_machine_network_options(void)
{
	struct settings_machine given, whole;
	struct settings_forward f;
	char why[200];
	struct nk_boot_options opt = { .ram_size = 128u << 20 };
	opt.forwards = 2;
	opt.forward[0] = (struct net_forward){ .udp = false, .address = 0x7F000001, .host_port = 8080, .guest_port = 80 };
	opt.forward[1] = (struct net_forward){ .udp = true, .address = 0, .host_port = 5000, .guest_port = 5001 };
	opt.usbs = 2;
	opt.usb[0] = "46D:C077";
	opt.usb[1] = "1-2.3";
	opt.modem_listen = "0.0.0.0:2323";
	opt.serial = "/dev/cu.usbserial-1410";
	CHECK(machinecfg_from_options(&given, &opt, NULL, NULL, false, false));
	CHECK(settings_machine_given(&given));
	CHECK(given.forwards == 2 && !given.forward[0].udp && !strcmp(given.forward[0].address, "127.0.0.1") &&
	      given.forward[0].host_port == 8080 && given.forward[0].guest_port == 80);
	CHECK(given.forward[1].udp && !strcmp(given.forward[1].address, "0.0.0.0") && given.forward[1].guest_port == 5001);
	CHECK(given.usbs == 2 && !strcmp(given.usb[0].spec, "046d:c077") && !strcmp(given.usb[1].spec, "1-2.3"));
	CHECK(!strcmp(given.modem_listen, "0.0.0.0:2323"));
	CHECK(!strcmp(given.serial, "/dev/cu.usbserial-1410"));
	/* a machine into options, and back out */
	struct nk_boot_options run = { .ram_size = 128u << 20 };
	const char *rom = NULL, *share = NULL;
	machinecfg_apply(&given, &run, &rom, &share);
	CHECK(run.forwards == 2 && run.forward[0].host_port == 8080 && run.forward[0].address == 0x7F000001 &&
	      run.forward[1].udp && run.forward[1].address == 0 && run.forward[1].guest_port == 5001);
	CHECK(run.usbs == 2 && !strcmp(run.usb[0], "046d:c077") && !strcmp(run.usb[1], "1-2.3"));
	CHECK(run.modem_listen && !strcmp(run.modem_listen, "0.0.0.0:2323"));
	CHECK(run.serial && !strcmp(run.serial, "/dev/cu.usbserial-1410"));
	/* a machine with none leaves the options' own, and one with some has them over the options' */
	struct settings_machine none;
	settings_machine_init(&none);
	struct nk_boot_options keep = opt;
	machinecfg_apply(&none, &keep, &rom, &share);
	CHECK(keep.forwards == 2 && keep.usbs == 2 && !strcmp(keep.modem_listen, "0.0.0.0:2323") && !strcmp(keep.serial, "/dev/cu.usbserial-1410"));
	whole = none;
	CHECK(settings_forward_parse("tcp 99 99", &f, why, sizeof why) && settings_forward_add(&whole, &f, why, sizeof why));
	machinecfg_apply(&whole, &keep, &rom, &share);
	CHECK(keep.forwards == 1 && keep.forward[0].host_port == 99);
	/* reset: as without them */
	machinecfg_reset(&keep);
	CHECK(!keep.forwards && !keep.usbs && !keep.modem_listen && !keep.usb[0] && !keep.serial);
	/* the two ways there's of a forward, and an address that isn't one */
	struct net_forward nf;
	CHECK(settings_forward_parse("udp 10.1.2.3:9 10", &f, why, sizeof why) && machinecfg_forward_net(&f, &nf));
	CHECK(nf.udp && nf.address == 0x0A010203 && nf.host_port == 9 && nf.guest_port == 10);
	struct settings_forward back;
	machinecfg_forward_settings(&nf, &back);
	CHECK(!memcmp(&back, &f, sizeof f));
	snprintf(f.address, sizeof f.address, "nope");
	CHECK(!machinecfg_forward_net(&f, &nf));
}

/* The settings file a run uses */
/* What a restart is for: the machine's memory, drives and the like, not the window's scale or status bar */
static void test_restart_needed(void)
{
	struct settings_machine a, b;
	settings_machine_init(&a);
	settings_machine_init(&b);
	CHECK(!machinecfg_restart_needed(&a, &b));
	/* what isn't given is what it is without the file: 128 MB, and the switches on */
	b.ram_mb = MACHINECFG_DEFAULT_RAM_MB;
	b.g4 = 1;
	CHECK(machinecfg_restart_needed(&a, &b) && machinecfg_restart_needed(&b, &a));
	b.g4 = 0;
	b.gpu = b.net = b.modem = b.sound = 1;
	CHECK(!machinecfg_restart_needed(&a, &b) && !machinecfg_restart_needed(&b, &a));
	b.keyboard = 2;                 /* (the default) */
	CHECK(!machinecfg_restart_needed(&a, &b));
	b.keyboard = 5;
	CHECK(machinecfg_restart_needed(&a, &b) && machinecfg_restart_needed(&b, &a));
	b.keyboard = 0;
	b.ram_mb = 256;
	CHECK(machinecfg_restart_needed(&a, &b) && machinecfg_restart_needed(&b, &a));
	b.ram_mb = 0;
	/* the window's own change as it runs */
	b.scale = 3;
	b.integer_scale = 1;
	b.status_bar = 0;
	CHECK(!machinecfg_restart_needed(&a, &b));
	/* each of the switches the machine is made with */
	b.old_world = 1;
	CHECK(machinecfg_restart_needed(&a, &b));
	a.old_world = 1;
	CHECK(!machinecfg_restart_needed(&a, &b));
	snprintf(b.enabler, sizeof b.enabler, "/other/enabler");
	CHECK(machinecfg_restart_needed(&a, &b));
	a.old_world = -1;
	b.old_world = 0;
	CHECK(!machinecfg_restart_needed(&a, &b));
	b.enabler[0] = '\0';
	int8_t *const switches[] = { &b.gpu, &b.net, &b.modem, &b.sound };
	for (unsigned k = 0; k < 4; k++) {
		*switches[k] = 0;
		CHECK(machinecfg_restart_needed(&a, &b));
		*switches[k] = -1;
		CHECK(!machinecfg_restart_needed(&a, &b));
	}
	/* and the files */
	char *const paths[] = { b.rom, b.nvram, b.share, b.phonebook };
	for (unsigned k = 0; k < 4; k++) {
		snprintf(paths[k], SETTINGS_PATH, "/some/path");
		CHECK(machinecfg_restart_needed(&a, &b) && machinecfg_restart_needed(&b, &a));
		paths[k][0] = '\0';
		CHECK(!machinecfg_restart_needed(&a, &b));
	}
	/* the modem's address is made when it starts; the ports forwarded and the USB devices are changed as it runs */
	snprintf(b.modem_listen, sizeof b.modem_listen, "2323");
	CHECK(machinecfg_restart_needed(&a, &b) && machinecfg_restart_needed(&b, &a));
	b.modem_listen[0] = '\0';
	/* ... and so is the serial port: the Mac has it in its device tree from the start */
	snprintf(b.serial, sizeof b.serial, "pty");
	CHECK(machinecfg_restart_needed(&a, &b) && machinecfg_restart_needed(&b, &a));
	b.serial[0] = '\0';
	CHECK(!machinecfg_restart_needed(&a, &b));
	b.forwards = 1;
	b.forward[0] = (struct settings_forward){ .address = "127.0.0.1", .host_port = 80, .guest_port = 80 };
	b.usbs = 1;
	snprintf(b.usb[0].spec, sizeof b.usb[0].spec, "1-2");
	CHECK(!machinecfg_restart_needed(&a, &b) && !machinecfg_restart_needed(&b, &a));
	b.forwards = b.usbs = 0;
	/* the drives: how many, which are CDs, which images */
	a.drives = b.drives = 1;
	snprintf(a.drive[0].path, SETTINGS_PATH, "/hd.img");
	snprintf(b.drive[0].path, SETTINGS_PATH, "/hd.img");
	CHECK(!machinecfg_restart_needed(&a, &b));
	b.drive[0].cdrom = true;
	CHECK(machinecfg_restart_needed(&a, &b));
	b.drive[0].cdrom = false;
	snprintf(b.drive[0].path, SETTINGS_PATH, "/other.img");
	CHECK(machinecfg_restart_needed(&a, &b));
	snprintf(b.drive[0].path, SETTINGS_PATH, "/hd.img");
	b.drives = 2;
	CHECK(machinecfg_restart_needed(&a, &b) && machinecfg_restart_needed(&b, &a));
	b.drives = 1;
	a.floppies = b.floppies = 1;
	snprintf(a.floppy[0], SETTINGS_PATH, "/f.img");
	snprintf(b.floppy[0], SETTINGS_PATH, "/f.img");
	CHECK(!machinecfg_restart_needed(&a, &b));
	b.boot_floppy = true;
	CHECK(machinecfg_restart_needed(&a, &b));
	b.boot_floppy = false;
	snprintf(b.floppy[0], SETTINGS_PATH, "/g.img");
	CHECK(machinecfg_restart_needed(&a, &b));
	b.floppies = 0;
	CHECK(machinecfg_restart_needed(&a, &b));
}

/* A machine put into options that had another's: none of the other's is left (nk_boot_options isn't small: static) */
static void test_reset(void)
{
	static struct nk_boot_options opt;
	static struct settings_machine first, second;
	const char *rom = NULL, *share = NULL;
	memset(&opt, 0, sizeof opt);
	opt.ram_size = 128u << 20;
	opt.max_insns = 77;             /* (not the machine's: stays) */
	opt.realtime = opt.window = true;
	settings_machine_init(&first);
	first.ram_mb = 512;
	snprintf(first.rom, sizeof first.rom, "/rom");
	snprintf(first.enabler, sizeof first.enabler, "/other/enabler");
	snprintf(first.nvram, sizeof first.nvram, "/n.nvram");
	snprintf(first.share, sizeof first.share, "/share");
	snprintf(first.phonebook, sizeof first.phonebook, "/book");
	first.drives = 2;
	first.drive[1].cdrom = true;
	snprintf(first.drive[0].path, SETTINGS_PATH, "/hd.img");
	snprintf(first.drive[1].path, SETTINGS_PATH, "/cd.iso");
	first.floppies = 1;
	first.boot_floppy = true;
	snprintf(first.floppy[0], SETTINGS_PATH, "/f.img");
	first.scale = 3;
	first.integer_scale = 1;
	first.gpu = first.net = first.modem = first.sound = first.status_bar = 0;
	machinecfg_apply(&first, &opt, &rom, &share);
	opt.floppy_drive = opt.auto_cdrom = opt.rom_from_disk = opt.rom_chosen = true;
	opt.rom_disk = 1;
	opt.rom_part = 2;
	opt.rom_file = rom;
	CHECK(opt.ram_size == 512u << 20 && opt.disks == 2 && opt.floppies == 1 && opt.scale == 3 && opt.integer_scale &&
	      opt.no_gpu && opt.no_net && opt.no_modem && opt.no_sound && opt.no_status_bar && opt.nvram && opt.modem_phonebook);

	/* another machine, with little: all that's left is its own */
	settings_machine_init(&second);
	second.drives = 1;
	snprintf(second.drive[0].path, SETTINGS_PATH, "/other.img");
	rom = share = NULL;
	machinecfg_reset(&opt);
	machinecfg_apply(&second, &opt, &rom, &share);
	CHECK(opt.ram_size == (uint32_t)MACHINECFG_DEFAULT_RAM_MB << 20);
	CHECK(opt.disks == 1 && !strcmp(opt.disk[0], "/other.img") && !opt.cdrom[0] && !opt.disk[1] && !opt.cdrom[1]);
	CHECK(opt.floppies == 0 && !opt.floppy[0] && !opt.floppy_drive);
	CHECK(!opt.boot_floppy);
	CHECK(!rom && !share && !opt.share && !opt.rom_file && !opt.enabler && !opt.nvram && !opt.modem_phonebook);
	CHECK(opt.scale == 0 && !opt.integer_scale);
	CHECK(!opt.no_gpu && !opt.no_net && !opt.no_modem && !opt.no_sound && !opt.no_status_bar);
	CHECK(!opt.auto_cdrom && !opt.rom_from_disk && !opt.rom_chosen && opt.rom_disk == 0 && opt.rom_part == 0);
	CHECK(opt.max_insns == 77 && opt.realtime && opt.window);
}

/* [recent]: the newest first, once each, as many as there's room for, kept in the file and read back */
static void test_recent(void)
{
	struct settings *s = malloc(sizeof *s);
	struct settings *again = malloc(sizeof *again);
	char warn[200];
	CHECK(s && again);
	if (!s || !again)
		return;
	settings_init(s);
	CHECK_EQ(s->recents[SETTINGS_RECENT_DISK], 0);
	settings_recent_add(s, SETTINGS_RECENT_DISK, "/a.img");
	settings_recent_add(s, SETTINGS_RECENT_DISK, "/b.img");
	settings_recent_add(s, SETTINGS_RECENT_DISK, "/c.img");
	settings_recent_add(s, SETTINGS_RECENT_CDROM, "/x.iso");
	CHECK_EQ(s->recents[SETTINGS_RECENT_DISK], 3);
	CHECK(!strcmp(s->recent[SETTINGS_RECENT_DISK][0], "/c.img") && !strcmp(s->recent[SETTINGS_RECENT_DISK][2], "/a.img"));
	/* used again: it moves up, and isn't twice */
	settings_recent_add(s, SETTINGS_RECENT_DISK, "/a.img");
	CHECK_EQ(s->recents[SETTINGS_RECENT_DISK], 3);
	CHECK(!strcmp(s->recent[SETTINGS_RECENT_DISK][0], "/a.img") && !strcmp(s->recent[SETTINGS_RECENT_DISK][1], "/c.img") &&
	      !strcmp(s->recent[SETTINGS_RECENT_DISK][2], "/b.img"));
	settings_recent_add(s, SETTINGS_RECENT_DISK, "/a.img");
	CHECK(!strcmp(s->recent[SETTINGS_RECENT_DISK][0], "/a.img") && s->recents[SETTINGS_RECENT_DISK] == 3);
	settings_recent_add(s, SETTINGS_RECENT_DISK, "/b.img");        /* (the last one up) */
	CHECK(!strcmp(s->recent[SETTINGS_RECENT_DISK][0], "/b.img") && !strcmp(s->recent[SETTINGS_RECENT_DISK][2], "/c.img"));
	/* the other kinds are their own */
	CHECK_EQ(s->recents[SETTINGS_RECENT_CDROM], 1);
	CHECK_EQ(s->recents[SETTINGS_RECENT_FLOPPY], 0);
	/* more than there's room for: the oldest goes */
	for (unsigned k = 0; k < SETTINGS_RECENT + 3; k++) {
		char path[40];
		snprintf(path, sizeof path, "/many/%u.img", k);
		settings_recent_add(s, SETTINGS_RECENT_FLOPPY, path);
	}
	CHECK_EQ(s->recents[SETTINGS_RECENT_FLOPPY], SETTINGS_RECENT);
	CHECK(!strcmp(s->recent[SETTINGS_RECENT_FLOPPY][0], "/many/10.img") &&
	      !strcmp(s->recent[SETTINGS_RECENT_FLOPPY][SETTINGS_RECENT - 1], "/many/3.img"));
	/* what can't be kept isn't: an empty path, one too long, a kind there isn't */
	char long_path[SETTINGS_PATH + 8];
	memset(long_path, 'z', sizeof long_path - 1);
	long_path[0] = '/';
	long_path[sizeof long_path - 1] = '\0';
	settings_recent_add(s, SETTINGS_RECENT_FOLDER, "");
	settings_recent_add(s, SETTINGS_RECENT_FOLDER, long_path);
	settings_recent_add(s, SETTINGS_RECENTS, "/x");
	CHECK_EQ(s->recents[SETTINGS_RECENT_FOLDER], 0);
	settings_recent_add(s, SETTINGS_RECENT_FOLDER, "/Users/me/Shared Folder");

	/* in the file, each kind's lines the newest first, and read back as they were */
	static char text[200000];
	size_t n = settings_format(s, text, sizeof text);
	CHECK(n > 0 && n < sizeof text);
	CHECK(strstr(text, "[recent]") && strstr(text, "disk = /b.img\n") && strstr(text, "folder = /Users/me/Shared Folder"));
	CHECK(strstr(text, "disk = /b.img") < strstr(text, "disk = /a.img"));
	settings_init(again);
	settings_parse(again, text, warn, sizeof warn);
	CHECK(!warn[0]);
	CHECK(!memcmp(again->recents, s->recents, sizeof s->recents));
	for (unsigned k = 0; k < SETTINGS_RECENTS; k++)
		for (unsigned j = 0; j < s->recents[k]; j++)
			CHECK(!strcmp(again->recent[k][j], s->recent[k][j]));
	/* read again over a struct that has some: replaced, not added to */
	settings_recent_add(again, SETTINGS_RECENT_CDROM, "/extra.iso");
	settings_parse(again, text, warn, sizeof warn);
	CHECK_EQ(again->recents[SETTINGS_RECENT_CDROM], 1);
	CHECK(!strcmp(again->recent[SETTINGS_RECENT_CDROM][0], "/x.iso"));
	/* none at all: no section */
	settings_init(again);
	n = settings_format(again, text, sizeof text);
	CHECK(n > 0 && !strstr(text, "[recent]"));

	/* lines that aren't right are said, and the rest is read; lines beyond the room are left */
	settings_init(again);
	settings_parse(again, "[recent]\ndisk = /one\ndisk =\nbogus = /two\ncdrom = /cd\nDISK = /three\n", warn, sizeof warn);
	CHECK(warn[0]);
	CHECK_EQ(again->recents[SETTINGS_RECENT_DISK], 2);
	CHECK(!strcmp(again->recent[SETTINGS_RECENT_DISK][0], "/one") && !strcmp(again->recent[SETTINGS_RECENT_DISK][1], "/three"));
	CHECK_EQ(again->recents[SETTINGS_RECENT_CDROM], 1);
	char many[1000] = "[recent]\n";
	for (unsigned k = 0; k < SETTINGS_RECENT + 4; k++)
		snprintf(many + strlen(many), sizeof many - strlen(many), "floppy = /f%u\n", k);
	settings_init(again);
	settings_parse(again, many, warn, sizeof warn);
	CHECK_EQ(again->recents[SETTINGS_RECENT_FLOPPY], SETTINGS_RECENT);
	CHECK(!strcmp(again->recent[SETTINGS_RECENT_FLOPPY][0], "/f0"));
	free(again);
	free(s);
}

/* Several machines: names, the others' sections of their own, choosing one, adding, removing, renaming, and what's said of a file's faults */
static void test_machines(void)
{
	char why[200], warn[300];
	CHECK(settings_machine_name_ok("Mac OS 9.2.2", why, sizeof why));
	CHECK(settings_machine_name_ok("a", NULL, 0));
	CHECK(!settings_machine_name_ok("", why, sizeof why) && strstr(why, "name"));
	CHECK(!settings_machine_name_ok(" lead", why, sizeof why) && strstr(why, "space"));
	CHECK(!settings_machine_name_ok("trail ", why, sizeof why));
	CHECK(!settings_machine_name_ok("a]b", why, sizeof why) && strstr(why, "]"));
	CHECK(!settings_machine_name_ok("tab\there", why, sizeof why) && strstr(why, "control"));
	char longer[100];
	memset(longer, 'n', sizeof longer - 1);
	longer[sizeof longer - 1] = '\0';
	CHECK(!settings_machine_name_ok(longer, why, sizeof why) && strstr(why, "too long"));

	struct settings *s = malloc(sizeof *s), *again = malloc(sizeof *again);
	struct settings_machine *m = malloc(sizeof *m);
	static char text_unnamed[200000];
	CHECK(s && again && m);
	if (!s || !again || !m)
		return;
	settings_init(s);
	CHECK_EQ(settings_machine_count(s), 1);
	CHECK(!strcmp(settings_machine_label(&s->machine), "Mac"));
	CHECK(settings_machine_find(s, "mac") == 0 && settings_machine_find(s, "Nothing") == -1);
	CHECK(settings_machine_nth(s, 0) == &s->machine && settings_machine_nth(s, 1) == NULL);

	/* the machine that has no name, chosen out: it's "Mac" in the file, and read back as that */
	settings_init(s);
	s->machine.ram_mb = 192;
	s->machine.g4 = 1;
	s->machine.throttle_mhz = 733;
	s->machine.fast_start = s->machine.loop_optimisation = 0;
	s->machine.fast_memory = 1;
	s->machine.jit = 0;
	s->machine.idle_sleep = 1;
	settings_machine_init(m);
	m->g4 = 0;
	m->fast_start = m->loop_optimisation = 1;
	m->fast_memory = 0;
	m->jit = 1;
	m->idle_sleep = 0;
	snprintf(m->name, sizeof m->name, "Second");
	CHECK(settings_machine_add(s, m, why, sizeof why));
	CHECK(settings_machine_choose(s, 1));
	CHECK(!strcmp(s->machine.name, "Second") && !strcmp(s->spare[0].name, "Mac") && s->spare[0].ram_mb == 192);
	CHECK(settings_machine_find(s, "mac") == 1);
	size_t made = settings_format(s, text_unnamed, sizeof text_unnamed);
	CHECK(made > 0 && strstr(text_unnamed, "[machine Mac]") && !strstr(text_unnamed, "[machine ]"));
	settings_init(again);
	settings_parse(again, text_unnamed, warn, sizeof warn);
	CHECK(again->machine.g4 == 0 && again->spare[0].g4 == 1);
	CHECK(again->machine.throttle_mhz == 0 && again->spare[0].throttle_mhz == 733);
	CHECK(again->machine.fast_start == 1 && again->machine.fast_memory == 0 && again->machine.loop_optimisation == 1);
	CHECK(again->machine.jit == 1 && again->machine.idle_sleep == 0);
	CHECK(again->spare[0].jit == 0 && again->spare[0].idle_sleep == 1);
	CHECK(again->spare[0].fast_start == 0 && again->spare[0].fast_memory == 1 && again->spare[0].loop_optimisation == 0);
	CHECK(!warn[0] && again->spares == 1 && !strcmp(again->spare[0].name, "Mac") && again->spare[0].ram_mb == 192 &&
	      !strcmp(again->machine.name, "Second"));
	/* (and so can't be the name of another) */
	settings_machine_init(m);
	snprintf(m->name, sizeof m->name, "MAC");
	CHECK(!settings_machine_add(s, m, why, sizeof why) && strstr(why, "called that"));
	settings_init(s);

	/* the chosen one named; others added, each with what it has */
	snprintf(s->machine.name, sizeof s->machine.name, "Mac OS 9.2.2");
	s->machine.ram_mb = 256;
	s->machine.drives = 1;
	snprintf(s->machine.drive[0].path, SETTINGS_PATH, "/disks/9.img");
	settings_machine_init(m);
	snprintf(m->name, sizeof m->name, "Mac OS 8.6");
	m->ram_mb = 64;
	m->drives = 2;
	snprintf(m->drive[0].path, SETTINGS_PATH, "/disks/86.img");
	m->drive[1].cdrom = true;
	m->floppies = 1;
	snprintf(m->floppy[0], SETTINGS_PATH, "/f/one.img");
	snprintf(m->share, SETTINGS_PATH, "/Users/me/Shared");
	snprintf(m->nvram, SETTINGS_PATH, "/n/86.nvram");
	snprintf(m->rom, SETTINGS_PATH, "/r/ROM");
	snprintf(m->enabler, SETTINGS_PATH, "/elsewhere/Enabler");
	snprintf(m->phonebook, SETTINGS_PATH, "/p/book.txt");
	m->scale = 3;
	m->integer_scale = 1;
	m->swap_option_command = 1;
	m->status_bar = 0;
	m->net = 0;
	m->modem = 1;
	m->gpu = 0;
	m->sound = 0;
	CHECK(settings_machine_add(s, m, why, sizeof why));
	CHECK(!settings_machine_add(s, m, why, sizeof why) && strstr(why, "called that"));       /* (the same name) */
	snprintf(m->name, sizeof m->name, "MAC OS 9.2.2");
	CHECK(!settings_machine_add(s, m, why, sizeof why) && strstr(why, "called that"));       /* (the chosen one's, in other letters) */
	snprintf(m->name, sizeof m->name, "Empty");
	settings_machine_init(m);
	snprintf(m->name, sizeof m->name, "Empty");
	CHECK(settings_machine_add(s, m, why, sizeof why));
	snprintf(m->name, sizeof m->name, "Mac");
	CHECK(settings_machine_add(s, m, why, sizeof why) == true);                              /* (the chosen one has a name: "Mac" is free) */
	CHECK_EQ(settings_machine_count(s), 4);
	CHECK(settings_machine_find(s, "mac os 8.6") == 1 && settings_machine_find(s, "empty") == 2);
	CHECK(!settings_machine_add(s, &(struct settings_machine){ .name = "" }, why, sizeof why));       /* (no name) */

	/* in the file, and back (all of what a spare has, and the chosen one's name) */
	static char text[400000];
	size_t n = settings_format(s, text, sizeof text);
	CHECK(n > 0 && n < sizeof text);
	CHECK(strstr(text, "name = Mac OS 9.2.2") && strstr(text, "[machine Mac OS 8.6]") && strstr(text, "[machine Empty]"));
	CHECK(strstr(text, "sound = off") && strstr(text, "modem-phonebook = /p/book.txt") && strstr(text, "cdrom =\n"));
	settings_init(again);
	settings_parse(again, text, warn, sizeof warn);
	CHECK(!warn[0]);
	CHECK(!strcmp(again->machine.name, "Mac OS 9.2.2") && again->spares == 3);
	const struct settings_machine *r = settings_machine_nth(again, 1);
	CHECK(r && r->swap_option_command == 1 && again->machine.swap_option_command < 0);
	CHECK(r && !strcmp(r->enabler, "/elsewhere/Enabler"));
	CHECK(r && !strcmp(r->name, "Mac OS 8.6") && r->ram_mb == 64 && r->drives == 2 && !r->drive[0].cdrom &&
	      r->drive[1].cdrom && !r->drive[1].path[0] && !strcmp(r->drive[0].path, "/disks/86.img"));
	CHECK(r && r->floppies == 1 && !strcmp(r->floppy[0], "/f/one.img") && !strcmp(r->share, "/Users/me/Shared") &&
	      !strcmp(r->nvram, "/n/86.nvram") && !strcmp(r->rom, "/r/ROM") && !strcmp(r->phonebook, "/p/book.txt"));
	CHECK(r && r->scale == 3 && r->integer_scale == 1 && r->status_bar == 0 && r->net == 0 && r->modem == 1 && r->gpu == 0 &&
	      r->sound == 0);
	r = settings_machine_nth(again, 2);
	CHECK(r && !strcmp(r->name, "Empty") && !settings_machine_given(r) && r->gpu < 0 && r->scale < 0);
	/* the sound input's line is the file's, and stays in [sound], before the others */
	CHECK(strstr(text, "microphone = on") && strstr(text, "[sound]") < strstr(text, "[machine Mac OS 8.6]"));
	/* read again over a struct that has others: replaced, not added to */
	settings_parse(again, text, warn, sizeof warn);
	CHECK_EQ(again->spares, 3);

	/* choosing: swapped with the one chosen, which becomes a spare, whole */
	CHECK(settings_machine_choose(s, 1));
	CHECK(!strcmp(s->machine.name, "Mac OS 8.6") && s->machine.ram_mb == 64 && !strcmp(s->spare[0].name, "Mac OS 9.2.2") &&
	      s->spare[0].ram_mb == 256);
	CHECK(settings_machine_choose(s, 0) && !strcmp(s->machine.name, "Mac OS 8.6"));        /* (the one chosen: nothing to do) */
	CHECK(!settings_machine_choose(s, 9) && !strcmp(s->machine.name, "Mac OS 8.6"));
	CHECK_EQ(settings_machine_count(s), 4);

	/* renaming: not to a name that's another's (this one's own, in other letters, is all right) */
	CHECK(!settings_machine_rename(s, 2, "mac os 8.6", why, sizeof why) && strstr(why, "called that"));
	CHECK(settings_machine_rename(s, 0, "MAC OS 8.6", why, sizeof why) && !strcmp(s->machine.name, "MAC OS 8.6"));
	CHECK(!settings_machine_rename(s, 1, "a]b", why, sizeof why));
	CHECK(settings_machine_rename(s, 1, "Mac OS 9", why, sizeof why) && !strcmp(s->spare[0].name, "Mac OS 9"));
	CHECK(!settings_machine_rename(s, 7, "Whatever", why, sizeof why));

	/* removing: a spare, the others closing up (the one chosen isn't) */
	CHECK(!settings_machine_remove(s, 0) && !settings_machine_remove(s, 9));
	CHECK(settings_machine_remove(s, 1));
	CHECK_EQ(s->spares, 2);
	CHECK(!strcmp(s->spare[0].name, "Empty") && !strcmp(s->spare[1].name, "Mac") && !s->spare[2].name[0]);

	/* as many as there's room for: said when it's full */
	settings_init(s);
	unsigned added = 0;
	for (unsigned k = 0; k < SETTINGS_MACHINES + 2; k++) {
		settings_machine_init(m);
		snprintf(m->name, sizeof m->name, "Machine %u", k);
		added += settings_machine_add(s, m, why, sizeof why);
	}
	CHECK_EQ(added, SETTINGS_MACHINES - 1);
	CHECK(strstr(why, "as many"));

	/* faults in a file: said, with the rest read as it should be */
	settings_init(again);
	settings_parse(again, "[machine]\nname = Main\nram = 128\n\n[machine Other]\nram = 64\nbogus = 1\ndisk = /o.img\n"
			      "microphone = off\n\n[machine other]\nram = 32\n\n[machine Third]\nsound = on\n",
		       warn, sizeof warn);
	CHECK(warn[0]);                                                 /* (the first fault is said) */
	CHECK_EQ(again->spares, 2);
	CHECK(!strcmp(again->machine.name, "Main") && again->machine.ram_mb == 128);
	CHECK(!strcmp(again->spare[0].name, "Other") && again->spare[0].ram_mb == 64 && again->spare[0].drives == 1);
	CHECK(!strcmp(again->spare[1].name, "Third") && again->spare[1].sound == 1);
	CHECK(!again->mic_off);                                         /* (a machine's section isn't the file's sound input) */
	/* the chosen one's name that a spare has too: not kept */
	settings_init(again);
	settings_parse(again, "[machine Other]\nram = 64\n\n[machine]\nname = other\n", warn, sizeof warn);
	CHECK(warn[0] && !again->machine.name[0] && again->spares == 1);
	/* too many: the rest aren't kept */
	char many[20000] = "";
	for (unsigned k = 0; k < SETTINGS_MACHINES + 3; k++)
		snprintf(many + strlen(many), sizeof many - strlen(many), "[machine M%u]\nram = 64\n", k);
	settings_init(again);
	settings_parse(again, many, warn, sizeof warn);
	CHECK(warn[0] && strstr(warn, "many"));
	CHECK_EQ(again->spares, SETTINGS_MACHINES - 1);
	/* a file with none, as the first Blue wrote it, has none */
	settings_init(again);
	settings_parse(again, "[machine]\nram = 64\n[drives]\ndisk = /x.img\n", warn, sizeof warn);
	CHECK(!warn[0] && again->spares == 0 && !again->machine.name[0]);

	free(m);
	free(again);
	free(s);
}

/* Forwarded ports, the modem's address and USB devices: parsed, kept in the file (a machine's own, too) and read back */
static void test_network_usb(void)
{
	char why[200], warn[300], text[100];
	struct settings_forward f;

	/* a forward: tcp or udp, the host's port, the guest's; spaces or colons; this computer unless an address says */
	CHECK(settings_forward_parse("tcp 8080 80", &f, why, sizeof why));
	CHECK(!f.udp && f.host_port == 8080 && f.guest_port == 80 && !strcmp(f.address, "127.0.0.1"));
	CHECK(settings_forward_parse("  UDP   5000:5001 ", &f, why, sizeof why) && f.udp && f.host_port == 5000 && f.guest_port == 5001);
	CHECK(settings_forward_parse("tcp:0.0.0.0:2121:21", &f, why, sizeof why) && !strcmp(f.address, "0.0.0.0") &&
	      f.host_port == 2121 && f.guest_port == 21);
	CHECK(settings_forward_parse("tcp 10.1.2.3:80 8080", &f, why, sizeof why) && !strcmp(f.address, "10.1.2.3"));
	settings_forward_format(&f, text, sizeof text);
	CHECK(!strcmp(text, "tcp 10.1.2.3:80 8080"));
	CHECK(settings_forward_parse("tcp 8080 80", &f, why, sizeof why));
	settings_forward_format(&f, text, sizeof text);
	CHECK(!strcmp(text, "tcp 8080 80"));                                    /* (this computer's address isn't said) */
	/* what isn't one says why */
	CHECK(!settings_forward_parse("", &f, why, sizeof why) && strstr(why, "tcp or udp"));
	CHECK(!settings_forward_parse("tcp 8080", &f, why, sizeof why) && strstr(why, "tcp 8080 80"));
	CHECK(!settings_forward_parse("http 80 80", &f, why, sizeof why) && strstr(why, "tcp or udp"));
	CHECK(!settings_forward_parse("tcp 0 80", &f, why, sizeof why) && strstr(why, "1 to 65535"));
	CHECK(!settings_forward_parse("tcp 80 65536", &f, why, sizeof why) && strstr(why, "1 to 65535"));
	CHECK(!settings_forward_parse("tcp 80x 80", &f, why, sizeof why) && strstr(why, "1 to 65535"));
	CHECK(!settings_forward_parse("tcp -1 80", &f, why, sizeof why));
	CHECK(!settings_forward_parse("tcp 999.1.1.1:80 80", &f, why, sizeof why) && strstr(why, "IPv4"));
	CHECK(!settings_forward_parse("tcp ::1:80 80", &f, why, sizeof why));
	CHECK(!settings_forward_parse("tcp 1 2 3 4 5 6 7 8", &f, why, sizeof why));
	char many[200];
	memset(many, 'x', sizeof many - 1);
	many[sizeof many - 1] = '\0';
	CHECK(!settings_forward_parse(many, &f, why, sizeof why) && strstr(why, "too long"));

	/* conflicts: the same kind of port on an address that's the same, or on all of them */
	struct settings_forward a, b;
	CHECK(settings_forward_parse("tcp 80 8080", &a, why, sizeof why));
	CHECK(settings_forward_parse("tcp 0.0.0.0:80 8081", &b, why, sizeof why) && settings_forward_conflict(&a, &b));
	CHECK(settings_forward_parse("udp 80 80", &b, why, sizeof why) && !settings_forward_conflict(&a, &b));
	CHECK(settings_forward_parse("tcp 81 80", &b, why, sizeof why) && !settings_forward_conflict(&a, &b));
	CHECK(settings_forward_parse("tcp 10.0.0.1:80 80", &b, why, sizeof why) && !settings_forward_conflict(&a, &b));

	struct settings_machine *m = malloc(sizeof *m);
	CHECK(m != NULL);
	if (!m)
		return;
	settings_machine_init(m);
	CHECK(!settings_machine_given(m));
	CHECK(settings_forward_add(m, &a, why, sizeof why) && m->forwards == 1);
	CHECK(settings_machine_given(m));
	CHECK(!settings_forward_add(m, &a, why, sizeof why) && strstr(why, "Port 80") && strstr(why, "already"));
	CHECK(settings_forward_parse("tcp 0.0.0.0:80 1", &b, why, sizeof why) && !settings_forward_add(m, &b, why, sizeof why));
	for (unsigned k = 1; k < SETTINGS_FORWARDS; k++) {
		snprintf(text, sizeof text, "udp %u 99", 2000 + k);
		CHECK(settings_forward_parse(text, &f, why, sizeof why) && settings_forward_add(m, &f, why, sizeof why));
	}
	CHECK_EQ(m->forwards, SETTINGS_FORWARDS);
	CHECK(!settings_forward_add(m, &f, why, sizeof why) && strstr(why, "as many"));
	CHECK(settings_forward_remove(m, 0) && m->forwards == SETTINGS_FORWARDS - 1 && m->forward[0].host_port == 2001);
	CHECK(!settings_forward_remove(m, SETTINGS_FORWARDS) && !settings_forward_remove(m, 99));
	while (m->forwards > 1)
		CHECK(settings_forward_remove(m, m->forwards - 1));
	CHECK(m->forwards == 1 && m->forward[0].host_port == 2001);

	/* USB: VID:PID made 046d:c077 (any case, short ones padded) or BUS-PORT as it is; nothing else */
	char spec[SETTINGS_USB_SPEC];
	CHECK(settings_usb_spec("046D:C077", spec, sizeof spec) && !strcmp(spec, "046d:c077"));
	CHECK(settings_usb_spec("46d:c077", spec, sizeof spec) && !strcmp(spec, "046d:c077"));
	CHECK(settings_usb_spec("1-2.3.4", spec, sizeof spec) && !strcmp(spec, "1-2.3.4"));
	CHECK(settings_usb_spec("1-2", spec, sizeof spec));
	const char *bad[] = { "", "046d", "046d:", ":c077", "046d:c077:1", "12345:1", "0x46d:1", "zz:zz", " 46d:c077", "1", "1-", "-2", "1--2",
			      "1-2.", "1-.2", "1.2-3", "a-b", "1-2 3", "046d:c077 x" };
	for (unsigned k = 0; k < sizeof bad / sizeof *bad; k++)
		CHECK(!settings_usb_spec(bad[k], spec, sizeof spec));
	settings_machine_init(m);
	CHECK(settings_usb_add(m, "046D:C077", "Logitech USB Receiver", why, sizeof why) && m->usbs == 1);
	CHECK(!strcmp(m->usb[0].spec, "046d:c077") && !strcmp(m->usb[0].name, "Logitech USB Receiver"));
	CHECK(settings_usb_find(m, "046d:c077") == 0 && settings_usb_find(m, "046d:c078") == -1);
	CHECK(settings_usb_add(m, "046d:c077", NULL, why, sizeof why) && m->usbs == 1 && !strcmp(m->usb[0].name, "Logitech USB Receiver"));
	CHECK(settings_usb_add(m, "046d:c077", "Mouse", why, sizeof why) && m->usbs == 1 && !strcmp(m->usb[0].name, "Mouse"));
	CHECK(settings_usb_add(m, "1-2", "A\tname\n  ", why, sizeof why) && m->usbs == 2 && !strcmp(m->usb[1].name, "Aname"));
	CHECK(!settings_usb_add(m, "3-4", "", why, sizeof why) && strstr(why, "two USB ports") && m->usbs == 2);
	CHECK(!settings_usb_add(m, "nonsense", "", why, sizeof why) && strstr(why, "VID:PID"));
	CHECK(settings_usb_remove(m, "046D:c077") && m->usbs == 1 && !strcmp(m->usb[0].spec, "1-2"));
	CHECK(!settings_usb_remove(m, "046d:c077") && !settings_usb_remove(m, "garbage"));
	CHECK(settings_usb_remove(m, "1-2") && m->usbs == 0 && !m->usb[0].spec[0]);

	/* the modem's address */
	CHECK(settings_listen_ok("2323", why, sizeof why) && settings_listen_ok("127.0.0.1:2323", why, sizeof why) &&
	      settings_listen_ok("0.0.0.0:23", why, sizeof why) && settings_listen_ok("[::1]:2323", why, sizeof why) &&
	      settings_listen_ok("localhost:6000", why, sizeof why));
	CHECK(!settings_listen_ok("", why, sizeof why) && strstr(why, "port"));
	CHECK(!settings_listen_ok("0", why, sizeof why) && !settings_listen_ok("70000", why, sizeof why));
	CHECK(!settings_listen_ok("host:", why, sizeof why) && !settings_listen_ok(":80", why, sizeof why) && strstr(why, "before the colon"));
	CHECK(!settings_listen_ok("a b:80", why, sizeof why) && strstr(why, "spaces"));
	CHECK(!settings_listen_ok("12ab", why, sizeof why));

	/* in the file: the first machine's [network] and [usb], a spare's own lines, and back */
	struct settings *s = malloc(sizeof *s), *again = malloc(sizeof *again);
	static char file[200000];
	CHECK(s && again);
	if (!s || !again) {
		free(m);
		free(s);
		free(again);
		return;
	}
	settings_init(s);
	CHECK(settings_forward_parse("tcp 8080 80", &f, why, sizeof why) && settings_forward_add(&s->machine, &f, why, sizeof why));
	CHECK(settings_forward_parse("udp 0.0.0.0:5000 5000", &f, why, sizeof why) && settings_forward_add(&s->machine, &f, why, sizeof why));
	snprintf(s->machine.modem_listen, sizeof s->machine.modem_listen, "0.0.0.0:2323");
	snprintf(s->machine.serial, sizeof s->machine.serial, "/dev/cu.usbserial-1410");
	CHECK(settings_usb_add(&s->machine, "046d:c077", "Logitech USB Receiver", why, sizeof why));
	settings_machine_init(m);
	snprintf(m->name, sizeof m->name, "Server");
	CHECK(settings_forward_parse("tcp 2121 21", &f, why, sizeof why) && settings_forward_add(m, &f, why, sizeof why));
	snprintf(m->modem_listen, sizeof m->modem_listen, "6000");
	snprintf(m->serial, sizeof m->serial, "pty");
	CHECK(settings_usb_add(m, "1-2.3", "", why, sizeof why) && settings_usb_add(m, "0781:5581", "SanDisk", why, sizeof why));
	CHECK(settings_machine_add(s, m, why, sizeof why));
	size_t n = settings_format(s, file, sizeof file);
	CHECK(n > 0 && n < sizeof file);
	CHECK(strstr(file, "forward = tcp 8080 80\n") && strstr(file, "forward = udp 0.0.0.0:5000 5000\n") &&
	      strstr(file, "modem-listen = 0.0.0.0:2323\n"));
	CHECK(strstr(file, "[usb]") && strstr(file, "device = 046d:c077 Logitech USB Receiver\n"));
	CHECK(strstr(file, "[serial]") && strstr(file, "port = /dev/cu.usbserial-1410\n"));
	CHECK(strstr(strstr(file, "[machine Server]"), "serial-port = pty\n"));
	CHECK(strstr(file, "[machine Server]") && strstr(strstr(file, "[machine Server]"), "forward = tcp 2121 21\n") &&
	      strstr(strstr(file, "[machine Server]"), "device = 1-2.3\n") &&
	      strstr(strstr(file, "[machine Server]"), "device = 0781:5581 SanDisk\n") &&
	      strstr(strstr(file, "[machine Server]"), "modem-listen = 6000\n"));
	settings_init(again);
	settings_parse(again, file, warn, sizeof warn);
	CHECK(!warn[0]);
	CHECK_EQ(again->machine.forwards, 2);
	CHECK(!again->machine.forward[0].udp && again->machine.forward[0].host_port == 8080 && again->machine.forward[0].guest_port == 80 &&
	      !strcmp(again->machine.forward[0].address, "127.0.0.1"));
	CHECK(again->machine.forward[1].udp && !strcmp(again->machine.forward[1].address, "0.0.0.0") && again->machine.forward[1].guest_port == 5000);
	CHECK(!strcmp(again->machine.modem_listen, "0.0.0.0:2323"));
	CHECK(!strcmp(again->machine.serial, "/dev/cu.usbserial-1410"));
	CHECK(again->machine.usbs == 1 && !strcmp(again->machine.usb[0].spec, "046d:c077") &&
	      !strcmp(again->machine.usb[0].name, "Logitech USB Receiver"));
	const struct settings_machine *r = settings_machine_nth(again, 1);
	CHECK(r && !strcmp(r->serial, "pty"));
	CHECK(r && r->forwards == 1 && r->forward[0].host_port == 2121 && !strcmp(r->modem_listen, "6000") && r->usbs == 2 &&
	      !strcmp(r->usb[0].spec, "1-2.3") && !r->usb[0].name[0] && !strcmp(r->usb[1].name, "SanDisk"));
	/* read again over a struct that has others: replaced, not added to */
	settings_parse(again, file, warn, sizeof warn);
	CHECK(again->machine.forwards == 2 && again->machine.usbs == 1);
	/* choosing the other: its lines are the machine's, and the first's the spare's */
	CHECK(settings_machine_choose(s, 1));
	CHECK(s->machine.forwards == 1 && s->machine.usbs == 2 && s->spare[0].forwards == 2 && s->spare[0].usbs == 1);

	/* faults in a file: said, with the rest read as it should be */
	settings_init(again);
	settings_parse(again, "[network]\nforward = tcp 80 80\nforward = tcp 80 81\nforward = nonsense\nforward = tcp 0.0.0.0:80 1\n"
			      "forward = udp 90 90\nmodem-listen = nowhere\nmodem-listen = 2323\n\n[usb]\ndevice = 046d:c077 Mouse\n"
			      "device = bogus\ndevice = 1-2\ndevice = 3-4\ndevice =\n", warn, sizeof warn);
	CHECK(warn[0]);
	CHECK_EQ(again->machine.forwards, 2);
	CHECK(again->machine.forward[0].host_port == 80 && again->machine.forward[1].host_port == 90 && again->machine.forward[1].udp);
	CHECK(!strcmp(again->machine.modem_listen, "2323"));
	CHECK(again->machine.usbs == 2 && !strcmp(again->machine.usb[0].spec, "046d:c077") && !strcmp(again->machine.usb[1].spec, "1-2"));
	/* the serial port: a device's path or pty; anything else is said, and the line before it stays */
	settings_init(again);
	settings_parse(again, "[serial]\nport = /dev/ttyUSB0\nport = COM1\n", warn, sizeof warn);
	CHECK(strstr(warn, "[serial] port") && strstr(warn, "device's path") && !strcmp(again->machine.serial, "/dev/ttyUSB0"));
	settings_init(again);
	settings_parse(again, "[serial]\nport = PTY\n", warn, sizeof warn);
	CHECK(!warn[0] && !strcmp(again->machine.serial, "PTY"));
	settings_init(again);
	settings_parse(again, "[machine Other]\nserial-port = /dev/cu.x\nserial-port = nope\n", warn, sizeof warn);
	CHECK(warn[0] && again->spares == 1 && !strcmp(again->spare[0].serial, "/dev/cu.x"));
	/* (the first fault is the one said) */
	settings_init(again);
	settings_parse(again, "[network]\nforward = tcp\n", warn, sizeof warn);
	CHECK(strstr(warn, "[network] forward") && strstr(warn, "tcp 8080 80"));
	settings_init(again);
	settings_parse(again, "[usb]\ndevice = 1-2\nbogus = 3\n", warn, sizeof warn);
	CHECK(strstr(warn, "not a setting of [usb]") && again->machine.usbs == 1);
	/* too many forwards: the rest aren't kept */
	char lines[8000] = "[network]\n";
	for (unsigned k = 0; k < SETTINGS_FORWARDS + 3; k++)
		snprintf(lines + strlen(lines), sizeof lines - strlen(lines), "forward = tcp %u 80\n", 3000 + k);
	settings_init(again);
	settings_parse(again, lines, warn, sizeof warn);
	CHECK(warn[0] && strstr(warn, "as many") && again->machine.forwards == SETTINGS_FORWARDS);
	/* a spare's lines that aren't right are said too */
	settings_init(again);
	settings_parse(again, "[machine Other]\nforward = tcp 80 80\nforward = tcp x 80\ndevice = 1-2\nmodem-listen = 1\n", warn, sizeof warn);
	CHECK(warn[0] && again->spares == 1 && again->spare[0].forwards == 1 && again->spare[0].usbs == 1 &&
	      !strcmp(again->spare[0].modem_listen, "1"));
	/* the options and the file: a machine given forwards, devices or a modem address has them over the file's */
	struct settings_machine *base = m, *over = malloc(sizeof *over);
	CHECK(over != NULL);
	if (over) {
		settings_machine_init(base);
		CHECK(settings_forward_parse("tcp 1 1", &f, why, sizeof why) && settings_forward_add(base, &f, why, sizeof why));
		CHECK(settings_usb_add(base, "1-1", "", why, sizeof why));
		snprintf(base->modem_listen, sizeof base->modem_listen, "1111");
		snprintf(base->serial, sizeof base->serial, "/dev/cu.base");
		settings_machine_init(over);
		settings_machine_overlay(base, over);
		CHECK(base->forwards == 1 && base->usbs == 1 && !strcmp(base->modem_listen, "1111"));      /* (none given: kept) */
		CHECK(!strcmp(base->serial, "/dev/cu.base"));
		snprintf(over->serial, sizeof over->serial, "pty");
		CHECK(settings_machine_given(over));
		settings_machine_overlay(base, over);
		CHECK(!strcmp(base->serial, "pty"));
		over->serial[0] = '\0';
		CHECK(settings_forward_parse("udp 2 2", &f, why, sizeof why) && settings_forward_add(over, &f, why, sizeof why));
		CHECK(settings_usb_add(over, "2-2", "", why, sizeof why));
		snprintf(over->modem_listen, sizeof over->modem_listen, "2222");
		CHECK(settings_machine_given(over));
		settings_machine_overlay(base, over);
		CHECK(base->forwards == 1 && base->forward[0].host_port == 2 && base->forward[0].udp && base->usbs == 1 &&
		      !strcmp(base->usb[0].spec, "2-2") && !strcmp(base->modem_listen, "2222"));
		free(over);
	}
	free(m);
	free(again);
	free(s);
}

static void test_run_path(void)
{
	char path[600], def[600], *home = getenv("HOME"), saved_home[512] = "";
	snprintf(saved_home, sizeof saved_home, "%s", home ? home : "");
	setenv("HOME", "/Users/someone", 1);
	CHECK(settings_default_path(def, sizeof def));
	/* a window in real time without a script: the default; no other run (they come out the same everywhere) */
	settings_run_path(NULL, true, true, false, path, sizeof path);
	CHECK(!strcmp(path, def));
	settings_run_path(NULL, true, true, true, path, sizeof path);
	CHECK(!path[0]);
	settings_run_path(NULL, false, true, false, path, sizeof path);
	CHECK(!path[0]);
	settings_run_path(NULL, true, false, false, path, sizeof path);
	CHECK(!path[0]);
	/* told which: any run; none: none */
	settings_run_path("/my/settings.ini", false, false, true, path, sizeof path);
	CHECK(!strcmp(path, "/my/settings.ini"));
	settings_run_path("none", true, true, false, path, sizeof path);
	CHECK(!path[0]);
	if (saved_home[0])
		setenv("HOME", saved_home, 1);
}

void test_settings(void)
{
	test_parse();
	test_file();
	test_default_path();
	test_machine();
	test_machine_options();
	test_machine_network_options();
	test_restart_needed();
	test_reset();
	test_recent();
	test_machines();
	test_network_usb();
	test_run_path();
}
