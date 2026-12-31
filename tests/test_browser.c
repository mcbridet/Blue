/*
 * The file browser's model (browser.h): the folder shown and its order, hidden files, going about by
 * paths, what each kind of browser lets be chosen, the save's replace question, new folders, Recent
 * and the places, with a folder of files made for it.
 */
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../src/browser.h"
#include "../src/say.h"
#include "test.h"

static char root[512];

static char *at(const char *name)
{
	static char path[16][1100];
	static unsigned n;
	char *p = path[n++ % 16];
	snprintf(p, sizeof path[0], "%s/%s", root, name);
	return p;
}

static void make_file(const char *name, size_t size)
{
	FILE *f = fopen(at(name), "w");
	CHECK(f != NULL);
	if (!f)
		return;
	for (size_t k = 0; k < size; k++)
		fputc('x', f);
	fclose(f);
}

static void make_dir(const char *name)
{
	CHECK(mkdir(at(name), 0755) == 0 || errno == EEXIST);
}

static struct browser *open_at(enum browser_kind kind, const char *start)
{
	struct browser_request rq = { .kind = kind, .message = "Choose something", .button = "Choose", .start = start };
	struct browser *b = browser_open(&rq);
	CHECK(b != NULL);
	return b;
}

static int index_of(const struct browser *b, const char *name)
{
	for (unsigned k = 0; k < b->count; k++)
		if (!strcmp(b->entry[k].name, name))
			return (int)k;
	return -1;
}

static void test_names(void)
{
	char why[200];
	CHECK(browser_name_ok("Macintosh HD.img", why, sizeof why));
	CHECK(browser_name_ok("a b", NULL, 0));
	CHECK(!browser_name_ok("", why, sizeof why) && strstr(why, "name"));
	CHECK(!browser_name_ok("   ", why, sizeof why));
	CHECK(!browser_name_ok("a/b", why, sizeof why) && strstr(why, "slash"));
	CHECK(!browser_name_ok(".", why, sizeof why) && !browser_name_ok("..", why, sizeof why));
	CHECK(!browser_name_ok("tab\there", why, sizeof why));
	char longer[400];
	memset(longer, 'x', sizeof longer - 1);
	longer[sizeof longer - 1] = '\0';
	CHECK(!browser_name_ok(longer, why, sizeof why) && strstr(why, "too long"));

	char text[40];
	browser_size_text(0, text, sizeof text);
	CHECK(!strcmp(text, "0 bytes"));
	browser_size_text(1, text, sizeof text);
	CHECK(!strcmp(text, "1 byte"));
	browser_size_text(999, text, sizeof text);
	CHECK(!strcmp(text, "999 bytes"));
	browser_size_text(1500, text, sizeof text);
	CHECK(!strcmp(text, "1.5 KB"));
	browser_size_text(2147483648ull, text, sizeof text);
	CHECK(!strcmp(text, "2.1 GB"));
	browser_size_text(25000000ull, text, sizeof text);
	CHECK(!strcmp(text, "25 MB"));
}

