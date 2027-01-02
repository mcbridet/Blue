#include "oldworld.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "be.h"
#include "dmg.h"
#include "hfs.h"
#include "hfsread.h"
#include "mem.h"
#include "rsrc.h"
#include "sound7.h"
#include "startup.h"

enum {
	SYSTEM = 0x7A737973, FINDER = 0x464E4452, ENABLER = 0x67626C79, VERS = 0x76657273,
	CODE = 0x434F4445, SCOD = 0x73636F64, BOOT = 0x626F6F74, TBXI = 0x74627869,
	FOLDERS = 0x666C6423, MAX_FORK = 16 * 1024 * 1024
};

static int fail(char *why, size_t len, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(why, len, fmt, ap);
	va_end(ap);
	return -1;
}

int oldworld_rom(const char *path, struct rom *rom, char *why, size_t len)
{
	if (!path || !path[0])
		return fail(why, len, "Old World Mode needs a ROM. Choose one in Mac & Startup or use --rom.");
	if (rom_load(path, rom, why, len))
		return -1;
	if (rom->format == ROM_FORMAT_RAW || rom_stored_checksum(rom) != rom_computed_checksum(rom)) {
		rom_free(rom);
		return fail(why, len, "Choose a valid New World Mac OS ROM. Try patched 1.7.1 for System 7 or retail Mac OS 8.1.");
	}
	return 0;
}

static bool resource(const uint8_t *fork, size_t n, uint32_t type, int id, struct rsrc *r)
{
	for (unsigned i = 0; i < 1024 && !rsrc_find(fork, n, type, i, r); i++)
		if (r->id == id)
			return true;
	return false;
}

static uint8_t *read_fork(const struct hfsread_volume *v, const struct hfsread_fork *fork)
{
	if (!fork->size || fork->size > MAX_FORK)
		return NULL;
	uint8_t *bytes = malloc(fork->size);
	if (bytes && hfsread_read(v, fork, 0, bytes, fork->size)) {
		free(bytes);
		return NULL;
	}
	return bytes;
}

/* A folder's name in 'fld#' 0, a list of types, each with a word, a byte
 * and a Pascal string, padded to an even length */
static bool folder_name(const uint8_t *fork, size_t n, uint32_t type, char *name, size_t len)
{
	struct rsrc r;
	if (!resource(fork, n, FOLDERS, 0, &r))
		return false;
	for (uint32_t at = 0; at < r.len && r.len - at >= 8;) {
		uint32_t chars = r.data[at + 7];
		if (chars > r.len - at - 8)
			return false;
		if (be32(r.data + at) == type && chars && chars <= 31) {
			hfs_to_utf8(r.data + at + 8, chars, name, len);
			return true;
		}
		at += (8 + chars + 1) & ~1u;
	}
	return false;
}

bool oldworld_folder(const struct hfsread_volume *v, uint32_t type, struct hfsread_file *folder)
{
	struct hfsread_file sys;
	char name[3 * 31 + 1];
	bool named = false;
	if (hfsread_find(v, v->blessed, SYSTEM, &sys) == 1) {
		uint8_t *fork = read_fork(v, &sys.rsrc);
		named = fork && folder_name(fork, sys.rsrc.size, type, name, sizeof name);
		free(fork);
	}
	if (named && hfsread_lookup(v, v->blessed, name, folder) == 1 && folder->folder)
		return true;
	const char *english = type == OLDWORLD_EXTENSIONS ? "Extensions" :
			      type == OLDWORLD_CONTROL_PANELS ? "Control Panels" : "Extensions (Disabled)";
	return hfsread_lookup(v, v->blessed, english, folder) == 1 && folder->folder;
}

/* 'vers' 1 can say 7.5 even on a 7.5.3 CD. 'vers' 2 is the System release. */
static unsigned version(const uint8_t *fork, size_t n, int id)
{
	struct rsrc r;
	return resource(fork, n, VERS, id, &r) && r.len >= 2 ? be16(r.data) : 0;
}

static unsigned system_release(const struct hfsread_volume *v, const struct hfsread_file *sys)
{
	uint8_t *fork = read_fork(v, &sys->rsrc);
	if (!fork)
		return 0;
	unsigned os = version(fork, sys->rsrc.size, 2);
	if (!os)
		os = version(fork, sys->rsrc.size, 1);
	free(fork);
	return os;
}

static bool early_system(unsigned os)
{
	return (os >= 0x710 && os <= 0x71F) || (os >= 0x750 && os <= 0x76F) || os == 0x800 || os == 0x810;
}

static void release_name(unsigned os, char *name, size_t len)
{
	const char *family = os >= 0x800 ? "Mac OS" : "System";
	if (os & 15)
		snprintf(name, len, "%s %x.%x.%x", family, os >> 8, (os >> 4) & 15, os & 15);
	else
		snprintf(name, len, "%s %x.%x", family, os >> 8, (os >> 4) & 15);
}

static bool boot_system(struct disk_reader *reader, struct hfsread_volume *v, struct hfsread_file *sys)
{
	const struct disk *d = reader->d;
	return disk_bootable(d, reader->part) &&
	       !hfsread_open_with(v, disk_read, reader, d->part[reader->part].size) && v->blessed &&
	       hfsread_find(v, v->blessed, SYSTEM, sys) == 1;
}

