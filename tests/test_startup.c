/*
 * The startup disk: Open Firmware's variables in NVRAM (the "common"
 * partition, made when NVRAM is blank, boot-device as Mac OS 9 writes it),
 * paths to Blue's disks, and which drive's ROM file is started: the one
 * boot-device names, else the first (with a real ROM file, if there's one:
 * $BLUE_TEST_ROM or ./MOS.rom); without one, a Pippin disc among them.
 */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../src/be.h"
#include "../src/hfs.h"
#include "../src/machinecfg.h"
#include "../src/ofnvram.h"
#include "../src/oldworld.h"
#include "../src/rsrc.h"
#include "../src/startup.h"
#include "test.h"

#define NVRAM_BYTES 8192u
#define TBXI 0x74627869u

static void test_variables(void)
{
	static uint8_t nv[NVRAM_BYTES];
	size_t data, len;
	char value[OFNVRAM_VALUE_MAX];

	memset(nv, 0, sizeof nv);
	CHECK(!ofnvram_common(nv, sizeof nv, &data, &len));
	CHECK(!ofnvram_get(nv, sizeof nv, "boot-device", value, sizeof value));
	CHECK(ofnvram_format(nv, sizeof nv));
	CHECK(ofnvram_common(nv, sizeof nv, &data, &len));
	CHECK(data == 16 && len == OFNVRAM_COMMON_SIZE - 16);
	CHECK(nv[0] == 0x70 && nv[1] == 0x7C && nv[2] == 0x00 && nv[3] == 0x80);  /* (as Mac OS 9.1 checks it) */
	CHECK(!memcmp(nv + 4, "common\0\0\0\0\0\0", 12));
	CHECK(!ofnvram_format(nv, sizeof nv));                  /* (there is one) */
	CHECK(!ofnvram_get(nv, sizeof nv, "boot-device", value, sizeof value));

	/* as Mac OS 9.1's ROM writes a variable in an empty partition: after an empty string */
	static const char written[] = "\0boot-device=/pci@80000000/blue,disk@3@3:8,\\\\:tbxi\0auto-boot?=true";
	memcpy(nv + data, written, sizeof written);
	CHECK(ofnvram_get(nv, sizeof nv, "boot-device", value, sizeof value));
	CHECK(strcmp(value, "/pci@80000000/blue,disk@3@3:8,\\\\:tbxi") == 0);
	CHECK(ofnvram_get(nv, sizeof nv, "auto-boot?", value, sizeof value) && strcmp(value, "true") == 0);
	CHECK(!ofnvram_get(nv, sizeof nv, "boot", value, sizeof value));
	CHECK(ofnvram_get(nv, sizeof nv, "boot-device", value, 8) && strcmp(value, "/pci@80") == 0);
	/* (what follows the end, an empty string after some, isn't read) */
	static const char ended[] = "boot-file=\0\0boot-device=stale";
	memset(nv + data, 0, len);
	memcpy(nv + data, ended, sizeof ended);
	CHECK(ofnvram_get(nv, sizeof nv, "boot-file", value, sizeof value) && value[0] == '\0');
	CHECK(!ofnvram_get(nv, sizeof nv, "boot-device", value, sizeof value));

	/* a broken header: no partition (and none made over what's there) */
	nv[1] ^= 1;
	CHECK(!ofnvram_common(nv, sizeof nv, &data, &len));
	CHECK(!ofnvram_format(nv, sizeof nv));
	/* "common" after another partition; one that runs past the end */
	memset(nv, 0, sizeof nv);
	nv[0] = 0xA0;
	nv[3] = 0x20;                                           /* (512 bytes) */
	memcpy(nv + 4, "APL,MacOS75", 11);
	unsigned sum = 0xA0 + 0x20 + 'A' + 'P' + 'L' + ',' + 'M' + 'a' + 'c' + 'O' + 'S' + '7' + '5';
	while (sum > 0xFF)
		sum = (sum & 0xFF) + (sum >> 8);
	nv[1] = (uint8_t)sum;
	CHECK(!ofnvram_common(nv, sizeof nv, &data, &len));
	CHECK(!ofnvram_format(nv, sizeof nv));                  /* (not blank) */
	uint8_t blank[NVRAM_BYTES] = { 0 };
	CHECK(ofnvram_format(blank, sizeof blank));
	memcpy(nv + 512, blank, 16);
	CHECK(ofnvram_common(nv, sizeof nv, &data, &len) && data == 512 + 16);
	CHECK(!ofnvram_common(nv, 1024, &data, &len));          /* (past the end) */
	CHECK(!ofnvram_format(blank, 1024));
}

static void test_paths(void)
{
	unsigned dev, entry;
	CHECK(ofnvram_disk_path("/pci@80000000/blue,disk@3@3:8,\\\\:tbxi", &dev, &entry) && dev == 3 && entry == 8);
	CHECK(ofnvram_disk_path("/pci@80000000/blue,disk@2@2:,\\\\:tbxi", &dev, &entry) && dev == 2 && entry == 0);
	CHECK(ofnvram_disk_path("/pci/blue,disk@4:12,\\\\:tbxi", &dev, &entry) && dev == 4 && entry == 12);
	CHECK(ofnvram_disk_path("/pci/blue,disk@a/@a:3", &dev, &entry) && dev == 10 && entry == 3);
	CHECK(ofnvram_disk_path("/pci/blue,disk@5", &dev, &entry) && dev == 5 && entry == 0);
	CHECK(!ofnvram_disk_path("hd:,\\\\:tbxi", &dev, &entry));
	CHECK(!ofnvram_disk_path("enet:bootp", &dev, &entry));
	CHECK(!ofnvram_disk_path("/pci/blue,floppy@7:,\\\\:tbxi", &dev, &entry));
	CHECK(!ofnvram_disk_path("/pci/blue,disk@:3", &dev, &entry));
	CHECK(!ofnvram_disk_path("/pci/blue,disk@3x:3", &dev, &entry));
	CHECK(!ofnvram_disk_path("/pci/blue,disk@3:3x", &dev, &entry));
	CHECK(!ofnvram_disk_path("/pci/blue,disk@40:3", &dev, &entry));

	/* boot-device, as a drive's index: PCI device 2 is the first drive */
	static uint8_t nv[NVRAM_BYTES];
	size_t data, len;
	unsigned drive;
	memset(nv, 0, sizeof nv);
	CHECK(!startup_choice(nv, sizeof nv, &drive, &entry));
	ofnvram_format(nv, sizeof nv);
	CHECK(ofnvram_common(nv, sizeof nv, &data, &len));
	strcpy((char *)nv + data + 1, "boot-device=/pci@80000000/blue,disk@3@3:8,\\\\:tbxi");
	CHECK(startup_choice(nv, sizeof nv, &drive, &entry) && drive == 1 && entry == 8);
	static const unsigned devices[] = { 2, 3, 4, 5, 8, 9, 10, 11 };
	for (unsigned k = 0; k < 8; k++) {
		snprintf((char *)nv + data + 1, len - 1, "boot-device=/pci/blue,disk@%x:3", devices[k]);
		CHECK(startup_choice(nv, sizeof nv, &drive, &entry) && drive == k && entry == 3);
	}
	for (unsigned dev = 6; dev <= 7; dev++) {
		snprintf((char *)nv + data + 1, len - 1, "boot-device=/pci/blue,disk@%x:3", dev);
		CHECK(!startup_choice(nv, sizeof nv, &drive, &entry));
	}
	strcpy((char *)nv + data + 1, "boot-device=/pci/blue,disk@1:8");
	CHECK(!startup_choice(nv, sizeof nv, &drive, &entry));
	strcpy((char *)nv + data + 1, "boot-device=hd:,\\\\:tbxi");
	CHECK(!startup_choice(nv, sizeof nv, &drive, &entry));
}