/* A folder's order (folders first, then by name, not by case), hidden files, sizes */
static void test_listing(void)
{
	make_dir("list");
	make_dir("list/Zebra");
	make_dir("list/apple");
	make_dir("list/.secret");
	make_file("list/banana.img", 1500);
	make_file("list/Cherry.iso", 10);
	make_file("list/.hidden", 1);
	make_file("list/aardvark", 0);
	struct browser *b = open_at(BROWSER_FILE, at("list"));
	CHECK(!strcmp(b->dir, at("list")) && !strcmp(b->path_edit, at("list")) && !b->error[0]);
	CHECK_EQ(b->count, 5);
	const char *order[] = { "apple", "Zebra", "aardvark", "banana.img", "Cherry.iso" };
	for (unsigned k = 0; k < 5 && k < b->count; k++)
		CHECK(!strcmp(b->entry[k].name, order[k]));
	CHECK(b->entry[0].dir && b->entry[1].dir && !b->entry[2].dir);
	CHECK_EQ(b->entry[3].size, 1500);
	CHECK(b->selected == -1 && !browser_can_choose(b));
	/* hidden files shown, and the ones selected stay so */
	browser_select(b, index_of(b, "banana.img"));
	browser_hidden(b, true);
	CHECK_EQ(b->count, 7);
	CHECK(index_of(b, ".hidden") >= 0 && index_of(b, ".secret") >= 0);
	CHECK(b->selected >= 0 && !strcmp(b->entry[b->selected].name, "banana.img"));
	browser_hidden(b, false);
	CHECK_EQ(b->count, 5);
	/* a link to a folder is a folder (and a broken one is a file that's there) */
	CHECK(symlink(at("list/apple"), at("list/link-to-folder")) == 0);
	CHECK(symlink(at("list/nowhere"), at("list/broken")) == 0);
	browser_refresh(b);
	CHECK(b->entry[index_of(b, "link-to-folder")].dir);
	CHECK(!b->entry[index_of(b, "broken")].dir);
	browser_free(b);

	/* a lot of files: the most that's shown, and said */
	make_dir("many");
	for (unsigned k = 0; k < BROWSER_ENTRIES + 20; k++) {
		char name[64];
		snprintf(name, sizeof name, "many/f%05u", k);
		FILE *f = fopen(at(name), "w");
		if (f)
			fclose(f);
	}
	b = open_at(BROWSER_FILE, at("many"));
	CHECK(b->count == BROWSER_ENTRIES && b->truncated);
	browser_free(b);
}

/* Going by paths: relative, "..", "~", doubled slashes, and what fails (the folder stays) */
static void test_go(void)
{
	make_dir("go");
	make_dir("go/in");
	make_dir("go/in/deeper");
	make_file("go/in/file.img", 3);
	struct browser *b = open_at(BROWSER_FILE, at("go"));
	CHECK(browser_go(b, "in"));
	CHECK(!strcmp(b->dir, at("go/in")));
	CHECK(browser_go(b, "./deeper/../deeper//"));
	CHECK(!strcmp(b->dir, at("go/in/deeper")));
	CHECK(browser_go(b, "../.."));
	CHECK(!strcmp(b->dir, at("go")));
	CHECK(browser_go(b, "/"));
	CHECK(!strcmp(b->dir, "/"));
	CHECK(browser_go(b, ".."));                                     /* (nothing above the root) */
	CHECK(!strcmp(b->dir, "/"));
	CHECK(browser_go(b, "~"));
	CHECK(!strcmp(b->dir, root));
	CHECK(browser_go(b, "~/go/in"));
	CHECK(!strcmp(b->dir, at("go/in")));
	/* up selects the folder it came out of */
	CHECK(browser_go(b, "deeper"));
	browser_up(b);
	CHECK(!strcmp(b->dir, at("go/in")) && b->selected >= 0 && !strcmp(b->entry[b->selected].name, "deeper"));
	browser_up(b);
	browser_up(b);
	CHECK(!strcmp(b->dir, root));
	CHECK(browser_go(b, "/"));
	browser_up(b);
	CHECK(!strcmp(b->dir, "/"));
	/* a file: its folder, with it selected */
	CHECK(browser_go(b, at("go/in/file.img")));
	CHECK(!strcmp(b->dir, at("go/in")) && b->selected >= 0 && !strcmp(b->entry[b->selected].name, "file.img"));
	/* what isn't there says so, and nothing moves */
	CHECK(!browser_go(b, at("go/nothing")));
	CHECK(strstr(b->error, "nothing") && strstr(b->error, "No such file"));
	CHECK(!strcmp(b->dir, at("go/in")));
	char big[2200];
	memset(big, 'a', sizeof big - 1);
	big[0] = '/';
	big[sizeof big - 1] = '\0';
	CHECK(!browser_go(b, big) && strstr(b->error, "too long"));
	/* going again clears it */
	CHECK(browser_go(b, ".") && !b->error[0]);
	browser_free(b);

	/* a folder that can't be read is left as it was */
	if (geteuid() != 0) {
		make_dir("go/locked");
		CHECK(chmod(at("go/locked"), 0) == 0);
		b = open_at(BROWSER_FILE, at("go"));
		CHECK(!browser_go(b, "locked") && strstr(b->error, "Permission denied"));
		CHECK(!strcmp(b->dir, at("go")) && b->count > 0);
		browser_free(b);
		chmod(at("go/locked"), 0755);
	}

	/* a start that isn't there is the home folder; one that's a file selects it */
	b = open_at(BROWSER_FILE, at("go/not/there"));
	CHECK(!strcmp(b->dir, root) && !b->error[0]);
	browser_free(b);
	b = open_at(BROWSER_FILE, at("go/in/file.img"));
	CHECK(!strcmp(b->dir, at("go/in")) && b->selected >= 0);
	browser_free(b);
	b = open_at(BROWSER_FILE, NULL);
	CHECK(!strcmp(b->dir, root));
	browser_free(b);
}