bool oldworld_required(const struct nk_boot_options *opt, const struct startup *selected, char *why, size_t len)
{
	if (opt->old_world)
		return false;
	for (unsigned k = 0; k < opt->disks; k++) {
		if (!opt->disk[k] || (selected && k != selected->drive))
			continue;
		struct disk d;
		if (disk_open(&d, NULL, opt->disk[k], true, opt->cdrom[k]))
			continue;
		for (unsigned p = 0; p < d.partitions; p++) {
			struct disk_reader reader = { &d, p };
			struct hfsread_volume v;
			struct hfsread_file sys;
			if ((selected && p != selected->part) || !boot_system(&reader, &v, &sys))
				continue;
			unsigned os = system_release(&v, &sys);
			disk_close(&d);
			if (!early_system(os))
				return false;  /* later drives are data disks */
			char name[32];
			release_name(os, name, sizeof name);
			snprintf(why, len, "%s on drive %u needs Old World Mode. Turn it on in Mac & Startup.", name, k + 1);
			return true;
		}
		disk_close(&d);
	}
	return false;
}

/* Finder 7.1.4 tries the optional Drag Manager, gets memFullErr from
 * ABED/C301 and exits to the shell (itself). Use its own no-Drag-Manager
 * branch. The offset is within the *compressed* CODE 79, not the disk.
 * Only change a literal byte in this particular version and instruction. */
static bool finder_fix(uint8_t *fork, size_t n)
{
	struct rsrc r;
	if (version(fork, n, 1) != 0x0714 || !resource(fork, n, CODE, 79, &r) || r.len != 1460 ||
	    be32(r.data) != 0xA89F6572 || be16(r.data + 356) != 0x0167 || r.data[358] != 0x62 ||
	    be32(r.data + 361) != 0x64726167 || be32(r.data + 425) != 0xC301ABED)
		return false;
	fork[(r.data - fork) + 357] = 0x60;
	return true;
}

/* The 7.5.3 CD predates iMac,1. Let its Easy Install rule for a NuBus
 * Power Mac match the iMac's Gestalt ID. This installs the 7.5 base System
 * and 7.5 Update, as on the CD. The PCI System needs a different enabler.
 * Localized CDs have the same rule in a script of another size. */
static bool installer_fix(uint8_t *fork, size_t n)
{
	struct rsrc r;
	if (!resource(fork, n, 0x696E726C, 25611, &r) || r.len != 24 || be32(r.data + 4) != 0x00020001 ||
	    memcmp(r.data + 8, "mach", 4) || be16(r.data + 12) != 1 || be32(r.data + 14) != 75 ||
	    be16(r.data + 22) != 0x044C)
		return false;
	put_be32(fork + (r.data - fork) + 14, 406);
	return true;
}

/* The retail 8.1 System contains its PCI sound drivers but doesn't load
 * their libraries on the iMac ('gusd' maps 406 to 'gtbl' 37). Add just
 * the two nlib entries to that table on the prepared copy. Keep the other
 * machines' tables and all other resources at their original offsets by
 * putting the extended table at the end of the resource data. */
static uint8_t *audio_81(const uint8_t *fork, uint32_t size, uint32_t *length)
{
	enum { GTBL = 0x6774626C, NLIB = 0x6E6C6962, NIFT = 0x6E696674, INSERT = 192 };
	struct rsrc table, dav, codec, ports;
	if (!fork || !resource(fork, size, GTBL, 37, &table) || table.len != 296 ||
	    be32(table.data) != 0x0001B0D7 || be32(table.data + 4) != 0xEF880023 ||
	    be32(table.data + INSERT - 4) != 0xB0D8 || be32(table.data + INSERT) != 0x000A0000 ||
	    !resource(fork, size, NLIB, -20536, &dav) || dav.len != 22672 ||
	    be32(dav.data + 0x28C0) != 0x547D063E || be32(dav.data + 0x398C) != 0x547F063E ||
	    !resource(fork, size, NLIB, -20537, &codec) || codec.len != 10462 ||
	    !resource(fork, size, NIFT, -20493, &ports) || ports.len != 52552 ||
	    be32(ports.data + 0x6DBC) != 0x2C1C0197 || be32(ports.data + 0x6DC0) != 0x418215DC)
		return NULL;
	uint32_t map = be32(fork + 4), data_len = be32(fork + 8), map_len = be32(fork + 12);
	uint32_t added = 4 + table.len + 16;
	if (size > MAX_FORK - added || be32(fork) + data_len != map || map_len != size - map)
		return NULL;
	/* rsrc_find validated the type list through 'gtbl' and its entry.
	 * Locate its reference again to update the 24-bit resource offset. */
	const uint8_t *types = fork + map + be16(fork + map + 24);
	const uint8_t *type = types + 2;
	while (type <= fork + size - 8 && be32(type) != GTBL)
		type += 8;
	if (type > fork + size - 8 || be16(type + 6) > (size_t)(fork + size - types))
		return NULL;
	const uint8_t *ref = types + be16(type + 6);
	while (ref <= fork + size - 12 && be16(ref) != 37)
		ref += 12;
	if (ref > fork + size - 12)
		return NULL;
	uint8_t *copy = malloc(size + added);
	if (!copy)
		return NULL;
	memcpy(copy, fork, map);
	put_be32(copy + 4, map + added);
	put_be32(copy + 8, data_len + added);
	memcpy(copy + map + added, fork + map, map_len);
	memcpy(copy + map + added, copy, 16);
	put_be32(copy + (ref - fork) + added + 4, (uint32_t)ref[4] << 24 | data_len);
	put_be32(copy + map, table.len + 16);
	uint8_t *t = copy + map + 4;
	memcpy(t, table.data, INSERT);
	put_be16(t + 6, be16(t + 6) + 2);
	for (unsigned i = 0; i < 2; i++) {
		uint8_t *entry = t + INSERT + 8 * i;
		put_be16(entry, 10);     /* load an nlib */
		put_be32(entry + 2, 0);
		put_be16(entry + 6, (uint16_t)(i ? codec.id : dav.id));
	}
	memcpy(t + INSERT + 16, table.data + INSERT, table.len - INSERT);
	/* The port component's machine switch: allow 406 to use the same
	 * speaker, headphones and CD layout as 407. Gestalt stays iMac,1. */
	copy[(ports.data - fork) + 0x6DBF] = 0x96;
	/* DAVAudioLib uses a low-bit-first mask, but this ROM indexes its
	 * interrupt handlers from the high bit. Convert only the table index
	 * on install and removal (subfic r29/r31,r3,31). */
	put_be32(copy + (dav.data - fork) + 0x28C0, 0x23A3001F);
	put_be32(copy + (dav.data - fork) + 0x398C, 0x23E3001F);
	*length = size + added;
	return copy;
}