static int temp_file(char *path, size_t len)
{
	const char *dir = getenv("TMPDIR");
	snprintf(path, len, "%s/blue-test-XXXXXX", dir ? dir : "/tmp");
	return mkstemp(path);
}

/* A volume "name" whose root folder is blessed and holds a Mac OS ROM file (`rom`), or nothing */
static void make_disk(const char *path, const char *name, const uint8_t *rom, uint32_t rom_len)
{
	int fd = open(path, O_RDWR);
	CHECK(fd >= 0);
	if (fd < 0)
		return;
	struct hfs_file f = { "Mac OS ROM", TBXI, 0x63687270u, 0, 0, 0, rom, NULL, rom_len, 0 };      /* ('chrp') */
	CHECK(ftruncate(fd, 8u << 20) == 0);
	CHECK_EQ(hfs_format(fd, 8u << 20, name, 0, &f, rom ? 1 : 0), 0);
	uint8_t blessed[4];
	put_be32(blessed, 2);                   /* (the root) */
	CHECK(pwrite(fd, blessed, 4, 1024 + 92) == 4);
	close(fd);
}

/* Which drive's ROM file starts: boot-device's, else the first's (with a real ROM file only) */
static void test_startup_rom(void)
{
	const char *rom_path = getenv("BLUE_TEST_ROM") ? getenv("BLUE_TEST_ROM") : "MOS.rom";
	FILE *f = fopen(rom_path, "rb");
	if (!f)
		return;
	static uint8_t rom[4u << 20];
	size_t rom_len = fread(rom, 1, sizeof rom, f);
	fclose(f);

	char a[256], b[256], c[256], note[512];
	int fa = temp_file(a, sizeof a), fb = temp_file(b, sizeof b), fc = temp_file(c, sizeof c);
	CHECK(fa >= 0 && fb >= 0 && fc >= 0);
	if (fa < 0 || fb < 0 || fc < 0)
		return;
	close(fa);
	close(fb);
	close(fc);
	make_disk(a, "First", rom, (uint32_t)rom_len);
	make_disk(b, "Empty", NULL, 0);
	make_disk(c, "Third", rom, (uint32_t)rom_len);
	const char *paths[4] = { a, NULL, b, c };
	struct rom r;
	struct startup s;

	/* no choice: the first */
	CHECK_EQ(startup_rom(paths, 4, NULL, 0, &r, &s, note, sizeof note), 0);
	CHECK(s.drive == 0 && s.part == 0 && !s.chosen && !note[0]);
	CHECK(strstr(s.from, "\"First:Mac OS ROM\" from ") != NULL);
	rom_free(&r);

	/* boot-device names the fourth drive (PCI device 5) */
	static uint8_t nv[NVRAM_BYTES];
	size_t data, len;
	memset(nv, 0, sizeof nv);
	ofnvram_format(nv, sizeof nv);
	ofnvram_common(nv, sizeof nv, &data, &len);
	strcpy((char *)nv + data + 1, "boot-device=/pci@80000000/blue,disk@5@5:,\\\\:tbxi");
	CHECK_EQ(startup_rom(paths, 4, nv, sizeof nv, &r, &s, note, sizeof note), 0);
	CHECK(s.drive == 3 && s.chosen && !note[0]);
	CHECK(strstr(s.from, "\"Third:Mac OS ROM\"") != NULL);
	rom_free(&r);

	/* ... or one without a ROM file, an empty drive, one that isn't there, a partition there isn't: the first */
	static const char *const others[] = { "disk@4@4:,", "disk@3@3:,", "disk@b@b:,", "disk@5@5:3," };
	static const char *const why[] = { "no System Folder with a Mac OS ROM file", "drive 1, which isn't there",
					   "drive 7, which isn't there", "no System Folder with a Mac OS ROM file" };
	for (unsigned k = 0; k < 4; k++) {
		snprintf((char *)nv + data + 1, len - 1, "boot-device=/pci@80000000/blue,%s\\\\:tbxi", others[k]);
		CHECK_EQ(startup_rom(paths, 4, nv, sizeof nv, &r, &s, note, sizeof note), 0);
		CHECK(s.drive == 0 && !s.chosen);
		CHECK(strstr(note, why[k]) != NULL);
		rom_free(&r);
	}

	/* C held: only the CDs are looked at (the others NULL, as nk.c's restart gives them): the first with one */
	const char *cds[4] = { NULL, NULL, b, c };
	CHECK_EQ(startup_rom(cds, 4, NULL, 0, &r, &s, note, sizeof note), 0);
	CHECK(s.drive == 3 && !s.chosen && !note[0]);   /* (no boot-device: it isn't looked at) */
	CHECK(strstr(s.from, "\"Third:Mac OS ROM\"") != NULL);
	rom_free(&r);
	const char *no_cd[4] = { NULL, NULL, b, NULL };
	CHECK_EQ(startup_rom(no_cd, 4, NULL, 0, &r, &s, note, sizeof note), 1);

	/* nothing to start up from */
	const char *none[2] = { NULL, b };
	CHECK_EQ(startup_rom(none, 2, nv, sizeof nv, &r, &s, note, sizeof note), 1);
	unlink(a);
	unlink(b);
	unlink(c);
}