/* A file's browser: the selection, Open for a folder, double-click, Return, moving, typing to find */
static void test_file(void)
{
	make_dir("file");
	make_dir("file/Sub");
	make_file("file/a.img", 5);
	make_file("file/b.iso", 6);
	make_file("file/Sub/c.img", 7);
	struct browser *b = open_at(BROWSER_FILE, at("file"));
	CHECK(!browser_can_choose(b) && !strcmp(browser_button(b), "Choose"));
	/* a folder selected: the button says Open, and opens it */
	browser_select(b, index_of(b, "Sub"));
	CHECK(browser_can_choose(b) && !strcmp(browser_button(b), "Open"));
	browser_choose(b);
	CHECK(b->state == BROWSER_OPEN && !strcmp(b->dir, at("file/Sub")) && b->selected == -1);
	CHECK(!browser_can_choose(b));
	browser_up(b);
	/* a file selected: the button chooses it */
	browser_select(b, index_of(b, "b.iso"));
	CHECK(browser_can_choose(b) && !strcmp(browser_button(b), "Choose"));
	browser_choose(b);
	CHECK(b->state == BROWSER_CHOSEN);
	char *path = browser_take(b);
	CHECK(path && !strcmp(path, at("file/b.iso")));
	free(path);
	CHECK(browser_take(b) == NULL);
	browser_free(b);

	/* double-clicked: a folder is opened and a file chosen at once */
	b = open_at(BROWSER_FILE, at("file"));
	browser_open_entry(b, index_of(b, "Sub"));
	CHECK(!strcmp(b->dir, at("file/Sub")) && b->state == BROWSER_OPEN);
	browser_open_entry(b, 0);
	CHECK(b->state == BROWSER_CHOSEN);
	path = browser_take(b);
	CHECK(path && !strcmp(path, at("file/Sub/c.img")));
	free(path);
	browser_free(b);

	/* moving about, and typing to find */
	b = open_at(BROWSER_FILE, at("file"));
	browser_move(b, 1);
	CHECK(b->selected == 0);                                        /* (Sub, the folder) */
	browser_move(b, 1);
	CHECK(b->selected == 1);
	browser_move(b, 10);
	CHECK(b->selected == 2);                                        /* (the last stays) */
	browser_move(b, -1);
	browser_move(b, -5);
	CHECK(b->selected == 0);
	browser_select(b, -1);
	browser_move(b, -1);
	CHECK(b->selected == 2);                                        /* (nothing selected: from the other end) */
	CHECK(browser_find(b, "B.") && b->selected == index_of(b, "b.iso"));
	CHECK(browser_find(b, "su") && b->selected == index_of(b, "Sub"));
	CHECK(!browser_find(b, "zz") && b->selected == index_of(b, "Sub"));
	CHECK(!browser_find(b, ""));
	browser_cancel(b);
	CHECK(b->state == BROWSER_CANCELLED && browser_take(b) == NULL);
	browser_free(b);
}