/* QuickDraw in ROM 1.7.1 borrows all but 2K of the application stack for
 * temporary buffers. An 8.1 DAVAudio interrupt while drawing an alert
 * needs more: the stack ran into the heap by over 1K and the next region
 * resize failed with system error 25. Leave 8K at the two StackSpace
 * calls. Only the mapped copy of the ROM changes. */
static bool audio_stack(struct mem *mem)
{
	const uint32_t offsets[] = { 0x9626E, 0x9E234 };
	for (unsigned i = 0; i < 2; i++) {
		uint32_t at = ROM_BASE + offsets[i];
		if (!mem_ok(mem, at - 6, 12, MEM_R) || mem_r32(mem, at - 6) != 0x20780594 ||
		    mem_r32(mem, at - 2) != 0x4E900480 || mem_r32(mem, at + 2) != 2048)
			return false;
	}
	for (unsigned i = 0; i < 2; i++)
		put_be32(mem_ptr(mem, ROM_BASE + offsets[i] + 2), 8192);
	return true;
}

struct extra {
	uint8_t *bytes;
	uint32_t data_len, rsrc_len;
	uint64_t rsrc;
	const char *name;
	unsigned os;
	uint32_t date_time;    /* the 8.1 control panel to move on the copy, if present */
	uint32_t floppy_cd;    /* Disk Tools 2's incompatible Apple CD-ROM INIT */
	uint8_t *audio;
	uint32_t system_id, audio_len;
	uint32_t extensions;   /* the Extensions folder, if there is one */
	uint32_t panels;       /* ... and the Control Panels folder */
	uint32_t sound7_len;
	uint8_t sound7[SOUND7_FORK_SIZE];
};

static const char *enabler_name(unsigned os)
{
	if (os < 0x750)
		return "System.Enabler.356_patched_71x.bin";
	if (os < 0x800)
		return "System.Enabler.356_patched_75x76x.bin";
	return "the iMac System Enabler";
}

void oldworld_enabler_hint(unsigned os, bool installed, char *out, size_t size)
{
	char release[32];
	release_name(os, release, sizeof release);
	if (!early_system(os))
		snprintf(out, size, "7.1.x: 71x.bin    7.5/7.6: 75x76x.bin    Retail 8.1: leave blank");
	else if (os == 0x810)
		snprintf(out, size, "Retail Mac OS 8.1: leave System Enabler blank.");
	else if (installed)
		snprintf(out, size, "%s: enabler already installed. Leave blank.", release);
	else
		snprintf(out, size, "%s: use %s", release, enabler_name(os));
}

/* User-supplied files from the Universal TBXI patchset. 7.1 needs the
 * additional Process Manager resources, absent in the 7.5 enabler. */
static int enabler(struct extra *e, const char *path, unsigned os, char *why, size_t len)
{
	const char *needed = enabler_name(os);
	char release[32];
	release_name(os, release, sizeof release);
	if (!path || !path[0])
		return fail(why, len, "%s needs an enabler. Choose %s or use --enabler.", release, needed);
	FILE *f = fopen(path, "rb");
	if (!f)
		return fail(why, len, "Can't open the System Enabler: %s", path);
	long size = fseek(f, 0, SEEK_END) ? -1 : ftell(f);
	rewind(f);
	if (size >= 128 && size <= MAX_FORK)
		e->bytes = malloc(size);
	bool ok = e->bytes && fread(e->bytes, 1, size, f) == (size_t)size;
	fclose(f);
	struct rsrc r;
	if (!ok || be32(e->bytes + 65) != ENABLER ||
	    !macbinary_forks(e->bytes, size, &e->data_len, &e->rsrc, &e->rsrc_len) || !e->rsrc_len ||
	    !resource(e->bytes + e->rsrc, e->rsrc_len, ENABLER, -16385, &r) ||
	    !resource(e->bytes + e->rsrc, e->rsrc_len, BOOT, 3, &r))
		return fail(why, len, "Can't read the MacBinary enabler for %s. Choose %s.", release, needed);
	if (os < 0x800 && resource(e->bytes + e->rsrc, e->rsrc_len, SCOD, -16479, &r) != (os < 0x750))
		return fail(why, len, "This enabler doesn't match %s. Choose %s.", release, needed);
	e->name = os < 0x0800 ? "System Enabler 356" : "iMac Enabler";
	return 0;
}