/* A volume "name" of `files`, its root folder blessed (as a System Folder) if `blessed` */
static void make_volume(const char *path, const char *name, const struct hfs_file *files, unsigned n, bool blessed)
{
	int fd = open(path, O_RDWR);
	CHECK(fd >= 0);
	if (fd < 0)
		return;
	CHECK(ftruncate(fd, 8u << 20) == 0);
	CHECK_EQ(hfs_format(fd, 8u << 20, name, 0, files, n), 0);
	uint8_t root[4];
	put_be32(root, 2);
	if (blessed)
		CHECK(pwrite(fd, root, 4, 1024 + 92) == 4);
	close(fd);
}

/*
 * A Pippin disc, by its PippinAuthenticationFile at the root or by its
 * System Folder's Pippin enabler ('gbly'), among disks without a Mac OS ROM
 * file; and a plain disk, which is neither a startup disk nor a Pippin's
 */
static void test_pippin_disc(void)
{
	static const uint8_t bytes[16] = { 1, 2, 3 };
	const struct hfs_file auth[] = {
		{ "Read Me", 0x54455854u, 0x74747874u, 0, 0, 0, bytes, NULL, sizeof bytes, 0 },      /* ('TEXT', 'ttxt') */
		{ "PippinAuthenticationFile", 0x50706E56u, 0x50706E41u, 0, 0, 0, bytes, NULL, sizeof bytes, 0 },
										/* ('PpnV', 'PpnA') */
	};
	const struct hfs_file system[] = {
		{ "Finder", 0x464E4452u, 0x4D414353u, 0, 0, 0, NULL, bytes, 0, sizeof bytes },     /* ('FNDR', 'MACS') */
		{ "Pippin", 0x67626C79u, 0x4D414353u, 0, 0, 0, NULL, bytes, 0, sizeof bytes },     /* ('gbly') */
		{ "System", 0x7A737973u, 0x4D414353u, 0, 0, 0, NULL, bytes, 0, sizeof bytes },     /* ('zsys') */
	};
	const struct hfs_file not_enabler[] = {
		{ "Pippin", 0x4150504Cu, 0x3F3F3F3Fu, 0, 0, 0, bytes, NULL, sizeof bytes, 0 },     /* ('APPL') */
		{ "System", 0x7A737973u, 0x4D414353u, 0, 0, 0, NULL, bytes, 0, sizeof bytes },
	};
	char plain[256], game[256], enabler[256], other[256], name[64] = "";
	int fds[4] = { temp_file(plain, sizeof plain), temp_file(game, sizeof game), temp_file(enabler, sizeof enabler),
		       temp_file(other, sizeof other) };
	for (unsigned k = 0; k < 4; k++) {
		CHECK(fds[k] >= 0);
		if (fds[k] < 0)
			return;
		close(fds[k]);
	}
	make_volume(plain, "Untitled", NULL, 0, false);
	make_volume(game, "Super Marathon", auth, 2, false);
	make_volume(enabler, "Pippin Disc", system, 3, true);
	make_volume(other, "Not a Pippin", not_enabler, 2, true);
	unsigned drive = 99;

	/* the plain disk: no startup disk, and no Pippin disc */
	const char *alone[1] = { plain };
	struct rom r;
	struct startup s;
	char note[256];
	CHECK_EQ(startup_rom(alone, 1, NULL, 0, &r, &s, note, sizeof note), 1);
	CHECK(!startup_pippin(alone, 1, &drive, name, sizeof name));

	/* the authentication file (after an empty drive and the plain disk) */
	const char *with_game[3] = { NULL, plain, game };
	CHECK_EQ(startup_rom(with_game, 3, NULL, 0, &r, &s, note, sizeof note), 1);
	CHECK(startup_pippin(with_game, 3, &drive, name, sizeof name));
	CHECK(drive == 2 && strcmp(name, "Super Marathon") == 0);

	/* the enabler in the blessed System Folder; a "Pippin" that isn't one isn't enough */
	const char *with_enabler[2] = { other, enabler };
	CHECK(startup_pippin(with_enabler, 2, &drive, name, sizeof name));
	CHECK(drive == 1 && strcmp(name, "Pippin Disc") == 0);
	CHECK(!startup_pippin(with_enabler, 1, &drive, name, sizeof name));

	/* (the name, in any case) */
	int fd = open(game, O_RDONLY);
	struct hfsread_volume v;
	struct hfsread_file f;
	CHECK(fd >= 0 && hfsread_open(&v, fd, 0, 8u << 20) == 0);
	CHECK(hfsread_lookup(&v, 2, "pippinauthenticationfile", &f) == 1 && !f.folder && f.type == 0x50706E56u);
	CHECK(hfsread_lookup(&v, 2, "PippinAuthentication", &f) == 0);
	if (fd >= 0)
		close(fd);
	unlink(plain);
	unlink(game);
	unlink(enabler);
	unlink(other);
}

/* No ROM is necessary to identify the early System Folder. A later
 * drive mustn't block a newer startup disk, unless explicitly selected. */
static void test_requires_old_world(void)
{
	char path[2][512], why[256];
	int fd[2] = { temp_file(path[0], sizeof path[0]), temp_file(path[1], sizeof path[1]) };
	CHECK(fd[0] >= 0 && fd[1] >= 0);
	if (fd[0] < 0 || fd[1] < 0)
		goto done;
	struct nk_boot_options opt = { .disks = 2, .disk = { path[0], path[1] }, .cdrom = { false, true } };
	struct startup selected = { .drive = 1, .chosen = true };
	uint8_t bytes[512], ver[2];
	struct rsrc resource = { 0x76657273, 1, ver, sizeof ver };
	struct hfs_file file = { .name = "System", .type = 0x7A737973, .rsrc = bytes };
	const uint16_t versions[] = { 0x0850, 0x0712, 0x0753, 0x0761, 0x0800, 0x0810 };
	for (unsigned i = 0; i < sizeof versions / sizeof versions[0]; i++) {
		unsigned k = i != 0;
		put_be16(ver, versions[i]);
		file.rsrc_len = (uint32_t)rsrc_build(&resource, 1, bytes, sizeof bytes);
		make_volume(path[k], "Startup", &file, 1, true);
		CHECK(pwrite(fd[k], "LK", 2, 0) == 2);
		if (!i)
			continue;
		CHECK(!oldworld_required(&opt, NULL, why, sizeof why));
		CHECK(oldworld_required(&opt, &selected, why, sizeof why));
		CHECK(strstr(why, "drive 2") && strstr(why, "Old World Mode"));
		opt.disk[0] = NULL;
		CHECK(oldworld_required(&opt, NULL, why, sizeof why));
		opt.old_world = true;
		CHECK(!oldworld_required(&opt, NULL, why, sizeof why));
		opt.old_world = false;
		opt.disk[0] = path[0];
	}
	static struct settings_machine m;
	settings_machine_init(&m);
	unsigned early = 0x810;
	m.drives = 8;
	strcpy(m.share, "Shared");
	CHECK(!machinecfg_check(&m, why, sizeof why, &early, NULL) && strstr(why, "shared folder"));
	m.share[0] = '\0';
	m.drives = 1;
	m.drive[0].cdrom = true;
	strcpy(m.drive[0].path, path[1]);
	early = 0x810;
	CHECK(!machinecfg_check(&m, why, sizeof why, &early, NULL) && strstr(why, "Mac OS 8.1") && strstr(why, "Mac & Startup"));
	CHECK(!early);
	strcpy(m.rom, "/missing/ROM");
	CHECK(!machinecfg_check(&m, why, sizeof why, &early, NULL) && strstr(why, "Old World Mode"));
	m.old_world = 1;
	CHECK(!machinecfg_check(&m, why, sizeof why, &early, NULL) && !strstr(why, "Old World Mode"));
	CHECK(!early && !oldworld_usb(true, early));
	CHECK(oldworld_usb(false, 0) && oldworld_usb(true, 0x810));
	CHECK(!oldworld_usb(true, 0x800) && !oldworld_usb(true, 0x753) && !oldworld_usb(true, 0x712));
done:
	for (unsigned k = 0; k < 2; k++)
		if (fd[k] >= 0) {
			close(fd[k]);
			unlink(path[k]);
		}
}