/* A folder's: the folder shown if none is selected, files that can't be, Recent's folders */
static void test_folder(void)
{
	make_dir("folder");
	make_dir("folder/One");
	make_file("folder/a.img", 1);
	struct browser *b = open_at(BROWSER_FOLDER, at("folder"));
	CHECK(browser_can_choose(b));
	browser_select(b, index_of(b, "a.img"));
	CHECK(b->selected == -1);                                       /* (a file can't be chosen) */
	browser_open_entry(b, index_of(b, "a.img"));
	CHECK(b->state == BROWSER_OPEN);
	browser_move(b, 5);
	CHECK(b->selected == index_of(b, "One"));                       /* (moving stops at the folders) */
	CHECK(!browser_find(b, "a"));
	browser_choose(b);
	char *path = browser_take(b);
	CHECK(b->state == BROWSER_CHOSEN && path && !strcmp(path, at("folder/One")));
	free(path);
	browser_free(b);

	b = open_at(BROWSER_FOLDER, at("folder"));
	browser_choose(b);                                              /* (nothing selected: this one) */
	path = browser_take(b);
	CHECK(path && !strcmp(path, at("folder")));
	free(path);
	browser_free(b);

	/* a file typed isn't a folder */
	b = open_at(BROWSER_FOLDER, at("folder"));
	CHECK(!browser_go(b, at("folder/a.img")) && strstr(b->error, "isn't a folder"));
	CHECK(!strcmp(b->dir, at("folder")));
	browser_free(b);
}