/* On the minimal 7.5.3 floppies ('msys'), boot 3 checks the startup
 * VCB's driver refnum for Apple's .Sony (-5). Blue's PCI driver gets a
 * dynamic refnum. Check vcbDrvNum for the first Blue drive instead, only
 * in the temporary enabler and only for the known instruction sequence. */
static int floppy_753(struct extra *e, const struct hfsread_volume *v, const struct hfsread_file *sys,
		      char *why, size_t len)
{
	uint8_t *fork = read_fork(v, &sys->rsrc);
	struct rsrc r;
	if (!fork)
		return fail(why, len, "Can't read the floppy's System file.");
	if (!resource(fork, sys->rsrc.size, 0x6D737973, -16385, &r)) {
		free(fork);
		return 0;
	}
	/* Disk Tools 1's System supports only 68K Macs. Disk Tools 2 and
	 * Install Disk 1 include the Power Macintosh 6100 (Gestalt 75). */
	bool ppc = false;
	if (resource(fork, sys->rsrc.size, ENABLER, -16385, &r) && r.len >= 8 && be16(r.data) == 2 &&
	    be16(r.data + 6) <= (r.len - 8) / 2)
		for (unsigned i = 0; i < be16(r.data + 6); i++)
			ppc |= be16(r.data + 8 + 2 * i) == 75;
	free(fork);
	if (!ppc)
		return fail(why, len, "This minimal System lacks Power Mac support. Use System 7.5.3 Disk Tools 2 or Install Disk 1.");
	if (!e->bytes || !resource(e->bytes + e->rsrc, e->rsrc_len, BOOT, 3, &r) || r.len != 31158 ||
	    be32(r.data + 7674) != 0x20780358 || be32(r.data + 7678) != 0x0C68FFFB ||
	    be32(r.data + 7682) != 0x004A670C || be32(r.data + 7686) != 0x4A826708 || be32(r.data + 7690) != 0x3A3CBE87)
		return fail(why, len, "This floppy needs the patched 7.5/7.6 System Enabler 356 with the supported boot resource.");
	uint8_t *cmp = e->bytes + (r.data - e->bytes) + 7678;
	put_be16(cmp + 2, DISK_FIRST_DRIVE);
	put_be16(cmp + 4, 72); /* vcbDrvNum */
	/* Blue already provides the CD driver. The one on Disk Tools 2
	 * takes an illegal instruction during extension loading. */
	struct hfsread_file cd;
	if (e->extensions && hfsread_lookup(v, e->extensions, "Apple CD-ROM", &cd) == 1 && !cd.folder &&
	    !memcmp(cd.finder, "INITpsap", 8) && cd.rsrc.size == 30395 && !cd.data.size)
		e->floppy_cd = cd.id;
	return 0;
}

/* Preserve names, IDs (including aliases' targets), both forks and Finder
 * information. The catalog is grouped by parent ID; hfs_build wants parents
 * before children, even if a folder was moved after it was created. */
struct item {
	struct hfs_entry entry;
	uint32_t parent;
	struct hfsread_fork data, rsrc;
};

struct catalog {
	struct item *items;
	unsigned count, cap;
};

static int collect(void *ctx, const struct hfsread_file *f)
{
	struct catalog *c = ctx;
	if (c->count == c->cap) {
		if (c->cap >= 131072)
			return -1;
		unsigned cap = c->cap ? 2 * c->cap : 256;
		struct item *items = realloc(c->items, cap * sizeof *items);
		if (!items)
			return -1;
		c->items = items;
		c->cap = cap;
	}
	if (!f->id || f->data.size > HFS_MAX_FORK || f->rsrc.size > HFS_MAX_FORK ||
	    (c->count && f->parent < c->items[c->count - 1].parent))
		return -1;
	struct item *x = &c->items[c->count++];
	*x = (struct item){ .parent = f->parent, .data = f->data, .rsrc = f->rsrc };
	struct hfs_entry *e = &x->entry;
	memcpy(e->name, f->mac_name, sizeof e->name);
	memcpy(e->finder, f->finder, sizeof e->finder);
	e->id = f->id;
	e->folder = f->folder;
	e->created = f->created;
	e->modified = f->modified;
	e->data_len = (uint32_t)f->data.size;
	e->rsrc_len = (uint32_t)f->rsrc.size;
	return 0;
}

/* Date & Time from the retail 8.1 installer causes a type 10 error in
 * Finder with the patched 1.7.1 ROM. The boot CD doesn't have this item. */