/* Minimal 7.5.3 System: a 68K machine list, then one with a Power Mac.
 * The artificial enabler contains just the fields the drive check needs. */
static void test_minimal_floppy(int fd, const struct nk_boot_options *base, const struct hfs_file *files)
{
	struct nk_boot_options opt = *base;
	struct oldworld_startup start;
	char path[640], why[512];
	snprintf(path, sizeof path, "%s.753", opt.enabler);
	opt.enabler = path;
	uint8_t vers[] = { 7, 0x53 }, models[10] = { 0, 2, 0, 0, 0, 0, 0, 1, 0, 5 };
	const struct rsrc resources[] = { { 0x76657273, 1, vers, 2 }, { 0x6D737973, -16385, vers, 0 },
					 { 0x67626C79, -16385, models, sizeof models } };
	static uint8_t boot[31158], bin[32768], system[512];
	const struct rsrc en[] = { { 0x67626C79, -16385, vers, 2 }, { 0x626F6F74, 3, boot, sizeof boot } };
	bin[1] = 1;
	bin[2] = 'E';
	memcpy(bin + 65, "gblyMACS", 8);
	struct hfs_file f[] = { files[0], files[1] };
	f[0].rsrc = system;
	for (unsigned pass = 0; pass < 3; pass++) {
		models[9] = pass ? 75 : 5;
		f[0].rsrc_len = (uint32_t)rsrc_build(resources, 3, system, sizeof system);
		CHECK(!hfs_format(fd, 1440 * 1024, "Tools", 0, f, 2));
		CHECK(pwrite(fd, "LK", 2, 0) == 2 && pwrite(fd, "\0\0\0\2", 4, 1024 + 92) == 4);
		put_be32(boot + 7674, 0x20780358);
		put_be32(boot + 7678, 0x0C68FFFB);
		put_be32(boot + 7682, 0x004A670C);
		put_be32(boot + 7686, 0x4A826708);
		put_be32(boot + 7690, pass == 2 ? 0x3A3CBE87 : 0);
		put_be32(bin + 87, (uint32_t)rsrc_build(en, 2, bin + 128, sizeof bin - 128));
		int out = open(path, O_CREAT | O_TRUNC | O_WRONLY, 0600);
		CHECK(out >= 0 && write(out, bin, sizeof bin) == sizeof bin);
		close(out);
		int rc = oldworld_start(&opt, &start, NULL, NULL, why, sizeof why);
		CHECK_EQ(start.version, 0x753);
		if (pass < 2)
			CHECK(rc < 0 && strstr(why, pass ? "boot resource" : "Disk Tools 2"));
		else
			CHECK(rc == 1 && start.version == 0x753);
	}
	/* A 7.1.x enabler on a 7.5.3 floppy: report the release and the right
	 * file even though the selected file has an unrelated name. */
	opt.enabler = base->enabler;
	CHECK(oldworld_start(&opt, &start, NULL, NULL, why, sizeof why) < 0);
	CHECK(start.version == 0x753 && strstr(why, "doesn't match System 7.5.3") && strstr(why, "_75x76x.bin"));
	unlink(path);
}

/* A synthetic floppy ahead of a bootable disk. Check that we neither fall
 * through to the disk nor write back to the floppy or create a sidecar. */
static void test_boot_floppy(const char *dir, const struct nk_boot_options *base, const struct hfs_file *files)
{
	char path[580], sidecar[600], why[512];
	snprintf(path, sizeof path, "%s/boot.img", dir);
	snprintf(sidecar, sizeof sidecar, "%s.old-world.img", path);
	struct nk_boot_options opt = *base;
	opt.boot_floppy = true;
	CHECK(!oldworld_floppy(&opt, false, why, sizeof why) && strstr(why, "--floppy"));
	opt.floppies = 2;
	opt.floppy[0] = path;
	opt.floppy[1] = "data.img";
	opt.old_world = false;
	CHECK(!oldworld_floppy(&opt, false, why, sizeof why) && strstr(why, "Old World"));
	opt.old_world = true;
	opt.disks = NK_MAX_DISKS - 1;
	CHECK(!oldworld_floppy(&opt, true, why, sizeof why) && strstr(why, "free disk"));
	opt.disks = base->disks;
	CHECK(oldworld_floppy(&opt, false, why, sizeof why));
	CHECK(opt.disks == 3 && opt.disk[0] == path && !opt.cdrom[0] && opt.cdrom[1] && opt.cdrom[2]);
	CHECK(opt.disk[2] == base->disk[1] && opt.floppy_drive && opt.floppies == 1 && !strcmp(opt.floppy[0], "data.img"));
	int fd = open(path, O_CREAT | O_RDWR | O_EXCL, 0600);
	CHECK(fd >= 0);
	if (fd < 0)
		return;
	unsigned bytes = 1440 * 1024;
	CHECK(!ftruncate(fd, bytes));
	CHECK(!hfs_format(fd, bytes, "Boot", 0, files, 2));
	struct oldworld_startup start;
	CHECK(oldworld_start(&opt, &start, NULL, NULL, why, sizeof why) < 0 && strstr(why, "isn't bootable"));
	CHECK(pwrite(fd, "LK", 2, 0) == 2);
	CHECK(pwrite(fd, "\0\0\0\2", 4, 1024 + 92) == 4);
	CHECK(oldworld_start(&opt, &start, NULL, NULL, why, sizeof why) == 1 && strstr(why, "temporary"));
	struct disk d[NK_MAX_DISKS];
	int rc = oldworld_start(&opt, &start, d, NULL, why, sizeof why);
	CHECK_EQ(rc, 1);
	if (rc == 1) {
		CHECK(start.drive == 0 && start.version == 0x712 && disk_bootable(d, 0));
		CHECK(!d->read_only && !d->removable && d->size > bytes);
		CHECK(pwrite(d->fd, "xx", 2, 0) == 2);
		disk_close(d);
	}
	char sig[2];
	CHECK(pread(fd, sig, 2, 0) == 2 && !memcmp(sig, "LK", 2) && access(sidecar, F_OK));
	test_minimal_floppy(fd, &opt, files);
	close(fd);
	unlink(path);
}