/* A save: the name suggested (not one that's there), the replace question, a folder's name, a folder to put it in */
static void test_save(void)
{
	make_dir("save");
	make_file("save/Disk.img", 1);
	make_file("save/Disk 2.img", 1);
	struct browser_request rq = { .kind = BROWSER_SAVE, .message = "Where", .button = "Create", .name = "Disk.img",
				      .start = at("save") };
	struct browser *b = browser_open(&rq);
	CHECK(b && !strcmp(b->name, "Disk 3.img"));                    /* (not a name that's taken) */
	CHECK(browser_can_choose(b) && !strcmp(browser_button(b), "Create"));
	browser_choose(b);
	CHECK(b->state == BROWSER_CHOSEN);
	char *path = browser_take(b);
	CHECK(path && !strcmp(path, at("save/Disk 3.img")));
	free(path);
	browser_free(b);

	/* a name that's there is asked about: the second time it's chosen */
	b = browser_open(&rq);
	snprintf(b->name, sizeof b->name, "Disk.img");
	browser_choose(b);
	CHECK(b->state == BROWSER_OPEN && browser_asks_replace(b) && !strcmp(browser_button(b), "Replace"));
	snprintf(b->name, sizeof b->name, "Disk 2.img");                /* (another that's there: asked again) */
	CHECK(!browser_asks_replace(b) && !strcmp(browser_button(b), "Create"));
	browser_choose(b);
	CHECK(b->state == BROWSER_OPEN && browser_asks_replace(b));
	snprintf(b->name, sizeof b->name, "Disk.img");
	CHECK(!browser_asks_replace(b));                                /* (it asks of one at a time) */
	browser_choose(b);
	CHECK(b->state == BROWSER_OPEN && browser_asks_replace(b));
	browser_choose(b);                                              /* (asked: this one is chosen) */
	CHECK(b->state == BROWSER_CHOSEN);
	free(browser_take(b));
	b->state = BROWSER_OPEN;
	snprintf(b->name, sizeof b->name, "Disk 2.img");
	browser_choose(b);
	CHECK(b->state == BROWSER_OPEN && browser_asks_replace(b));
	browser_choose(b);
	CHECK(b->state == BROWSER_CHOSEN);
	path = browser_take(b);
	CHECK(path && !strcmp(path, at("save/Disk 2.img")));
	free(path);
	browser_free(b);

	/* a save that may be a file that's there (Mac OS's settings, used as they are): not asked about, not renamed */
	rq.existing_ok = true;
	rq.name = "Disk.img";
	b = browser_open(&rq);
	CHECK(!strcmp(b->name, "Disk.img") && !browser_asks_replace(b));
	browser_choose(b);
	CHECK(b->state == BROWSER_CHOSEN);
	path = browser_take(b);
	CHECK(path && !strcmp(path, at("save/Disk.img")));
	free(path);
	browser_free(b);
	rq.existing_ok = false;

	/* a name that can't be a file's, and one that's a folder */
	b = browser_open(&rq);
	snprintf(b->name, sizeof b->name, "a/b");
	CHECK(!browser_can_choose(b));
	b->name[0] = '\0';
	CHECK(!browser_can_choose(b));
	make_dir("save/Folder");
	snprintf(b->name, sizeof b->name, "Folder");
	browser_choose(b);
	CHECK(b->state == BROWSER_OPEN && strstr(b->error, "folder called"));
	/* a file clicked puts its name in the field (a folder's isn't) */
	browser_select(b, index_of(b, "Disk.img"));
	CHECK(!strcmp(b->name, "Disk.img"));
	browser_select(b, index_of(b, "Folder"));
	CHECK(!strcmp(b->name, "Disk.img"));
	/* a file typed: its name, in its folder */
	CHECK(browser_go(b, at("save/Disk 2.img")));
	CHECK(!strcmp(b->name, "Disk 2.img") && !strcmp(b->dir, at("save")));
	/* double-clicking one is choosing it (and being asked) */
	browser_open_entry(b, index_of(b, "Disk.img"));
	CHECK(b->state == BROWSER_OPEN && browser_asks_replace(b));
	browser_free(b);

	/* a folder that can't be written in */
	if (geteuid() != 0) {
		make_dir("save/readonly");
		CHECK(chmod(at("save/readonly"), 0555) == 0);
		rq.start = at("save/readonly");
		b = browser_open(&rq);
		browser_choose(b);
		CHECK(b->state == BROWSER_OPEN && strstr(b->error, "Can't save") && strstr(b->error, "Permission denied"));
		browser_free(b);
		chmod(at("save/readonly"), 0755);
	}
	rq.start = at("save");

	/* a new folder: made and shown; a name that can't be, or is there, says so */
	b = browser_open(&rq);
	CHECK(browser_new_folder(b, "Disks"));
	CHECK(!strcmp(b->dir, at("save/Disks")) && b->count == 0);
	struct stat st;
	CHECK(stat(at("save/Disks"), &st) == 0 && S_ISDIR(st.st_mode));
	browser_up(b);
	CHECK(!browser_new_folder(b, "Disks") && strstr(b->error, strerror(EEXIST)));
	CHECK(!browser_new_folder(b, "a/b") && strstr(b->error, "slash"));
	CHECK(!browser_new_folder(b, "") && strstr(b->error, "name"));
	CHECK(!strcmp(b->dir, at("save")));
	browser_free(b);
}