static uint32_t date_time_81(const struct hfsread_volume *v)
{
	struct hfsread_file panels, file;
	if (hfsread_lookup(v, v->blessed, "Control Panels", &panels) == 1 && panels.folder &&
	    hfsread_lookup(v, panels.id, "Date & Time", &file) == 1 && !file.folder &&
	    !memcmp(file.finder, "APPCtim2", 8) && file.rsrc.size == 79168 && !file.data.size)
		return file.id;
	return 0;
}

/* Keep incompatible items outside the folders scanned for INITs, on the
 * prepared copy only. Never move an unrelated copy elsewhere. Go by
 * the version: names and sizes depend on the language. */
static bool incompatible(const struct hfsread_volume *v, const struct item *x, const struct extra *extra)
{
	static const struct {
		char finder[9];
		bool panel;
		unsigned version;
	} items[] = {
		{ "cdevmous", true, 0x753 },   /* Mouse 7.5.3 */
		{ "cdevtime", true, 0x750 },   /* Date & Time 7.5 */
		{ "INITascr", false, 0x101 },  /* AppleScript 1.1 */
	};
	const struct hfs_entry *e = &x->entry;
	if ((extra->date_time && extra->date_time == e->id) || (extra->floppy_cd && extra->floppy_cd == e->id))
		return true;
	if (extra->os != 0x753 || !extra->bytes || e->folder)
		return false;
	for (unsigned i = 0; i < sizeof items / sizeof *items; i++) {
		uint32_t folder = items[i].panel ? extra->panels : extra->extensions;
		if (!folder || x->parent != folder || memcmp(e->finder, items[i].finder, 8))
			continue;
		uint8_t *fork = read_fork(v, &x->rsrc);
		bool match = fork && version(fork, x->rsrc.size, 1) == items[i].version;
		free(fork);
		return match;
	}
	return false;
}

static int arrange(const struct hfsread_volume *v, struct catalog *c, struct hfs_entry *entries,
		   unsigned *order, const struct extra *extra, unsigned *count)
{
	if (!c->count || c->items[0].entry.id != 2)
		return -1;
	entries[0] = c->items[0].entry;
	unsigned n = 1, system = UINT32_MAX, disabled = 0;
	for (unsigned i = 0; i < n; i++) {
		if (!entries[i].folder || !entries[i].id)
			continue;
		uint32_t id = entries[i].id;
		if (id == v->blessed)
			system = i;
		unsigned lo = 1, hi = c->count;
		while (lo < hi) {
			unsigned mid = lo + (hi - lo) / 2;
			if (c->items[mid].parent < id)
				lo = mid + 1;
			else
				hi = mid;
		}
		for (unsigned j = lo; j < c->count && c->items[j].parent == id; j++) {
			if (n >= c->count + (disabled != 0))
				return -1;
			unsigned parent = i;
			if (entries[i].parent == system && incompatible(v, &c->items[j], extra)) {
				if (!disabled) {
					disabled = n++;
					struct hfs_entry *folder = &entries[disabled];
					folder->folder = true;
					folder->parent = system;
					folder->created = folder->modified = entries[0].created;
					memcpy(folder->name, "\020Disabled by Blue", 17);
				}
				parent = disabled;
			}
			order[n] = j;
			entries[n] = c->items[j].entry;
			if (extra->audio && entries[n].id == extra->system_id)
				entries[n].rsrc_len = extra->audio_len;
			entries[n++].parent = parent;
		}
	}
	if (n != c->count + (disabled != 0) || system == UINT32_MAX)
		return -1;
	if (disabled)
		printf("old world: moved incompatible startup items to Disabled by Blue on the copy\n");
	if (extra->bytes) {
		struct hfs_entry *e = &entries[n++];
		e->name[0] = (uint8_t)strlen(extra->name);
		memcpy(e->name + 1, extra->name, e->name[0]);
		e->parent = system;
		memcpy(e->finder, extra->bytes + 65, 8);
		e->created = be32(extra->bytes + 91);
		e->modified = be32(extra->bytes + 95);
		e->data_len = extra->data_len;
		e->rsrc_len = extra->rsrc_len;
	}
	if (extra->sound7_len) {
		unsigned parent = 0;
		while (parent < n && entries[parent].id != extra->extensions)
			parent++;
		if (parent == n || !entries[parent].folder)
			return -1;
		struct hfs_entry *e = &entries[n];
		order[n++] = UINT32_MAX;
		e->name[0] = sizeof SOUND7_NAME - 1;
		memcpy(e->name + 1, SOUND7_NAME, e->name[0]);
		e->parent = parent;
		memcpy(e->finder, "thngBlue", 8);
		e->created = e->modified = entries[0].created;
		e->rsrc_len = extra->sound7_len;
	}
	*count = n;
	return 0;
}

static int write_fork(int fd, uint64_t at, const struct hfsread_volume *v, const struct hfsread_fork *fork,
		      const uint8_t *bytes, uint32_t len, uint8_t *buf)
{
	for (uint32_t pos = 0; pos < len;) {
		size_t n = len - pos > 65536 ? 65536 : len - pos;
		if (!bytes && hfsread_read(v, fork, pos, buf, n))
			return -1;
		if (pwrite(fd, bytes ? bytes + pos : buf, n, (off_t)(at + pos)) != (ssize_t)n)
			return -1;
		pos += (uint32_t)n;
	}
	return 0;
}