/* Tiny made-up MacBinary and HFS files. Exercise the complete preparation
 * path without a ROM, guest code, or a mounted host volume. */
/* The Extensions folder by the name the System file gives it. Blue Audio
 * goes into it on the prepared copy, unless there's a disabled one. */
static void test_folder_names(void)
{
	static const uint8_t german[] = "amnu\0\0\0\012Apple-Men\237"
					"extn\0\0\0\023Systemerweiterungen\0"
					"extD\0\0\0\031Systemerweiterungen (Aus)\0";
	static const uint8_t accents[] = "extn\0\0\0\012Zus\212tze f\237r";
	static const uint8_t vers[] = { 7, 0x12 }, boot[] = { 0 };
	static const struct {
		const uint8_t *table;
		uint32_t len;
		const char *folder, *off;       /* Pascal strings */
		bool named, audio_off, audio;   /* Blue Audio in `off` already; added */
	} t[] = {
		{ NULL, 0, "\012Extensions", NULL, true, false, true },
		{ NULL, 0, "\023Systemerweiterungen", NULL, false, false, false },
		{ german, sizeof german - 1, "\023Systemerweiterungen", NULL, true, false, true },
		{ german, sizeof german - 1, "\023Systemerweiterungen", "\031Systemerweiterungen (Aus)", true, false, true },
		{ german, sizeof german - 1, "\023Systemerweiterungen", "\031Systemerweiterungen (Aus)", true, true, false },
		{ german, sizeof german - 1, "\012Extensions", "\025Extensions (Disabled)", true, true, false },
		{ accents, sizeof accents - 1, "\012Zus\212tze f\237r", NULL, true, false, true },
		/* cut off in the name, in an entry's header, and before the entry */
		{ german, 40, "\023Systemerweiterungen", NULL, false, false, false },
		{ german, 24, "\012Extensions", NULL, true, false, true },
		{ german, 20, "\012Extensions", NULL, true, false, true },
	};
	char dir[512], source[550], copy[580], enabler[580], why[512];
	snprintf(dir, sizeof dir, "%s/blue-folders-XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
	if (!mkdtemp(dir)) {
		CHECK(!"mkdtemp");
		return;
	}
	snprintf(source, sizeof source, "%s/System.img", dir);
	snprintf(copy, sizeof copy, "%s.old-world.img", source);
	snprintf(enabler, sizeof enabler, "%s/Enabler.bin", dir);
	uint8_t bin[1024] = { 0 }, system[1024], finder[512];
	const struct rsrc en[] = { { 0x67626C79, -16385, vers, 2 }, { 0x626F6F74, 3, boot, 1 }, { 0x73636F64, -16479, boot, 1 } };
	bin[1] = 1;
	bin[2] = 'E';
	memcpy(bin + 65, "gblyMACS", 8);
	put_be32(bin + 87, (uint32_t)rsrc_build(en, 3, bin + 128, sizeof bin - 128));
	int fd = open(enabler, O_CREAT | O_WRONLY | O_EXCL, 0600);
	CHECK(fd >= 0 && write(fd, bin, sizeof bin) == sizeof bin);
	close(fd);
	const struct rsrc fv = { 0x76657273, 1, vers, 2 };
	uint32_t finder_len = (uint32_t)rsrc_build(&fv, 1, finder, sizeof finder);
	for (unsigned k = 0; k < sizeof t / sizeof *t; k++) {
		const struct rsrc sys[] = { { 0x76657273, 1, vers, 2 }, { 0x666C6423, 0, t[k].table, t[k].len } };
		struct hfs_entry e[6] = { { .name = "\004Test", .folder = true },
			{ .name = "\006System", .finder = "zsysMACS",
			  .rsrc_len = (uint32_t)rsrc_build(sys, t[k].table ? 2 : 1, system, sizeof system) },
			{ .name = "\006Finder", .finder = "FNDRMACS", .rsrc_len = finder_len },
			{ .folder = true }, { .folder = true }, { .name = "\012Blue Audio", .parent = 4, .finder = "thngBlue" } };
		memcpy(e[3].name, t[k].folder, (size_t)t[k].folder[0] + 1);
		if (t[k].off)
			memcpy(e[4].name, t[k].off, (size_t)t[k].off[0] + 1);
		struct hfs_layout l;
		if (hfs_build(&l, e, t[k].audio_off ? 6 : t[k].off ? 5 : 4, 8u << 20, 0, 0)) {
			CHECK(!"hfs_build");
			break;
		}
		fd = open(source, O_CREAT | O_TRUNC | O_RDWR, 0600);
		CHECK(fd >= 0 && !ftruncate(fd, 8 << 20) && pwrite(fd, l.meta, l.meta_len, 0) == (ssize_t)l.meta_len);
		CHECK(pwrite(fd, l.mdb, 512, (8 << 20) - 1024) == 512);
		CHECK(pwrite(fd, system, e[1].rsrc_len, (off_t)(l.first_block + (uint64_t)e[1].rsrc_start * l.block_size)) ==
		      (ssize_t)e[1].rsrc_len);
		CHECK(pwrite(fd, finder, finder_len, (off_t)(l.first_block + (uint64_t)e[2].rsrc_start * l.block_size)) ==
		      (ssize_t)finder_len);
		CHECK(pwrite(fd, "LK", 2, 0) == 2 && pwrite(fd, "\0\0\0\2", 4, 1024 + 92) == 4);
		hfs_layout_free(&l);
		struct hfsread_volume v;
		struct hfsread_file f, audio;
		CHECK(!hfsread_open(&v, fd, 0, 8 << 20) && v.blessed == 2);
		CHECK_EQ(oldworld_folder(&v, OLDWORLD_EXTENSIONS, &f), t[k].named);
		CHECK_EQ(oldworld_folder(&v, OLDWORLD_EXTENSIONS_OFF, &f), t[k].off != NULL);
		close(fd);
		struct nk_boot_options opt = { .old_world = true, .rom_file = "ROM", .disks = 1, .disk = { source },
					       .enabler = enabler };
		struct oldworld_startup start;
		struct disk d[NK_MAX_DISKS];
		int rc = oldworld_start(&opt, &start, d, NULL, why, sizeof why);
		CHECK_EQ(rc, 1);
		if (rc == 1) {
			CHECK(!hfsread_open(&v, d->fd, 0, d->size));
			bool found = oldworld_folder(&v, OLDWORLD_EXTENSIONS, &f) &&
				     hfsread_lookup(&v, f.id, "Blue Audio", &audio) == 1 && audio.rsrc.size;
			CHECK_EQ(found, t[k].audio);
			disk_close(d);
		}
		unlink(copy);
	}
	unlink(source);
	unlink(enabler);
	rmdir(dir);
}

/* 7.5.3's incompatible items move out of a localized system's folders. */
static void test_incompatible_items(void)
{
	static const uint8_t german[] = "extn\0\0\0\023Systemerweiterungen\0" "ctrl\0\0\0\016Kontrollfelder\0";
	static const uint8_t vers[] = { 7, 0x53 };
	char dir[512], source[550], copy[580], enabler[580], why[512];
	snprintf(dir, sizeof dir, "%s/blue-items-XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
	if (!mkdtemp(dir)) {
		CHECK(!"mkdtemp");
		return;
	}
	snprintf(source, sizeof source, "%s/System.img", dir);
	snprintf(copy, sizeof copy, "%s.old-world.img", source);
	snprintf(enabler, sizeof enabler, "%s/Enabler.bin", dir);
	uint8_t bin[1024] = { 0 }, system[1024], finder[512];
	const struct rsrc en[] = { { 0x67626C79, -16385, vers, 2 }, { 0x626F6F74, 3, vers, 1 } };
	bin[1] = 1;
	bin[2] = 'E';
	memcpy(bin + 65, "gblyMACS", 8);
	put_be32(bin + 87, (uint32_t)rsrc_build(en, 2, bin + 128, sizeof bin - 128));
	int fd = open(enabler, O_CREAT | O_WRONLY | O_EXCL, 0600);
	CHECK(fd >= 0 && write(fd, bin, sizeof bin) == sizeof bin);
	close(fd);
	const struct rsrc sys[] = { { 0x76657273, 1, vers, 2 }, { 0x666C6423, 0, german, sizeof german - 1 } };
	struct hfs_entry e[] = { { .name = "\004Test", .folder = true },
		{ .name = "\006System", .finder = "zsysMACS", .rsrc_len = (uint32_t)rsrc_build(sys, 2, system, sizeof system) },
		{ .name = "\006Finder", .finder = "FNDRMACS", .rsrc_len = (uint32_t)rsrc_build(sys, 1, finder, sizeof finder) },
		{ .name = "\016Kontrollfelder", .folder = true }, { .name = "\023Systemerweiterungen", .folder = true },
		{ .name = "\004Maus", .parent = 3, .finder = "cdevmous" },
		{ .name = "\005Maus2", .parent = 3, .finder = "cdevmous" },
		{ .name = "\005Maus3", .parent = 3, .finder = "cdevmous" },
		{ .name = "\005Maus4", .parent = 4, .finder = "cdevmous" },
		{ .name = "\017Datum & Uhrzeit", .parent = 3, .finder = "cdevtime" },
		{ .name = "\013AppleScript", .parent = 4, .finder = "INITascr" },
		{ .name = "\014AppleScript2", .parent = 4, .finder = "INITascr" } };
	/* 'vers' 1 of the items: a newer Mouse, one without a version, one in
	 * another folder and a newer AppleScript stay */
	static const uint8_t versions[][4] = { { 7, 0x53, 0x80 }, { 7, 0x54, 0x80 }, { 0 }, { 7, 0x53, 0x80 },
					       { 7, 0x50, 0x80 }, { 1, 1, 0x80 }, { 1, 0x37, 0x80 } };
	uint8_t items[7][512];
	for (unsigned i = 0; i < 7; i++) {
		struct rsrc r = { versions[i][0] ? 0x76657273 : 0x53545220, 1, versions[i], 4 };
		e[5 + i].rsrc_len = (uint32_t)rsrc_build(&r, 1, items[i], sizeof items[i]);
	}
	struct hfs_layout l;
	if (hfs_build(&l, e, sizeof e / sizeof *e, 8u << 20, 0, 0)) {
		CHECK(!"hfs_build");
		return;
	}
	fd = open(source, O_CREAT | O_EXCL | O_RDWR, 0600);
	CHECK(fd >= 0 && !ftruncate(fd, 8 << 20) && pwrite(fd, l.meta, l.meta_len, 0) == (ssize_t)l.meta_len);
	CHECK(pwrite(fd, l.mdb, 512, (8 << 20) - 1024) == 512);
	CHECK(pwrite(fd, system, e[1].rsrc_len, (off_t)(l.first_block + (uint64_t)e[1].rsrc_start * l.block_size)) ==
	      (ssize_t)e[1].rsrc_len);
	for (unsigned i = 0; i < 7; i++)
		CHECK(pwrite(fd, items[i], e[5 + i].rsrc_len,
			     (off_t)(l.first_block + (uint64_t)e[5 + i].rsrc_start * l.block_size)) ==
		      (ssize_t)e[5 + i].rsrc_len);
	CHECK(pwrite(fd, "LK", 2, 0) == 2 && pwrite(fd, "\0\0\0\2", 4, 1024 + 92) == 4);
	close(fd);
	hfs_layout_free(&l);
	struct nk_boot_options opt = { .old_world = true, .rom_file = "ROM", .disks = 1, .disk = { source }, .enabler = enabler };
	struct oldworld_startup start;
	struct disk d[NK_MAX_DISKS];
	int rc = oldworld_start(&opt, &start, d, NULL, why, sizeof why);
	CHECK_EQ(rc, 1);
	if (rc == 1) {
		struct hfsread_volume v;
		struct hfsread_file off, panels, ext, f;
		CHECK(!hfsread_open(&v, d->fd, 0, d->size));
		CHECK(hfsread_lookup(&v, v.blessed, "Disabled by Blue", &off) == 1 && off.folder);
		CHECK(hfsread_lookup(&v, off.id, "Maus", &f) == 1 && hfsread_lookup(&v, off.id, "Datum & Uhrzeit", &f) == 1 &&
		      hfsread_lookup(&v, off.id, "AppleScript", &f) == 1);
		CHECK(oldworld_folder(&v, OLDWORLD_CONTROL_PANELS, &panels) && hfsread_lookup(&v, panels.id, "Maus2", &f) == 1 &&
		      hfsread_lookup(&v, panels.id, "Maus3", &f) == 1);
		CHECK(oldworld_folder(&v, OLDWORLD_EXTENSIONS, &ext) && hfsread_lookup(&v, ext.id, "Maus4", &f) == 1 &&
		      hfsread_lookup(&v, ext.id, "AppleScript2", &f) == 1);
		disk_close(d);
	}
	unlink(copy);
	unlink(source);
	unlink(enabler);
	rmdir(dir);
}

static void test_old_world_cursor(void)
{
	struct nk_boot_options opt = { .disks = 2, .cdrom = { true, false } };
	struct oldworld_startup start = { .drive = 1, .version = 0x712 };
	CHECK(oldworld_cursor(&opt, &start, false));
	opt.old_world = true;
	CHECK(!oldworld_cursor(&opt, &start, false));
	CHECK(oldworld_cursor(&opt, &start, true));
	start.version = 0x753;
	CHECK(oldworld_cursor(&opt, &start, false));
	opt.boot_floppy = true;
	CHECK(!oldworld_cursor(&opt, &start, true));
	opt.boot_floppy = false;
	start.version = 0x760;
	CHECK(!oldworld_cursor(&opt, &start, true));
	start.version = 0x810;
	CHECK(oldworld_cursor(&opt, &start, false));
	start.drive = 0;
	CHECK(!oldworld_cursor(&opt, &start, true));
}

static void test_old_world(void)
{
	char dir[512], source[550], copy[580], enabler[600], path[550], why[512];
	snprintf(dir, sizeof dir, "%s/blue-old-world-XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
	if (!mkdtemp(dir)) {
		CHECK(!"mkdtemp");
		return;
	}
	snprintf(source, sizeof source, "%s/System.img", dir);
	snprintf(copy, sizeof copy, "%s.old-world.img", source);
	snprintf(path, sizeof path, "%s/ROMs/ROM.bin", dir);
	snprintf(enabler, sizeof enabler, "%s/My Enabler.bin", dir);
	struct rom rom;
	CHECK(oldworld_rom(NULL, &rom, why, sizeof why) < 0 && strstr(why, "ROM"));
	const uint8_t sysver[] = { 7, 0x12 }, findver[] = { 7, 0x14 };
	uint8_t system[512], finder[2048], code[1460] = { 0 }, bin[1024] = { 0 };
	put_be32(code, 0xA89F6572);
	put_be16(code + 356, 0x0167);
	code[358] = 0x62;
	memcpy(code + 361, "drag", 4);
	put_be32(code + 425, 0xC301ABED);
	const struct rsrc sys = { 0x76657273, 1, sysver, 2 };
	const struct rsrc resources[] = { { 0x76657273, 1, findver, 2 }, { 0x434F4445, 79, code, sizeof code } };
	const struct hfs_file files[] = {
		{ .name = "System", .type = 0x7A737973, .rsrc = system, .rsrc_len = (uint32_t)rsrc_build(&sys, 1, system, sizeof system) },
		{ .name = "Finder", .type = 0x464E4452, .rsrc = finder, .rsrc_len = (uint32_t)rsrc_build(resources, 2, finder, sizeof finder) }
	};
	int fd = open(source, O_CREAT | O_RDWR | O_EXCL, 0600);
	CHECK(fd >= 0);
	make_volume(source, "Test", files, 2, true);
	CHECK(pwrite(fd, "LK", 2, 0) == 2);
	close(fd);
	struct nk_boot_options opt = { .old_world = true, .rom_file = path, .disks = 2, .disk = { NULL, source },
				       .cdrom = { true, true } };
	struct oldworld_startup start;
	CHECK(oldworld_start(&opt, &start, NULL, NULL, why, sizeof why) < 0 && strstr(why, "--enabler"));
	CHECK(start.drive == 1 && start.version == 0x712 && strstr(why, "_71x.bin"));
	oldworld_enabler_hint(0x761, false, why, sizeof why);
	CHECK(strstr(why, "7.6.1") && strstr(why, "_75x76x.bin"));
	oldworld_enabler_hint(0x800, false, why, sizeof why);
	CHECK(strstr(why, "8.0") && strstr(why, "iMac System Enabler"));
	oldworld_enabler_hint(0x810, false, why, sizeof why);
	CHECK(strstr(why, "8.1") && strstr(why, "blank"));
	opt.enabler = enabler;
	CHECK(oldworld_start(&opt, &start, NULL, NULL, why, sizeof why) < 0 && strstr(why, "Can't open"));
	const struct rsrc en[] = { { 0x67626C79, -16385, sysver, 2 }, { 0x626F6F74, 3, sysver, 2 },
				   { 0x73636F64, -16479, sysver, 2 } };
	bin[1] = 1;
	bin[2] = 'E';
	memcpy(bin + 65, "gblyMACS", 8);
	put_be32(bin + 83, 3);
	memcpy(bin + 128, "abc", 3);
	put_be32(bin + 87, (uint32_t)rsrc_build(en, 3, bin + 256, sizeof bin - 256));
	fd = open(enabler, O_CREAT | O_WRONLY | O_EXCL, 0600);
	CHECK(write(fd, bin, 200) == 200);
	CHECK(oldworld_start(&opt, &start, NULL, NULL, why, sizeof why) < 0 && strstr(why, "MacBinary"));
	CHECK(write(fd, bin + 200, sizeof bin - 200) == sizeof bin - 200);
	close(fd);
	CHECK(oldworld_start(&opt, &start, NULL, NULL, why, sizeof why) == 1 && start.drive == 1 && start.version == 0x712);
	CHECK(strstr(why, "7.1.2") && strstr(why, "read-only"));
	test_boot_floppy(dir, &opt, files);
	struct disk drives[NK_MAX_DISKS];
	for (unsigned pass = 0; pass < 3; pass++) {
		opt.cdrom[1] = pass == 0;
		int rc = oldworld_start(&opt, &start, drives, NULL, why, sizeof why);
		CHECK_EQ(rc, 1);
		if (rc != 1)
			break;
		struct disk *d = &drives[start.drive];
		CHECK(start.drive == 1 && start.version == 0x712);
		CHECK(!strcmp(d->path, pass ? copy : source));
		CHECK(d->read_only == (pass == 0) && !d->removable && disk_bootable(d, 0));
		struct hfsread_volume v;
		struct hfsread_file file;
		uint8_t buf[2048];
		struct rsrc r;
		CHECK(!hfsread_open(&v, d->fd, 0, d->size) && v.blessed == 2);
		CHECK(hfsread_lookup(&v, v.blessed, "System Enabler 356", &file) == 1 && file.type == 0x67626C79 &&
		      !hfsread_read(&v, &file.data, 0, buf, 3) && !memcmp(buf, "abc", 3));
		CHECK(hfsread_lookup(&v, v.blessed, "Finder", &file) == 1 && file.rsrc.size == files[1].rsrc_len &&
		      !hfsread_read(&v, &file.rsrc, 0, buf, files[1].rsrc_len) &&
		      !rsrc_find(buf, files[1].rsrc_len, 0x434F4445, 0, &r) && r.len == sizeof code && r.data[357] == 0x60);
		if (!pass)
			CHECK(access(copy, F_OK) != 0);
		else if (pass == 1)
			CHECK(pwrite(d->fd, "saved", 5, 512) == 5);
		else
			CHECK(pread(d->fd, buf, 5, 512) == 5 && !memcmp(buf, "saved", 5));
		disk_close(d);
	}
	struct hfsread_found found;
	CHECK(hfsread_system_file_in(source, 0, 0x67626C79, &found, why, sizeof why) == 0);
	if (hfsread_system_rsrc_in(source, 0, 0x464E4452, &found, why, sizeof why) == 1) {
		CHECK(found.size == files[1].rsrc_len && !memcmp(found.data, finder, found.size));
		free(found.data);
	} else
		CHECK(!"original Finder");
	/* An unrelated file beside the disk cannot be taken over or replaced. */
	fd = open(copy, O_TRUNC | O_RDWR);
	CHECK(fd >= 0 && write(fd, "other", 5) == 5);
	CHECK(oldworld_start(&opt, &start, drives, NULL, why, sizeof why) < 0 && strstr(why, "doesn't match"));
	char other[5];
	CHECK(pread(fd, other, sizeof other, 0) == 5 && !memcmp(other, "other", 5));
	close(fd);
	unlink(copy);

	/* Retail 8.1 with a selected ROM needs no injector or iMac enabler.
	 * Keep the original CD driver and open installed disks in place. */
	const uint8_t retail[] = { 8, 0x10 };
	const struct rsrc mac81 = { 0x76657273, 2, retail, 2 };
	CHECK(rsrc_build(&mac81, 1, system, sizeof system) == files[0].rsrc_len);
	make_volume(source, "Mac OS 8.1", files, 2, true);
	fd = open(source, O_RDWR);
	CHECK(fd >= 0 && pwrite(fd, "LK", 2, 0) == 2);
	close(fd);
	opt.enabler = NULL;
	for (unsigned cd = 0; cd <= 1; cd++) {
		opt.cdrom[1] = cd != 0;
		int rc = oldworld_start(&opt, &start, drives, NULL, why, sizeof why);
		CHECK(rc == 1 && start.drive == 1 && start.version == 0x810 && strstr(why, "Mac OS 8.1 on drive 2"));
		if (rc == 1) {
			unsigned drive = start.drive;
			CHECK(drives[drive].cdrom == (cd != 0) && drives[drive].read_only == (cd != 0));
			CHECK(!strcmp(drives[drive].path, source) && access(copy, F_OK) != 0);
			disk_close(&drives[drive]);
		}
	}
	/* A synthetic retail 8.1 sound setup. Only the signature words and
	 * resource lengths matter; no driver or ROM code is needed here. */
	static uint8_t table[296], dav[22672], codec[10462], ports[52552], audio[90000];
	put_be32(table, 0x0001B0D7);
	put_be32(table + 4, 0xEF880023);
	put_be32(table + 188, 0xB0D8);
	put_be32(table + 192, 0x000A0000);
	put_be32(dav + 0x28C0, 0x547D063E);
	put_be32(dav + 0x398C, 0x547F063E);
	put_be32(ports + 0x6DBC, 0x2C1C0197);
	put_be32(ports + 0x6DC0, 0x418215DC);
	const struct rsrc drivers[] = { mac81, { 0x6774626C, 37, table, sizeof table },
		{ 0x6E6C6962, -20536, dav, sizeof dav }, { 0x6E6C6962, -20537, codec, sizeof codec },
		{ 0x6E696674, -20493, ports, sizeof ports } };
	struct hfs_file with_audio[] = { files[0], files[1] };
	with_audio[0].rsrc = audio;
	with_audio[0].rsrc_len = (uint32_t)rsrc_build(drivers, 5, audio, sizeof audio);
	CHECK(with_audio[0].rsrc_len > 0);
	make_volume(source, "Audio", with_audio, 2, true);
	fd = open(source, O_RDWR);
	CHECK(fd >= 0 && pwrite(fd, "LK", 2, 0) == 2);
	close(fd);
	opt.cdrom[1] = false;
	if (oldworld_start(&opt, &start, drives, NULL, why, sizeof why) == 1) {
		CHECK(!strcmp(drives[1].path, copy));
		disk_close(&drives[1]);
		if (hfsread_system_rsrc_in(copy, 0, 0x7A737973, &found, why, sizeof why) == 1) {
			struct rsrc r;
			CHECK(!rsrc_find(found.data, found.size, 0x6774626C, 0, &r) && r.len == 312 &&
			      be16(r.data + 6) == 37 && be16(r.data + 198) == 0xAFC8 && be16(r.data + 206) == 0xAFC7 &&
			      !memcmp(r.data + 208, table + 192, sizeof table - 192));
			CHECK(!rsrc_find(found.data, found.size, 0x6E696674, 0, &r) && r.len == sizeof ports &&
			      be16(r.data + 0x6DBE) == 406);
			CHECK(!rsrc_find(found.data, found.size, 0x6E6C6962, 0, &r) && r.len == sizeof dav &&
			      be32(r.data + 0x28C0) == 0x23A3001F && be32(r.data + 0x398C) == 0x23E3001F);
			free(found.data);
		} else
			CHECK(!"prepared sound resources");
	} else
		CHECK(!"8.1 sound preparation");
	unlink(copy);
	unlink(source);
	unlink(enabler);
	rmdir(dir);
}

void test_startup(void)
{
	test_variables();
	test_paths();
	test_startup_rom();
	test_pippin_disc();
	test_requires_old_world();
	test_folder_names();
	test_incompatible_items();
	test_old_world_cursor();
	test_old_world();
}