/* Recent: what's still there, for files or for folders, chosen from at once */
static void test_recent(void)
{
	make_dir("recent");
	make_dir("recent/Folder");
	make_file("recent/one.img", 10);
	make_file("recent/two.iso", 20);
	const char *recent[] = { at("recent/two.iso"), at("recent/gone.img"), at("recent/Folder"), at("recent/one.img") };
	struct browser_request rq = { .kind = BROWSER_FILE, .message = "Choose", .button = "Insert", .start = at("recent"),
				      .recent = recent, .recents = 4 };
	struct browser *b = browser_open(&rq);
	CHECK_EQ(b->recents, 4);
	browser_recent(b);
	CHECK(b->recent_view && !b->dir[0] && !strcmp(b->path_edit, "Recent"));
	CHECK_EQ(b->count, 2);                                          /* (not the one that's gone, nor a folder) */
	CHECK(!strcmp(b->entry[0].name, "two.iso") && !strcmp(b->entry[0].full, at("recent/two.iso")));
	CHECK(!strcmp(b->entry[1].name, "one.img") && b->entry[1].size == 10);
	browser_up(b);                                                  /* (nowhere above it) */
	CHECK(b->recent_view);
	browser_open_entry(b, 1);
	CHECK(b->state == BROWSER_CHOSEN);
	char *path = browser_take(b);
	CHECK(path && !strcmp(path, at("recent/one.img")));
	free(path);
	browser_free(b);

	rq.kind = BROWSER_FOLDER;
	b = browser_open(&rq);
	browser_recent(b);
	CHECK_EQ(b->count, 1);
	CHECK(!browser_can_choose(b));                                  /* (nothing selected in it) */
	browser_select(b, 0);
	CHECK(browser_can_choose(b));
	browser_choose(b);
	path = browser_take(b);
	CHECK(path && !strcmp(path, at("recent/Folder")));
	free(path);
	/* going to a place leaves it */
	b->state = BROWSER_OPEN;
	browser_place(b, 0);
	CHECK(!b->recent_view && b->dir[0]);
	browser_free(b);
}

/* Home and the rest, in order, each once, and a place of the request's own */
static void test_places(void)
{
	make_dir("places");
	make_dir("places/Desktop");
	make_dir("places/Documents");
	CHECK(setenv("HOME", at("places"), 1) == 0);
	struct browser_request rq = { .kind = BROWSER_FILE, .place_name = "Disks", .place_path = at("places/Documents") };
	struct browser *b = browser_open(&rq);
	CHECK(!strcmp(b->dir, at("places")));
	CHECK(b->places >= 4);
	CHECK(!strcmp(b->place[0].name, "Home") && !strcmp(b->place[0].path, at("places")));
	CHECK(!strcmp(b->place[1].name, "Desktop") && !strcmp(b->place[2].name, "Documents"));
	/* (Documents is a place already: the request's isn't a second) */
	unsigned documents = 0, computer = 0;
	for (unsigned k = 0; k < b->places; k++) {
		documents += !strcmp(b->place[k].path, at("places/Documents"));
		computer += !strcmp(b->place[k].path, "/");
	}
	CHECK(documents == 1 && computer == 1);
	browser_place(b, 1);
	CHECK(!strcmp(b->dir, at("places/Desktop")));
	browser_place(b, 999);                                          /* (no such place: nothing) */
	CHECK(!strcmp(b->dir, at("places/Desktop")));
	browser_free(b);
	rq.place_path = at("places/Desktop/none");                      /* (a place that isn't there isn't shown) */
	b = browser_open(&rq);
	for (unsigned k = 0; k < b->places; k++)
		CHECK(strcmp(b->place[k].name, "Disks"));
	browser_free(b);
	CHECK(setenv("HOME", root, 1) == 0);
}

void test_browser(void)
{
	const char *tmp = getenv("TMPDIR");
	char *saved = getenv("HOME"), home[512] = "";
	snprintf(home, sizeof home, "%s", saved ? saved : "");
	snprintf(root, sizeof root, "%s/blue-browser-XXXXXX", tmp && tmp[0] ? tmp : "/tmp");
	if (!mkdtemp(root)) {
		CHECK(!"mkdtemp");
		return;
	}
	char real[PATH_MAX];                                            /* (realpath() wants PATH_MAX) */
	if (realpath(root, real))                                       /* (macOS's /var is /private/var) */
		say(root, sizeof root, "%s", real);
	setenv("HOME", root, 1);
	test_names();
	test_listing();
	test_go();
	test_file();
	test_folder();
	test_save();
	test_recent();
	test_places();
	char cmd[1200];                         /* (room for the folder's name twice) */
	snprintf(cmd, sizeof cmd, "chmod -R u+rwx '%s'; rm -rf '%s'", root, root);
	if (system(cmd))
		CHECK(!"rm");
	if (home[0])
		setenv("HOME", home, 1);
}