/* Build a private boot volume, without mounting or writing the input. */
static int build(int fd, struct hfsread_volume *v, uint64_t size, const struct extra *extra,
		 uint32_t finder, const uint8_t *patch, bool installer)
{
	struct catalog c = { 0 };
	struct hfs_layout layout = { 0 };
	struct hfs_entry *e = NULL;
	unsigned *order = NULL;
	uint8_t *buf = malloc(65536);
	int rc = -1;
	if (!buf || hfsread_walk(v, collect, &c))
		goto done;
	unsigned n;
	e = calloc(c.count + 3, sizeof *e);  /* disabled items folder, enabler, Blue Audio */
	order = calloc(c.count + 3, sizeof *order);
	if (!e || !order || arrange(v, &c, e, order, extra, &n) ||
	    (hfs_build(&layout, e, n, size, 0, e[0].created) &&
	     hfs_build(&layout, e, n, 0, 4u << 20, e[0].created)))
		goto done;
	if (v->read(v->ctx, layout.meta, 1024, 0) || v->read(v->ctx, layout.mdb + 92, 32, 1024 + 92))
		goto done;
	memcpy(layout.meta + 1024, layout.mdb, 512);
	if (ftruncate(fd, (off_t)layout.size) || pwrite(fd, layout.meta, layout.meta_len, 0) != (ssize_t)layout.meta_len ||
	    pwrite(fd, layout.mdb, 512, (off_t)layout.size - 1024) != 512)
		goto done;
	for (unsigned k = 1; k < n; k++) {
		if (e[k].folder)
			continue;
		if (order[k] == UINT32_MAX) {
			uint64_t at = layout.first_block + (uint64_t)layout.block_size * e[k].rsrc_start;
			if (write_fork(fd, at, v, NULL, extra->sound7, extra->sound7_len, buf))
				goto done;
			continue;
		}
		const struct item *item = &c.items[order[k]];
		const uint8_t *data = !order[k] ? extra->bytes + 128 : NULL;
		const uint8_t *rsrc = !order[k] ? extra->bytes + extra->rsrc : e[k].id == finder ? patch : NULL;
		if (extra->audio && item->entry.id == extra->system_id)
			rsrc = extra->audio;
		uint8_t *script = NULL;
		if (installer && !memcmp(e[k].finder, "kajrkajr", 8)) {
			script = read_fork(v, &item->rsrc);
			if (script && installer_fix(script, e[k].rsrc_len)) {
				printf("old world: 7.5.3 Easy Install for a NuBus Power Mac\n");
				rsrc = script;
			}
		}
		uint64_t bs = layout.block_size;
		int error = write_fork(fd, layout.first_block + bs * e[k].data_start, v, &item->data, data, e[k].data_len, buf) ||
			    write_fork(fd, layout.first_block + bs * e[k].rsrc_start, v, &item->rsrc, rsrc, e[k].rsrc_len, buf);
		free(script);
		if (error)
			goto done;
	}
	rc = 0;
done:
	hfs_layout_free(&layout);
	free(buf);
	free(order);
	free(e);
	free(c.items);
	return rc;
}

/* A CD's view is anonymous. For a writable installation keep the prepared
 * volume as a separate, ordinary HFS image so changes survive a cold boot.
 * Never replace a file. The last sector (reserved by HFS) identifies the
 * source, so an unrelated file at that name can't silently become a drive. */
static int prepare(struct disk *out, struct mem *mem, const char *path, bool writable,
		   struct hfsread_volume *v, uint64_t size, const struct extra *extra,
		   uint32_t finder, const uint8_t *patch, bool installer, char *why, size_t len)
{
	char dest[sizeof out->media_path], tmp[sizeof dest + 16];
	int fd = -1;
	if (writable) {
		if ((size_t)snprintf(dest, sizeof dest, "%s.old-world.img", path) >= sizeof dest)
			return fail(why, len, "The path for the prepared disk is too long.");
		uint8_t tag[64] = "Blue Old World HFS 1", actual[sizeof tag];
		if (v->read(v->ctx, tag + 24, 40, 1024))
			return fail(why, len, "Can't read the original disk's volume header.");
		fd = open(dest, O_RDWR | O_NOFOLLOW | O_NONBLOCK);
		if (fd >= 0) {
			struct stat st;
			if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size < 1536 ||
			    pread(fd, actual, sizeof actual, st.st_size - 512) != sizeof actual || memcmp(tag, actual, sizeof tag)) {
				close(fd);
				return fail(why, len, "The prepared disk doesn't match. Attach the desired image directly: %s", dest);
			}
		} else {
			if (errno != ENOENT)
				return fail(why, len, "Can't open %s: %s", dest, strerror(errno));
#ifdef __HAIKU__
			/* BFS has no hard links. Claim the final name exclusively and
			 * write the identifying tag last, so an interrupted build is
			 * rejected on the next open. */
			snprintf(tmp, sizeof tmp, "%s", dest);
			fd = open(tmp, O_RDWR | O_CREAT | O_EXCL, 0600);
#else
			snprintf(tmp, sizeof tmp, "%s.XXXXXX", dest);
			fd = mkstemp(tmp);
#endif
			if (fd < 0)
				return fail(why, len, "Can't create the prepared disk: %s", strerror(errno));
			bool failed = build(fd, v, size, extra, finder, patch, false) ||
				      pwrite(fd, tag, sizeof tag, lseek(fd, 0, SEEK_END) - 512) != sizeof tag || fsync(fd);
#ifndef __HAIKU__
			failed = failed || link(tmp, dest);
			unlink(tmp);
#endif
			if (failed) {
#ifdef __HAIKU__
				struct stat made, current;
				if (!fstat(fd, &made) && !lstat(tmp, &current) && made.st_dev == current.st_dev &&
				    made.st_ino == current.st_ino)
					unlink(tmp);
#endif
				close(fd);
				return fail(why, len, "Can't create %s. Check free space and permissions.", dest);
			}
		}
	} else {
		FILE *file = tmpfile();
		if (file) {
			if (!build(fileno(file), v, size, extra, finder, patch, installer))
				fd = dup(fileno(file));
			fclose(file);
		}
		if (fd < 0)
			return fail(why, len, "Couldn't prepare a temporary HFS startup volume. Check the image and free space.");
	}
	off_t bytes = lseek(fd, 0, SEEK_END);
	if (bytes < 1536) {
		close(fd);
		return fail(why, len, "Can't read the prepared volume.");
	}
	memset(out, 0, sizeof *out);
	out->mem = mem;
	out->fd = fd;
	out->read_only = !writable;
	out->partitions = 1;
	out->part[0].size = out->size = (uint64_t)bytes;
	snprintf(out->media_path, sizeof out->media_path, "%s", writable ? dest : path);
	out->path = out->media_path;
	return 0;
}

bool oldworld_cursor(const struct nk_boot_options *opt, const struct oldworld_startup *start, bool modem)
{
	if (!opt->old_world)
		return true;
	if (opt->boot_floppy || opt->cdrom[start->drive])
		return false;
	/* 7.1.2 can bus-error during startup with the larger display driver
	 * when the modem is absent. Keep the software cursor in that case. */
	return (start->version == 0x712 && modem) || start->version == 0x753 || start->version == 0x810;
}

bool oldworld_floppy(struct nk_boot_options *opt, bool share, char *why, size_t len)
{
	if (!opt->boot_floppy)
		return true;
	if (!opt->old_world)
		snprintf(why, len, "Floppy startup needs Old World Mode (--old-world), a patched New World ROM and a matching enabler.");
	else if (!opt->floppies || !opt->floppy[0] || !*opt->floppy[0])
		snprintf(why, len, "Add a bootable System 7 floppy image (--floppy IMAGE) first.");
	else if (opt->disks + share >= NK_MAX_DISKS)
		snprintf(why, len, "Floppy startup needs a free disk drive. Remove a disk, CD drive or shared folder.");
	else {
		/* This ROM's Start Manager tries the first working disk. */
		for (unsigned i = opt->disks; i; i--) {
			opt->disk[i] = opt->disk[i - 1];
			opt->cdrom[i] = opt->cdrom[i - 1];
		}
		opt->disks++;
		opt->disk[0] = opt->floppy[0];
		opt->cdrom[0] = false;
		/* Everything after the startup image is the normal eject queue. */
		opt->floppy_drive = true;
		opt->floppies--;
		memmove(opt->floppy, opt->floppy + 1, opt->floppies * sizeof opt->floppy[0]);
		opt->floppy[opt->floppies] = NULL;
		return true;
	}
	return false;
}

static int startup(const struct nk_boot_options *opt, struct oldworld_startup *start, unsigned k,
		   struct disk *src, struct disk *out, struct mem *mem, char *why, size_t len)
{
	struct disk_reader reader = { src, 0 };
	struct hfsread_volume v;
	struct hfsread_file sys, finder, existing;
	uint64_t size = src->part[0].size;
	if (!boot_system(&reader, &v, &sys))
		return 0;
	if (src->partitions != 1)
		return fail(why, len, "Old World Mode needs a single HFS startup volume.");
	unsigned os = system_release(&v, &sys);
	if (src->floppy && (v.plus || !early_system(os) || os >= 0x800))
		return fail(why, len, "Floppy startup needs a Power Mac System 7.1, 7.5 or 7.6 HFS System Folder.");
	if (!os)
		return fail(why, len, "Can't read the System file on drive %u.", k + 1);
	if (!early_system(os))
		return fail(why, len, "Old World Mode needs System 7.1, 7.5, 7.6, 8.0 or 8.1 on the startup drive.");
	if (hfsread_find(&v, v.blessed, FINDER, &finder) != 1)
		return fail(why, len, "Can't find Finder in the System Folder on drive %u.", k + 1);
	*start = (struct oldworld_startup){ .drive = k, .version = os };
	if (!opt->rom_file || !*opt->rom_file)
		return fail(why, len, "Old World Mode needs a startup ROM.");
	bool enabled = os < 0x800 ? hfsread_lookup(&v, v.blessed, "System Enabler 356", &existing) == 1 &&
				     existing.type == ENABLER :
		       hfsread_find(&v, v.blessed, TBXI, &existing) == 1 ||
		       (hfsread_lookup(&v, v.blessed, "iMac Enabler", &existing) == 1 && existing.type == ENABLER);
	struct extra extra = { .os = os };
	uint8_t *patch = NULL;
	int rc = -1;
	/* Retail Mac OS 8.1 boots with the patched ROM on its own. Still
	 * honour an explicit enabler for media that needs one. */
	bool need_enabler = os != 0x810 || (opt->enabler && *opt->enabler);
	if (!enabled && need_enabler && enabler(&extra, opt->enabler, os, why, len))
		goto done;
	struct hfsread_file ext, disabled, item;
	if (os < 0x800 && !v.plus && oldworld_folder(&v, OLDWORLD_EXTENSIONS, &ext))
		extra.extensions = ext.id;
	if (os == 0x753 && !v.plus && oldworld_folder(&v, OLDWORLD_CONTROL_PANELS, &item))
		extra.panels = item.id;
	if (src->floppy && os == 0x753 && floppy_753(&extra, &v, &sys, why, len))
		goto done;
	if (os == 0x810 && !v.plus && !enabled && !extra.bytes)
		extra.date_time = date_time_81(&v);
	/* Keep the retail installer CD on its own CD driver. */
	if (os == 0x810 && !opt->cdrom[k] && !v.plus && !enabled && !extra.bytes) {
		uint8_t *fork = read_fork(&v, &sys.rsrc);
		struct rsrc table;
		/* A prepared disk can also be attached directly. It still needs
		 * the interrupt stack space, but mustn't be prepared again. */
		if (fork && resource(fork, sys.rsrc.size, 0x6774626C, 37, &table) &&
		    (table.len == 296 || table.len == 312) && (!mem || audio_stack(mem))) {
			extra.system_id = sys.id;
			extra.audio = audio_81(fork, sys.rsrc.size, &extra.audio_len);
		}
		free(fork);
	}
	if (os == 0x712) {
		patch = read_fork(&v, &finder.rsrc);
		if (!patch) {
			fail(why, len, "Can't read the Finder's resources.");
			goto done;
		}
		if (!finder_fix(patch, finder.rsrc.size)) {
			free(patch);
			patch = NULL;
		}
	}
	/* Add the output component to the private HFS copy, including when
	 * starting from an older prepared disk. Respect a disabled component
	 * and never replace a same-named file. */
	if (sound7_supported(os) && !opt->cdrom[k] && !src->floppy && extra.extensions &&
	    !hfsread_lookup(&v, extra.extensions, SOUND7_NAME, &item) &&
	    (!oldworld_folder(&v, OLDWORLD_EXTENSIONS_OFF, &disabled) ||
	     !hfsread_lookup(&v, disabled.id, SOUND7_NAME, &item)))
		extra.sound7_len = (uint32_t)sound7_fork(extra.sound7, sizeof extra.sound7);
	bool installer = opt->cdrom[k] && os == 0x753;
	bool change = src->floppy || patch || extra.bytes || installer || extra.date_time || extra.audio || extra.sound7_len;
	if (change && v.plus) {
		fail(why, len, "Use an HFS (Mac OS Standard) disk for Old World compatibility files.");
		goto done;
	}
	const char *path = opt->disk[k];
	bool writable = !src->floppy && !opt->cdrom[k] && !src->packed && !access(path, W_OK);
	if (out) {
		/* Room for the enabler and for Finder to create its desktop files.
		 * Only the anonymous copy is writable, even for locked media. */
		if (src->floppy)
			size = 8u << 20;
		if (change) {
			if (prepare(out, mem, path, writable, &v, size, &extra, finder.id, patch, installer, why, len))
				goto done;
			if (src->floppy)
				out->read_only = false;
		} else if (disk_open(out, mem, path, !writable, opt->cdrom[k])) {
			fail(why, len, "Couldn't open the startup image: %s", path);
			goto done;
		}
	}
	char release[32];
	release_name(os, release, sizeof release);
	snprintf(why, len, "%s on drive %u%s.", release, k + 1,
		 src->floppy ? "; temporary copy of the first floppy, discarded on restart or quit" :
		 change && writable ? "; changes go to the .old-world.img copy beside the original" :
		 change ? "; Blue prepares a temporary read-only startup disk" : "");
	rc = 1;
done:
	free(extra.bytes);
	free(extra.audio);
	free(patch);
	return rc;
}

int oldworld_start(const struct nk_boot_options *opt, struct oldworld_startup *start, struct disk *out,
		   struct mem *mem, char *why, size_t len)
{
	*start = (struct oldworld_startup){ 0 };
	for (unsigned k = 0; k < opt->disks; k++) {
		if (!opt->disk[k])
			continue;
		struct disk src;
		if (opt->boot_floppy) {
			if (disk_floppy_source(&src, opt->disk[k], why, len))
				return -1;
		} else if (disk_open(&src, NULL, opt->disk[k], true, opt->cdrom[k]))
			return fail(why, len, "Can't read drive %u.", k + 1);
		int rc = startup(opt, start, k, &src, out ? &out[k] : NULL, mem, why, len);
		disk_close(&src);
		if (!rc && opt->boot_floppy)
			return fail(why, len, "The first floppy isn't bootable. It needs HFS boot blocks and a blessed "
				    "System Folder with System and Finder.");
		if (rc)
			return rc;
	}
	return fail(why, len, "Old World Mode needs a bootable HFS disk or CD with a System Folder.");
}
