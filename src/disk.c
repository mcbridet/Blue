#include "disk.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "be.h"
#include "dmg.h"
#include "hfs.h"
#include "hfsplus.h"
#include "hfsread.h"
#include "ndrv.h"
#include "share.h"

/* OSErr values */
#define NO_ERR 0
#define CONTROL_ERR (-17)
#define STATUS_ERR (-18)
#define IO_ERR (-36)
#define WRITE_PROTECTED_ERR (-44)
#define PARAM_ERR (-50)
#define NO_SUCH_DRIVE_ERR (-56)
#define OFFLINE_ERR (-65)

/* Low-memory globals */
#define LM_UTABLE_BASE 0x011Cu          /* unit table: DCE handles */
#define LM_UNIT_COUNT 0x01D2u
#define LM_DRVQ_HDR 0x0308u             /* drive queue header: flags, head, tail */

/* IOParam / XIOParam fields */
#define PB_VREF_NUM 22                  /* drive number for driver calls */
#define PB_REF_NUM 24
#define PB_CS_CODE 26
#define PB_CS_PARAM 28
#define PB_BUFFER 32
#define PB_REQ_COUNT 36
#define PB_ACT_COUNT 40
#define PB_POS_MODE 44
#define PB_POS_OFFSET 46
#define POS_MODE_WIDE 0x0100u
#define FS_FROM_START 1

#define DCE_POSITION 16

/* Driver data: per drive, the drive status flags followed by its DrvQEl; then the timer */
#define DRIVE_DATA 20u
#define DRIVE_FLAGS 0u
#define DRIVE_QUEUE_ELEMENT 4u
#define DATA_EXPIRATION (DRIVE_DATA * DISK_MAX_PARTITIONS)     /* AbsoluteTime */
#define DATA_TIMER (DATA_EXPIRATION + 8)                        /* TimerID */
#define DATA_SIZE (DATA_TIMER + 4)
#define DATA_REG_ENTRY DATA_SIZE                                /* (with boot_gestalt) the node's RegEntryID */
#define DATA_SIZE_REG_ENTRY (DATA_REG_ENTRY + 16)
/* The floppy drive's and CD-ROM drives': their icons and where they are, which the driver hands out pointers to */
#define MEDIA_ICN DATA_SIZE_REG_ENTRY                           /* 'ICN#' (Control 22) */
#define DRIVE_ICN (MEDIA_ICN + FLOPPY_ICN_SIZE)                 /* 'ICN#' (Control 21) ... */
#define DRIVE_WHERE (DRIVE_ICN + FLOPPY_ICN_SIZE)               /* ... and where it is: Str31 */
#define MEDIA_ICNS (DRIVE_WHERE + 32)                           /* 'icns' data ('mics') */
#define DRIVE_ICNS (MEDIA_ICNS + FLOPPY_ICNS_SIZE)              /* ('dics') */
#define DATA_SIZE_ICONS (DRIVE_ICNS + FLOPPY_ICNS_SIZE)

enum { IMP_IO_COMPLETE, IMP_POST_EVENT, IMP_SET_TIMER, IMP_COUNT };

#define DISK_INSERTED_EVENT 7
#define MDB_OFFSET 1024u

/* Steps (state word 0) */
#define STEP_ARMING 0x41524D31u         /* 'ARM1': SetInterruptTimer returned, finish Initialize */
#define STEP_POSTING 0x504F5354u        /* 'POST': PostEvent returned */
#define STEP_REARMING 0x41524D32u       /* 'ARM2': SetInterruptTimer returned, timer done */

#define DRIVER_VERSION 0x01008000u
#define FIRST_DRIVE_NUMBER 8

static uint32_t os_type(const char *s)
{
	return (uint32_t)(uint8_t)s[0] << 24 | (uint32_t)(uint8_t)s[1] << 16 | (uint32_t)(uint8_t)s[2] << 8 | (uint8_t)s[3];
}

static void add_partition(struct disk *d, uint64_t offset, uint64_t size, const char *name, unsigned map_entry)
{
	if (d->partitions >= DISK_MAX_PARTITIONS || offset >= d->size)
		return;
	struct disk_partition *p = &d->part[d->partitions++];
	p->offset = offset;
	p->size = size < d->size - offset ? size : d->size - offset;
	p->map_entry = map_entry;
	snprintf(p->name, sizeof p->name, "%s", name);
}

static ssize_t read_at(const struct disk *d, void *buf, size_t len, uint64_t at)
{
	if (d->backend)
		return d->backend->read(d->backend->ctx, buf, len, at) ? -1 : (ssize_t)len;
	return pread(d->fd, buf, len, (off_t)at);
}

static ssize_t write_at(const struct disk *d, const void *buf, size_t len, uint64_t at)
{
	if (d->backend)
		return d->backend->write(d->backend->ctx, buf, len, at) ? -1 : (ssize_t)len;
	return pwrite(d->fd, buf, len, (off_t)at);
}

/*
 * Apple partition map: driver descriptor 'ER' in block 0, entries 'PM' from
 * block 1. The entries are normally 512-byte blocks counting 512-byte blocks,
 * also on CDs whose descriptor says 2048; otherwise in the descriptor's.
 */
static void read_apm(struct disk *d)
{
	uint8_t b[512];
	if (d->size < 1024 || read_at(d, b, sizeof b, 0) != (ssize_t)sizeof b || be16(b) != 0x4552)
		return;
	unsigned bs = be16(b + 2);
	if (bs != 512 && bs != 1024 && bs != 2048 && bs != 4096)
		bs = 512;
	if (read_at(d, b, sizeof b, 512) == (ssize_t)sizeof b && be16(b) == 0x504D)
		bs = 512;
	unsigned count = 1;
	for (unsigned k = 1; k <= count && k <= 64; k++) {
		if ((uint64_t)(k + 1) * bs > d->size || read_at(d, b, sizeof b, (uint64_t)k * bs) != (ssize_t)sizeof b ||
		    be16(b) != 0x504D)
			break;
		count = be32(b + 4);
		char type[33] = { 0 }, name[33] = { 0 };
		memcpy(type, b + 48, 32);
		memcpy(name, b + 16, 32);
		if (strcmp(type, "Apple_HFS") == 0)
			add_partition(d, (uint64_t)be32(b + 8) * bs, (uint64_t)be32(b + 12) * bs, name, k);
	}
}

/*
 * A GUID partition table, as disk images made on Macs of today have: its
 * HFS+ partitions (Mac OS 8.5 and later read HFS+, but not the table).
 */
static void read_gpt(struct disk *d)
{
	static const uint8_t hfs[16] = { 0x00, 0x53, 0x46, 0x48, 0x00, 0x00, 0xAA, 0x11,
					 0xAA, 0x11, 0x00, 0x30, 0x65, 0x43, 0xEC, 0xAC };
	uint8_t h[92], e[128];
	if (d->size < 1024 || read_at(d, h, sizeof h, 512) != (ssize_t)sizeof h || memcmp(h, "EFI PART", 8))
		return;
	uint64_t table = (le32(h + 72) | (uint64_t)le32(h + 76) << 32) * 512;
	uint32_t n = le32(h + 80), size = le32(h + 84);
	for (uint32_t k = 0; k < n && k < 128 && size >= sizeof e; k++) {
		if (read_at(d, e, sizeof e, table + (uint64_t)k * size) != (ssize_t)sizeof e || memcmp(e, hfs, 16))
			continue;
		uint64_t first = le32(e + 32) | (uint64_t)le32(e + 36) << 32, last = le32(e + 40) | (uint64_t)le32(e + 44) << 32;
		char name[33] = { 0 };
		for (unsigned j = 0; j < 32 && e[56 + 2 * j]; j++)
			name[j] = e[57 + 2 * j] || e[56 + 2 * j] >= 0x80 ? '_' : (char)e[56 + 2 * j];
		if (last >= first)
			add_partition(d, first * 512, (last - first + 1) * 512, name, k + 1);
	}
}

static void read_partition_map(struct disk *d)
{
	read_apm(d);
	if (!d->partitions)
		read_gpt(d);
}

static int cd_image(const char *path, struct disk *img, char *why, size_t len);
static void read_ahead(int fd, uint64_t size, const char *path);
static void take_image(struct disk *d, struct disk *img);

int disk_open(struct disk *d, struct mem *mem, const char *path, bool read_only, bool cdrom)
{
	memset(d, 0, sizeof *d);
	if (cdrom) {                    /* (a fixed CD drive) */
		char why[400];
		struct disk img;
		if (cd_image(path, &img, why, sizeof why)) {
			fprintf(stderr, "%s: %s\n", path, why);
			return -1;
		}
		d->fd = -1;
		take_image(d, &img);
		read_ahead(d->fd, d->size, path);
		d->partitions = img.partitions;
		memcpy(d->part, img.part, sizeof d->part);
		d->mem = mem;
		d->path = path;
		d->read_only = d->cdrom = true;
		return 0;
	}
	d->mem = mem;
	d->path = path;
	d->read_only = read_only;
	d->cdrom = cdrom;
	char why[400];
	int packed = dmg_open(path, &d->packed, why, sizeof why);
	if (packed < 0) {
		fprintf(stderr, "%s: %s\n", path, why);
		return -1;
	}
	if (packed) {                   /* (a compressed image: read-only, decompressed as read) */
		d->fd = -1;
		d->packed_data = (struct disk_backend){ path, d->packed, dmg_size(d->packed), dmg_read, NULL };
		d->backend = &d->packed_data;
		d->size = dmg_size(d->packed) & ~(uint64_t)511;
		if (!read_only)
			fprintf(stderr, "%s: a %s, attaching it read-only\n", path, dmg_kind(d->packed));
		d->read_only = true;
		if (d->size < 1024) {
			fprintf(stderr, "%s: not a usable disk image\n", path);
			disk_close(d);
			return -1;
		}
		read_partition_map(d);
		if (!d->partitions)
			add_partition(d, 0, d->size, "", 0);
		return 0;
	}
	d->fd = open(path, read_only ? O_RDONLY : O_RDWR);
	if (d->fd < 0 && !read_only && (errno == EACCES || errno == EROFS)) {
		fprintf(stderr, "%s: not writable, attaching it read-only\n", path);
		d->read_only = true;
		d->fd = open(path, O_RDONLY);
	}
	if (d->fd < 0) {
		fprintf(stderr, "%s: %s\n", path, strerror(errno));
		return -1;
	}
	struct stat st;
	if (fstat(d->fd, &st) || st.st_size < 1024) {
		fprintf(stderr, "%s: not a usable disk image\n", path);
		close(d->fd);
		d->fd = -1;
		return -1;
	}
	d->size = (uint64_t)st.st_size & ~(uint64_t)511;
	read_partition_map(d);
	if (!d->partitions)
		add_partition(d, 0, d->size, "", 0);
	for (unsigned p = 0; p < d->partitions && !d->read_only; p++)
		if (disk_wrapper_refresh(d->fd, d->part[p].offset, d->part[p].size) > 0)
			printf("disk: %s: its HFS wrapper brought up to date (the System file Mac OS 9 starts up "
			       "with)\n", path);
	read_ahead(d->fd, (uint64_t)st.st_size, path);
	return 0;
}

int disk_open_backend(struct disk *d, struct mem *mem, const struct disk_backend *b)
{
	memset(d, 0, sizeof *d);
	d->mem = mem;
	d->path = b->name;
	d->fd = -1;
	d->backend = b;
	d->size = b->size & ~(uint64_t)511;
	if (d->size < 1024) {
		fprintf(stderr, "%s: not a usable volume\n", b->name);
		return -1;
	}
	add_partition(d, 0, d->size, "", 0);
	return 0;
}

int disk_read(void *reader, void *buf, size_t len, uint64_t at)
{
	const struct disk_reader *r = reader;
	const struct disk_partition *p = &r->d->part[r->part];
	if (at > p->size || len > p->size - at)
		return -1;
	return read_at(r->d, buf, len, p->offset + at) == (ssize_t)len ? 0 : -1;
}

bool disk_bootable(const struct disk *d, unsigned part)
{
	uint8_t sig[2];
	return part < d->partitions && read_at(d, sig, 2, d->part[part].offset) == 2 && be16(sig) == 0x4C4B;
}

void disk_close(struct disk *d)
{
	if (d->fd >= 0) {
		if (d->dirty)
			disk_flush(d);
		else if (!d->read_only)
			fsync(d->fd);
		close(d->fd);
	}
	d->fd = -1;
	d->media = false;
	cdimage_close(d->disc);
	d->disc = NULL;
	dmg_close(d->packed);
	d->packed = NULL;
	d->backend = NULL;
	cdrom_free(d->cd);
	d->cd = NULL;
}

static int root_name(void *ctx, const struct hfsread_file *f)
{
	if (f->id != 2)
		return 0;
	snprintf(ctx, HFSREAD_NAME_MAX, "%s", f->name);
	return 1;
}

/* Of the System file's resource fork (`fork`, zeroed), what hfs_wrapper_system() needs: 0, or -1 */
static int read_system(const struct hfsread_volume *v, const struct hfsread_fork *rsrc, uint8_t *fork)
{
	uint64_t size = rsrc->size;
	if (hfsread_read(v, rsrc, 0, fork, 16))
		return -1;
	uint32_t data_off = be32(fork), map_off = be32(fork + 4), data_len = be32(fork + 8), map_len = be32(fork + 12);
	if (data_off > size || data_len > size - data_off || map_off > size || map_len > size - map_off || map_len < 30 ||
	    hfsread_read(v, rsrc, map_off, fork + map_off, map_len))
		return -1;
	const uint8_t *map = fork + map_off;
	uint32_t types = be16(map + 24);
	unsigned ntypes = (be16(map + types) + 1u) & 0xFFFFu;
	for (unsigned t = 0; t < ntypes && types + 2 + 8 * (t + 1) <= map_len; t++) {
		const uint8_t *e = map + types + 2 + 8 * t;
		unsigned count = be16(e + 4) + 1u;
		for (unsigned k = 0; k < count; k++) {
			uint32_t ref = types + be16(e + 6) + 12 * k;
			if (ref + 12 > map_len)
				return -1;
			if (!hfs_wrapper_wants(be32(e), (int16_t)be16(map + ref)))
				continue;
			uint32_t at = be32(map + ref + 4) & 0xFFFFFF;
			if (at > data_len || data_len - at < 4 ||
			    hfsread_read(v, rsrc, data_off + at, fork + data_off + at, 4))
				return -1;
			uint32_t len = be32(fork + data_off + at);
			if (len > data_len - at - 4 || hfsread_read(v, rsrc, data_off + at + 4, fork + data_off + at + 4, len))
				return -1;
		}
	}
	return 0;
}

/* The System file's resource fork in Blue's wrapper whose MDB is `mdb` (into `out`): its length, or 0 if it has none */
static size_t wrapper_stub(int fd, uint64_t base, const uint8_t *mdb, uint8_t *out)
{
	if (be16(mdb + 12) != 2)
		return 0;
	uint64_t room = base + (uint64_t)be16(mdb + 28) * 512 + 2ull * be32(mdb + 20);
	if (pread(fd, out, 16, (off_t)room) != 16)
		return 0;
	uint64_t data_end = (uint64_t)be32(out) + be32(out + 8), map_end = (uint64_t)be32(out + 4) + be32(out + 12);
	uint64_t len = data_end > map_end ? data_end : map_end;
	if (len < 16 + 30 || len > HFS_WRAPPER_ROOM || pread(fd, out, (size_t)len, (off_t)room) != (ssize_t)len)
		return 0;
	return (size_t)len;
}

/*
 * Writes the HFS wrapper (Blue's: hfs.h) of the HFS+ volume `at` bytes into
 * the disk or partition of `size` bytes at `base`: named as the volume is,
 * with the System file its blessed System Folder's calls for (or, with no
 * System Folder, the one the wrapper whose MDB is `mdb` has: see
 * disk_wrapper_fill()). Unless `force`, only if that's not what that
 * wrapper has. Returns 1 if it wrote it, 0 if not, -1 if it can't.
 */
static int wrapper_update(int fd, uint64_t base, uint64_t size, uint64_t at, const uint8_t *mdb, bool force,
			  int64_t now)
{
	uint64_t volume = hfs_wrapper_fit(size, at);
	struct hfsread_volume v;
	char name[HFSREAD_NAME_MAX] = "";
	uint8_t pname[1 + HFS_MAX_NAME + 1];
	if (!volume || hfsread_open(&v, fd, base + at, volume))
		return -1;
	hfsread_walk(&v, root_name, name);
	size_t n = hfs_from_utf8(name, pname + 1, HFS_MAX_NAME + 1);
	if (!n || n > HFS_MAX_NAME)
		return -1;
	pname[0] = (uint8_t)n;

	static uint8_t stub[HFS_WRAPPER_ROOM], now_there[HFS_WRAPPER_ROOM];
	uint8_t boot[1024], boot_there[1024];
	size_t len = 0;
	struct hfsread_file f;
	if (v.blessed && hfsread_lookup(&v, v.blessed, "System", &f) == 1 && !f.folder && f.rsrc.size >= 16 &&
	    f.rsrc.size <= 64u << 20) {
		uint8_t *fork = calloc(1, (size_t)f.rsrc.size);
		if (fork && !read_system(&v, &f.rsrc, fork))
			len = hfs_wrapper_system(fork, (size_t)f.rsrc.size, stub, sizeof stub, boot);
		free(fork);
	} else if (mdb && (len = wrapper_stub(fd, base, mdb, stub)) != 0) {
		memset(boot, 0, sizeof boot);   /* (it has its boot blocks already) */
	}
	/* boot blocks, if there are none (Mac OS's, from the System file, as it writes them) */
	if (len && be16(boot) == 0x4C4B && (pread(fd, boot_there, 2, (off_t)base) != 2 || be16(boot_there) != 0x4C4B) &&
	    pwrite(fd, boot, sizeof boot, (off_t)base) != (ssize_t)sizeof boot)
		return -1;
	if (!force && mdb && be16(mdb + 12) == (len ? 2 : 0) && !memcmp(mdb + 36, pname, 1u + n)) {
		uint64_t room = base + (uint64_t)be16(mdb + 28) * 512 + 2ull * be32(mdb + 20);
		if (!len || (pread(fd, now_there, len, (off_t)room) == (ssize_t)len && !memcmp(now_there, stub, len)))
			return 0;
	}
	uint32_t created = mdb ? be32(mdb + 2) : hfs_mac_time(now);
	return hfs_wrapper_write(fd, base, size, at, pname, created, hfs_mac_time(now), stub, len) ? -1 : 1;
}

int disk_wrapper_refresh(int fd, uint64_t base, uint64_t size)
{
	uint8_t mdb[512];
	uint64_t at;
	if (pread(fd, mdb, sizeof mdb, (off_t)(base + 1024)) != (ssize_t)sizeof mdb || !hfs_wrapper_ours(mdb, size, &at))
		return 0;
	return wrapper_update(fd, base, size, at, mdb, false, hfs_unix_now());
}

int disk_wrapper_fill(int fd, uint64_t base, uint64_t size, const uint8_t *system, size_t len)
{
	uint8_t mdb[512];
	uint64_t at;
	if (pread(fd, mdb, sizeof mdb, (off_t)(base + 1024)) != (ssize_t)sizeof mdb || !hfs_wrapper_ours(mdb, size, &at) ||
	    be16(mdb + 12) != 0 || mdb[36] < 1 || mdb[36] > HFS_MAX_NAME)
		return 0;
	struct hfsread_volume v;
	struct hfsread_file f;
	if (hfsread_open(&v, fd, base + at, hfs_wrapper_fit(size, at)))
		return -1;
	if (v.blessed && hfsread_lookup(&v, v.blessed, "System", &f) == 1)
		return 0;       /* (it has a System of its own: disk_wrapper_refresh()'s) */
	static uint8_t stub[HFS_WRAPPER_ROOM];
	uint8_t boot[1024], boot_there[2];
	size_t n = hfs_wrapper_system(system, len, stub, sizeof stub, boot);
	if (!n)
		return 0;
	if (be16(boot) == 0x4C4B && (pread(fd, boot_there, 2, (off_t)base) != 2 || be16(boot_there) != 0x4C4B) &&
	    pwrite(fd, boot, sizeof boot, (off_t)base) != (ssize_t)sizeof boot)
		return -1;
	return hfs_wrapper_write(fd, base, size, at, mdb + 36, be32(mdb + 2), hfs_mac_time(hfs_unix_now()), stub, n) ?
		       -1 : 1;
}

/* An HFS+ volume in an HFS wrapper, as Mac OS 9 makes them, and starts up from (hfs.h) */
static int format_wrapped(int fd, uint64_t size, const char *name)
{
	uint8_t pname[1 + HFS_MAX_NAME + 1];
	size_t n = hfs_from_utf8(name, pname + 1, HFS_MAX_NAME + 1);
	uint64_t volume = hfs_wrapper_fit(size, HFS_WRAPPER_OFFSET);
	if (!n || n > HFS_MAX_NAME || !volume)
		return -1;
	pname[0] = (uint8_t)n;
	int64_t now = hfs_unix_now();
	return hfsplus_format(fd, HFS_WRAPPER_OFFSET, volume, name, now) ||
	       hfs_wrapper_write(fd, 0, size, HFS_WRAPPER_OFFSET, pname, hfs_mac_time(now), hfs_mac_time(now), NULL, 0) ?
		       -1 : 0;
}

int disk_create(const char *path, uint64_t size, const char *volume_name, bool extended)
{
	int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0644);
	if (fd < 0) {
		fprintf(stderr, "%s: %s\n", path, strerror(errno));
		return -1;
	}
	size &= ~(uint64_t)511;
	int err = ftruncate(fd, (off_t)size);
	if (err)
		fprintf(stderr, "%s: %s\n", path, strerror(errno));
	else if (extended && (err = format_wrapped(fd, size, volume_name)))
		fprintf(stderr, "%s: cannot make an HFS+ volume of this size and name\n", path);
	else if (!extended && (err = hfs_format(fd, size, volume_name, hfs_mac_time_now(), NULL, 0)))
		fprintf(stderr, "%s: cannot make an HFS volume of this size and name\n", path);
	close(fd);
	if (err)
		unlink(path);
	return err ? -1 : 0;
}

/* An Apple partition map's entry, as disk_grow() goes by them */
struct apm_entry {
	uint8_t raw[512];
	uint32_t start, blocks;
	bool hfs, free;
};

static int grow_fail(int fd, char *why, size_t len, const char *text)
{
	snprintf(why, len, "%s", text);
	if (fd >= 0)
		close(fd);
	return -1;
}

int disk_grow(const char *path, uint64_t size, bool check_only, char *why, size_t len)
{
	struct dmg *packed = NULL;
	char err[400];
	int compressed = dmg_open(path, &packed, err, sizeof err);
	dmg_close(packed);
	if (compressed > 0)
		return grow_fail(-1, why, len, "it's a compressed image, which can't be written to");
	if (compressed < 0) {
		snprintf(why, len, "it's %s", err);
		return -1;
	}
	int fd = open(path, check_only ? O_RDONLY : O_RDWR);
	if (fd < 0) {
		snprintf(why, len, "it can't be opened: %s", strerror(errno));
		return -1;
	}
	struct stat st;
	uint8_t b[512];
	if (fstat(fd, &st) || st.st_size < 4096 || pread(fd, b, sizeof b, 0) != (ssize_t)sizeof b)
		return grow_fail(fd, why, len, "it isn't a disk image Blue knows");
	uint64_t old = (uint64_t)st.st_size;
	if (size > DISK_MAX_SIZE)
		return grow_fail(fd, why, len, "128 GB is as big as a disk gets");
	size &= ~(uint64_t)511;
	if (size <= old)
		return grow_fail(fd, why, len, "disks only get bigger, not smaller");

	/* where its volume is: the whole image, or the last partition of its map */
	uint64_t offset = 0, vol_old = old, vol_new = size;
	struct apm_entry *map = NULL;
	unsigned entries = 0, target = 0, kept = 0, ddr_bs = 0;
	if (be16(b) == 0x4552) {                /* 'ER': an Apple partition map */
		ddr_bs = be16(b + 2);
		unsigned bs = ddr_bs == 512 || ddr_bs == 1024 || ddr_bs == 2048 || ddr_bs == 4096 ? ddr_bs : 512;
		uint8_t e[512];
		if (pread(fd, e, sizeof e, 512) == (ssize_t)sizeof e && be16(e) == 0x504D)
			bs = 512;
		if (bs != 512)
			return grow_fail(fd, why, len, "its partition map counts in blocks other than 512 bytes");
		map = calloc(64, sizeof *map);
		if (!map)
			return grow_fail(fd, why, len, "there's no memory for it");
		unsigned count = 1;
		for (unsigned k = 1; k <= count && k <= 64; k++) {
			struct apm_entry *x = &map[k - 1];
			if (pread(fd, x->raw, 512, (off_t)k * 512) != 512 || be16(x->raw) != 0x504D)
				break;
			count = be32(x->raw + 4);
			x->start = be32(x->raw + 8);
			x->blocks = be32(x->raw + 12);
			x->hfs = !strncmp((const char *)x->raw + 48, "Apple_HFS", 32);
			x->free = !strncmp((const char *)x->raw + 48, "Apple_Free", 32);
			entries = k;
		}
		if (!entries || entries != count) {
			free(map);
			return grow_fail(fd, why, len, "its partition map is damaged");
		}
		bool found = false;
		for (unsigned k = 0; k < entries; k++)
			if (map[k].hfs && (!found || map[k].start > map[target].start)) {
				target = k;
				found = true;
			}
		if (!found) {
			free(map);
			return grow_fail(fd, why, len, "it has no Mac OS partition");
		}
		for (unsigned k = 0; k < entries; k++) {
			if (k != target && map[k].start > map[target].start && !map[k].free) {
				free(map);
				return grow_fail(fd, why, len, "its Mac OS partition isn't the last: another comes after it");
			}
			kept += k == target || map[k].start <= map[target].start || !map[k].free;
		}
		offset = (uint64_t)map[target].start * 512;
		vol_old = (uint64_t)map[target].blocks * 512;
		vol_new = size - offset;
		if (offset + vol_old > old || vol_new / 512 > UINT32_MAX) {
			free(map);
			return grow_fail(fd, why, len, "its partition map is damaged");
		}
	} else {
		uint8_t g[8];
		if (pread(fd, g, sizeof g, 512) == (ssize_t)sizeof g && !memcmp(g, "EFI PART", 8))
			return grow_fail(fd, why, len, "it has a GUID partition table, which Blue doesn't change");
	}
	if (pread(fd, b, sizeof b, (off_t)(offset + 1024)) != (ssize_t)sizeof b) {
		free(map);
		return grow_fail(fd, why, len, "it can't be read");
	}
	/*
	 * An HFS+ volume in Blue's HFS wrapper (hfs.h) grows, and the wrapper is laid out again for the new
	 * size, the volume staying where it is
	 */
	uint64_t at = 0, hp_old = vol_old, hp_new = vol_new;
	uint8_t wrapper[512];
	if (be16(b) == 0x4244) {                /* 'BD': HFS */
		if (be16(b + 0x7C) != 0x482B) {
			free(map);
			return grow_fail(fd, why, len, "its volume is Mac OS Standard (HFS), which has as many allocation "
					 "blocks as it ever can");
		}
		if (!hfs_wrapper_ours(b, vol_old, &at)) {
			free(map);
			return grow_fail(fd, why, len, "its volume is Mac OS Extended inside an HFS wrapper made by Mac OS "
					 "(its Drive Setup), which Blue doesn't lay out again");
		}
		memcpy(wrapper, b, sizeof wrapper);
		hp_old = hfs_wrapper_fit(vol_old, at);
		hp_new = hfs_wrapper_fit(vol_new, at);
		if (!hp_new) {
			free(map);
			return grow_fail(fd, why, len, "its volume's HFS wrapper has no room for that size");
		}
		if (pread(fd, b, sizeof b, (off_t)(offset + at + 1024)) != (ssize_t)sizeof b) {
			free(map);
			return grow_fail(fd, why, len, "it can't be read");
		}
	}
	if (be16(b) != 0x482B && be16(b) != 0x4858) {
		free(map);
		return grow_fail(fd, why, len, "its volume isn't one Blue knows: only Mac OS Extended (HFS+) grows");
	}
	int64_t now = hfs_unix_now();
	int bad = hfsplus_grow(fd, offset + at, hp_old, hp_new, true, now, why, len);
	if (bad || check_only) {
		free(map);
		close(fd);
		return bad ? -1 : 0;
	}

	if (ftruncate(fd, (off_t)size)) {
		snprintf(why, len, "it can't be made bigger: %s", strerror(errno));
		free(map);
		close(fd);
		return -1;
	}
	int rc = 0;
	if (map) {                      /* the partition takes the room, and Apple_Free ones after it go */
		struct apm_entry *x = &map[target];
		if (be32(x->raw + 84) == x->blocks)             /* (its data: all of it) */
			put_be32(x->raw + 84, (uint32_t)(vol_new / 512));
		put_be32(x->raw + 12, (uint32_t)(vol_new / 512));
		unsigned n = 0;
		uint8_t zero[512] = { 0 };
		for (unsigned k = 0; k < entries && !rc; k++) {
			if (k != target && map[k].start > map[target].start && map[k].free)
				continue;
			put_be32(map[k].raw + 4, kept);
			n++;
			rc = pwrite(fd, map[k].raw, 512, (off_t)n * 512) == 512 ? 0 : -1;
		}
		for (unsigned k = n; k < entries && !rc; k++)
			rc = pwrite(fd, zero, 512, (off_t)(k + 1) * 512) == 512 ? 0 : -1;
		if (!rc && ddr_bs) {            /* the driver descriptor's count of the disk's blocks */
			uint8_t ddr[512];
			rc = pread(fd, ddr, sizeof ddr, 0) == (ssize_t)sizeof ddr ? 0 : -1;
			put_be32(ddr + 4, (uint32_t)(size / ddr_bs));
			if (!rc)
				rc = pwrite(fd, ddr, sizeof ddr, 0) == (ssize_t)sizeof ddr ? 0 : -1;
		}
		free(map);
		if (rc)
			snprintf(why, len, "its partition map can't be written");
	}
	static const uint8_t zero[512];
	if (!rc && at && pwrite(fd, zero, sizeof zero, (off_t)(offset + vol_old - 1024)) != (ssize_t)sizeof zero) {
		snprintf(why, len, "it can't be written");      /* (the wrapper's old alternate MDB goes) */
		rc = -1;
	}
	if (!rc)
		rc = hfsplus_grow(fd, offset + at, hp_old, hp_new, false, now, why, len);
	if (!rc && at && wrapper_update(fd, offset, vol_new, at, wrapper, true, now) < 0) {
		snprintf(why, len, "its volume's HFS wrapper can't be written");
		rc = -1;
	}
	if (!rc && fsync(fd)) {
		snprintf(why, len, "it can't be written: %s", strerror(errno));
		rc = -1;
	}
	close(fd);
	return rc;
}

/* Copies `len` bytes from `in` at `from` to `out` at `to`, leaving holes for zeros */
static int copy_sparse(int in, uint64_t from, int out, uint64_t to, uint64_t len)
{
	enum { CHUNK = 1 << 20 };
	static const uint8_t zero[64 * 1024];
	uint8_t *buf = malloc(CHUNK);
	int rc = buf ? 0 : -1;
	for (uint64_t at = 0; !rc && at < len; at += CHUNK) {
		size_t n = len - at < CHUNK ? (size_t)(len - at) : CHUNK;
		if (pread(in, buf, n, (off_t)(from + at)) != (ssize_t)n) {
			rc = -1;
			break;
		}
		bool empty = true;
		for (size_t k = 0; empty && k < n; k += sizeof zero)
			empty = !memcmp(buf + k, zero, n - k < sizeof zero ? n - k : sizeof zero);
		if (!empty && pwrite(out, buf, n, (off_t)(to + at)) != (ssize_t)n)
			rc = -1;
	}
	free(buf);
	return rc;
}

int disk_wrap(const char *path, char *why, size_t len)
{
	int fd = open(path, O_RDONLY);
	if (fd < 0) {
		snprintf(why, len, "it can't be opened: %s", strerror(errno));
		return -1;
	}
	struct stat st;
	uint8_t vh[512];
	if (fstat(fd, &st) || st.st_size < 4096 || pread(fd, vh, sizeof vh, 1024) != (ssize_t)sizeof vh)
		return grow_fail(fd, why, len, "it isn't a disk image Blue knows");
	if (be16(vh) == 0x4244 && be16(vh + 0x7C) == 0x482B)
		return grow_fail(fd, why, len, "its volume is in an HFS wrapper already");
	if (be16(vh) != 0x482B)
		return grow_fail(fd, why, len, "it isn't a disk image of one Mac OS Extended (HFS+) volume");
	uint64_t old = (uint64_t)st.st_size & ~(uint64_t)511, size = old + HFS_WRAPPER_OFFSET;
	uint32_t bs = be32(vh + 40);
	while (size <= DISK_MAX_SIZE && hfs_wrapper_fit(size, HFS_WRAPPER_OFFSET) < old + bs)
		size += 4096;
	if (size > DISK_MAX_SIZE)
		return grow_fail(fd, why, len, "it's too big to grow by its wrapper");
	uint64_t volume = hfs_wrapper_fit(size, HFS_WRAPPER_OFFSET);

	struct hfsread_volume v;
	if (hfsread_open(&v, fd, 0, old))
		return grow_fail(fd, why, len, "its volume is damaged");
	if ((be32(vh + 4) & 0x0900) != 0x0100)  /* (unmounted cleanly, not inconsistent: as hfsplus_grow() wants) */
		return grow_fail(fd, why, len, "its volume wasn't put away cleanly: start Mac OS with it, and shut "
				 "down, first");

	/* a new image beside it, which takes its place once it's all there */
	char tmp[4096];
	snprintf(tmp, sizeof tmp, "%s.wrapping", path);
	int out = open(tmp, O_RDWR | O_CREAT | O_TRUNC, st.st_mode & 0777);
	if (out < 0) {
		snprintf(why, len, "%s can't be made: %s", tmp, strerror(errno));
		close(fd);
		return -1;
	}
	int rc = 0;
	uint8_t boot[1024];
	if (ftruncate(out, (off_t)size) || copy_sparse(fd, 0, out, HFS_WRAPPER_OFFSET, old) ||
	    pread(fd, boot, sizeof boot, 0) != (ssize_t)sizeof boot) {
		snprintf(why, len, "it can't be copied: %s", strerror(errno));
		rc = -1;
	}
	close(fd);

	/* the alternate volume header (missing on some), then the volume grown to fill its wrapper */
	static const uint8_t zero[1024];
	int64_t now = hfs_unix_now();
	if (!rc && (pwrite(out, vh, sizeof vh, (off_t)(HFS_WRAPPER_OFFSET + old - 1024)) != (ssize_t)sizeof vh ||
		    pwrite(out, boot, sizeof boot, 0) != (ssize_t)sizeof boot ||
		    pwrite(out, zero, sizeof zero, HFS_WRAPPER_OFFSET) != (ssize_t)sizeof zero)) {
		snprintf(why, len, "it can't be written: %s", strerror(errno));
		rc = -1;
	}
	if (!rc)
		rc = hfsplus_grow(out, HFS_WRAPPER_OFFSET, old, volume, false, now, why, len);
	if (!rc && wrapper_update(out, 0, size, HFS_WRAPPER_OFFSET, NULL, true, now) < 0) {
		snprintf(why, len, "its volume's HFS wrapper can't be written");
		rc = -1;
	}
	if (!rc && fsync(out)) {
		snprintf(why, len, "it can't be written: %s", strerror(errno));
		rc = -1;
	}
	close(out);
	if (!rc && rename(tmp, path)) {
		snprintf(why, len, "it can't be replaced: %s", strerror(errno));
		rc = -1;
	}
	if (rc)
		unlink(tmp);
	return rc;
}

size_t disk_build_ndrv(struct disk *d, uint8_t *out, size_t size, uint32_t hostcall)
{
	static const struct ndrv_import imports[IMP_COUNT] = {
		[IMP_IO_COMPLETE] = { "DriverServicesLib", "IOCommandIsComplete" },
		[IMP_POST_EVENT] = { "InterfaceLib", "PostEvent" },
		[IMP_SET_TIMER] = { "DriverServicesLib", "SetInterruptTimer" },
	};
	static const uint8_t zero[DATA_SIZE_REG_ENTRY];
	struct ndrv_spec spec = {
		.device_name = "blue,disk",
		.driver_name = ".BlueDisk",
		.runtime_options = NDRV_LOADED_UPON_DISCOVERY | NDRV_OPENED_UPON_LOAD,
		.category = 0x6E647276u,        /* 'ndrv' */
		.type = 0x626C6F6Bu,            /* 'blok' */
		.version = DRIVER_VERSION,
		.hostcall = hostcall,
		.imports = imports,
		.import_count = IMP_COUNT,
		.extra = zero,
		.extra_len = d->boot_gestalt ? DATA_SIZE_REG_ENTRY : DATA_SIZE,
	};
	uint8_t icons[DATA_SIZE_ICONS];
	if (d->floppy || d->cdrom || d->removable) {
		const char *where = d->floppy ? "Blue floppy drive" : d->cdrom ? "Blue CD-ROM drive" : "Blue shared folder";
		memset(icons, 0, sizeof icons);
		(d->floppy ? floppy_icons : d->cdrom ? cdrom_icons : share_icons)(icons + MEDIA_ICN, icons + DRIVE_ICN,
										  icons + MEDIA_ICNS, icons + DRIVE_ICNS);
		icons[DRIVE_WHERE] = (uint8_t)strlen(where);
		memcpy(icons + DRIVE_WHERE + 1, where, strlen(where));
		spec.extra = icons;
		spec.extra_len = sizeof icons;
	}
	if (d->floppy) {
		spec.device_name = "blue,floppy";
		spec.driver_name = ".BlueFloppy";
	} else if (d->cdrom) {
		spec.driver_name = ".AppleCD";  /* (programs open the CD-ROM driver by its name) */
	}
	return ndrv_build(&spec, out, size, &d->layout);
}

static bool drive_number_used(struct mem *m, uint16_t num)
{
	unsigned guard = 0;
	for (uint32_t q = mem_r32(m, LM_DRVQ_HDR + 2); q && guard < 256; q = mem_r32(m, q), guard++)
		if (mem_r16(m, q + 6) == num)
			return true;
	return false;
}

/* Puts each drive in the drive queue, as AddDrive does (Enqueue at the tail). */
static void add_drives(struct disk *d, uint32_t toc, uint16_t ref_num)
{
	struct mem *m = d->mem;
	uint16_t num = FIRST_DRIVE_NUMBER;

	d->ref_num = ref_num;
	for (unsigned k = 0; k < d->partitions; k++) {
		struct disk_partition *p = &d->part[k];
		uint32_t data = toc + d->layout.extra + DRIVE_DATA * k;
		uint32_t el = data + DRIVE_QUEUE_ELEMENT;
		if (p->drive_num)
			continue;               /* already queued (Replace after Initialize) */
		while (drive_number_used(m, num))
			num++;

		uint64_t blocks = p->size / 512;
		if (blocks > 0xFFFFFFFFu)
			blocks = 0xFFFFFFFFu;
		mem_w8(m, data + DRIVE_FLAGS + 0, d->read_only ? 0x80 : 0);    /* write protected */
		mem_w8(m, data + DRIVE_FLAGS + 1, 8);                           /* non-ejectable disk in place */
		mem_w8(m, data + DRIVE_FLAGS + 2, 1);                           /* installed */
		mem_w8(m, data + DRIVE_FLAGS + 3, 0);
		mem_w32(m, el + 0, 0);                  /* qLink */
		mem_w16(m, el + 4, 1);                  /* qType 1: dQDrvSz2 holds the high word */
		mem_w16(m, el + 6, num);
		mem_w16(m, el + 8, ref_num);
		mem_w16(m, el + 10, 0);                 /* HFS */
		mem_w16(m, el + 12, (uint16_t)blocks);
		mem_w16(m, el + 14, (uint16_t)(blocks >> 16));

		uint32_t tail = mem_r32(m, LM_DRVQ_HDR + 6);
		if (mem_r32(m, LM_DRVQ_HDR + 2) == 0 || !tail)
			mem_w32(m, LM_DRVQ_HDR + 2, el);
		else
			mem_w32(m, tail, el);
		mem_w32(m, LM_DRVQ_HDR + 6, el);
		p->drive_num = num;
	}
}

/* The partition a request is for, by the drive number in ioVRefNum. */
static int partition_of(const struct disk *d, uint32_t pb)
{
	int16_t drive = (int16_t)mem_r16(d->mem, pb + PB_VREF_NUM);
	for (unsigned k = 0; k < d->partitions; k++)
		if (d->part[k].drive_num == drive)
			return (int)k;
	return d->partitions == 1 ? 0 : -1;
}

static uint32_t dce_for(const struct disk *d, uint16_t ref_num)
{
	int16_t ref = (int16_t)ref_num;
	if (ref >= 0)
		return 0;
	uint32_t unit = (uint32_t)(-ref - 1);
	if (unit >= mem_r16(d->mem, LM_UNIT_COUNT))
		return 0;
	uint32_t handle = mem_r32(d->mem, mem_r32(d->mem, LM_UTABLE_BASE) + 4 * unit);
	return handle ? mem_r32(d->mem, handle) : 0;
}

static bool guest_range_ok(const struct mem *m, uint32_t addr, uint32_t len, unsigned need)
{
	if (len == 0)
		return true;
	if (addr + len - 1 < addr)
		return false;
	for (uint32_t a = addr & ~(MEM_PAGE_SIZE - 1); ; a += MEM_PAGE_SIZE) {
		if (!mem_ok(m, a, 1, need))
			return false;
		if (a >= ((addr + len - 1) & ~(MEM_PAGE_SIZE - 1)))
			return true;
	}
}

static bool in_place(const struct disk *d, unsigned k);

static int32_t transfer(struct disk *d, uint32_t pb, bool write)
{
	struct mem *m = d->mem;
	uint32_t buf = mem_r32(m, pb + PB_BUFFER);
	uint32_t count = mem_r32(m, pb + PB_REQ_COUNT);
	uint16_t mode = mem_r16(m, pb + PB_POS_MODE);
	uint32_t dce = dce_for(d, mem_r16(m, pb + PB_REF_NUM));
	int k = partition_of(d, pb);
	uint64_t pos;

	mem_w32(m, pb + PB_ACT_COUNT, 0);
	if (k < 0)
		return NO_SUCH_DRIVE_ERR;
	if (d->removable && !in_place(d, (unsigned)k))
		return OFFLINE_ERR;     /* (no disk in the drive, as far as Mac OS knows) */
	struct disk_partition *p = &d->part[k];
	if (mode & POS_MODE_WIDE)
		pos = mem_r64(m, pb + PB_POS_OFFSET);
	else if ((mode & 3) == FS_FROM_START || !dce)
		pos = mem_r32(m, pb + PB_POS_OFFSET);
	else    /* the Device Manager has already resolved the mark into dCtlPosition */
		pos = mem_r32(m, dce + DCE_POSITION);

	if (d->log)
		printf("%s: %s %u bytes at %llu on drive %u (mode %04X) -> %08X\n", d->floppy ? "floppy" : "disk",
		       write ? "write" : "read", count, (unsigned long long)pos, p->drive_num, mode, buf);
	if (pos <= MDB_OFFSET && pos + count > MDB_OFFSET)
		d->part[k].mounted = true;      /* MountVol reads the master directory block */
	if (write && d->read_only)
		return WRITE_PROTECTED_ERR;
	if (d->cd) {
		d->cd->last_read = (uint32_t)pos;
		d->cd->read_once = true;
	}
	if (pos > p->size || count > p->size - pos)
		return PARAM_ERR;
	if (!guest_range_ok(m, buf, count, write ? MEM_R : MEM_W))
		return PARAM_ERR;

	uint64_t at = p->offset + pos;
	if (!write)
		mem_invalidate(m, buf, count);  /* reads may load code over translated code */
	struct timespec t0, t1;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	ssize_t n = write ? write_at(d, mem_ptr(m, buf), count, at) : read_at(d, mem_ptr(m, buf), count, at);
	clock_gettime(CLOCK_MONOTONIC, &t1);
	d->io_ns += (uint64_t)((t1.tv_sec - t0.tv_sec) * 1000000000LL + (t1.tv_nsec - t0.tv_nsec));
	if (n != (ssize_t)count) {
		fprintf(stderr, "%s: %s error at %llu\n", d->path, write ? "write" : "read", (unsigned long long)at);
		return IO_ERR;
	}

	if (write) {
		d->writes++;
		d->bytes_written += count;
		if (d->floppy)
			d->dirty = true;
	} else {
		d->reads++;
		d->bytes_read += count;
	}
	mem_w32(m, pb + PB_ACT_COUNT, count);
	if (!(mode & POS_MODE_WIDE))
		mem_w32(m, pb + PB_POS_OFFSET, (uint32_t)(pos + count));
	if (dce)
		mem_w32(m, dce + DCE_POSITION, (uint32_t)(pos + count));
	return NO_ERR;
}

static int32_t control(struct disk *d, uint32_t pb)
{
	switch (mem_r16(d->mem, pb + PB_CS_CODE)) {
	case 1:         /* KillIO */
	case 5:         /* Verify */
		return NO_ERR;
	case 6:         /* Format: nothing to do below the file system */
		return d->read_only ? WRITE_PROTECTED_ERR : NO_ERR;
	default:        /* Eject (drives are fixed), icons, drive info, ... */
		return CONTROL_ERR;
	}
}

static int32_t status(struct disk *d, uint32_t pb, uint32_t toc)
{
	struct mem *m = d->mem;
	uint32_t p = pb + PB_CS_PARAM;

	switch (mem_r16(m, pb + PB_CS_CODE)) {
	case 8: {       /* DriveStatus: DrvSts */
		int k = partition_of(d, pb);
		if (k < 0 || !d->part[k].drive_num)
			return k < 0 ? NO_SUCH_DRIVE_ERR : STATUS_ERR;
		uint32_t data = toc + d->layout.extra + DRIVE_DATA * (uint32_t)k;
		memset(mem_ptr(m, p), 0, 22);
		memcpy(mem_ptr(m, p + 2), mem_ptr(m, data + DRIVE_FLAGS), 4);
		memcpy(mem_ptr(m, p + 6), mem_ptr(m, data + DRIVE_QUEUE_ELEMENT), 12);
		return NO_ERR;
	}
	case 43: {      /* DriverGestalt: selector, then the response, inline */
		uint32_t sel = mem_r32(m, p);
		if (sel == os_type("vers")) {
			mem_w32(m, p + 4, DRIVER_VERSION);
		} else if (sel == os_type("devt")) {
			mem_w32(m, p + 4, os_type("disk"));
		} else if (sel == os_type("sync") || sel == os_type("wide")) {
			mem_w32(m, p + 4, 0x01000000u);         /* Boolean true */
		} else if (sel == os_type("vmop")) {
			/* kAllowVMNone: no virtual memory backing store on these drives
			 * (the kernel doesn't page; give the guest more RAM instead) */
			mem_w32(m, p + 4, 0);
		} else if (d->boot_gestalt && sel == os_type("nmrg")) {
			/*
			 * Mac OS 9.1's StartLib takes a drive for the one Open Firmware
			 * booted from when /chosen's bootpath leads to the node 'nmrg'
			 * points to, ends in the drive's unit address, and names the
			 * partition 'ofpt' gives. It knows units only from 'intf' and
			 * 'dvrf' for SCSI (the target ID), ATA, USB and FireWire, not a
			 * PCI card's; so the drives are a SCSI target whose ID is the
			 * node's PCI device number, the bootpath's last unit address.
			 */
			mem_w32(m, p + 4, toc + d->layout.extra + DATA_REG_ENTRY);     /* RegEntryID * */
		} else if (d->boot_gestalt && sel == os_type("intf")) {
			mem_w32(m, p + 4, os_type("scsi"));
		} else if (d->boot_gestalt && sel == os_type("dvrf")) {
			mem_w32(m, p + 4, d->unit << 8);        /* a DeviceIdent: bus 0, target, LUN 0 */
		} else if (d->boot_gestalt && sel == os_type("ofpt")) {
			int k = partition_of(d, pb);
			if (k < 0)
				return NO_SUCH_DRIVE_ERR;
			const struct disk_partition *part = &d->part[k];
			bool mapped = part->map_entry > 0;
			mem_w32(m, p + 4, mapped ? 2 : 4);      /* kOFBootSpecifiedPartition, kOFBootNotPartitioned */
			mem_w32(m, p + 8, mapped ? part->map_entry - 1 : 0);   /* (counted from 0) */
			mem_w32(m, p + 12, (uint32_t)(part->offset / 512));
			mem_w32(m, p + 16, (uint32_t)(part->size / 512));
		} else {
			return STATUS_ERR;
		}
		return NO_ERR;
	}
	default:
		return STATUS_ERR;
	}
}

static void show_media(struct disk *d, uint32_t data);
static int32_t floppy_control(struct disk *d, uint32_t pb, uint32_t toc);
static int32_t floppy_status(struct disk *d, uint32_t pb, uint32_t toc);
static int32_t cdrom_control(struct disk *d, uint32_t pb, uint32_t toc, uint64_t tb);
static int32_t cdrom_status(struct disk *d, uint32_t pb, uint32_t toc, uint64_t tb);
static int32_t removable_control(struct disk *d, uint32_t pb, uint32_t toc);
static int32_t removable_status(struct disk *d, uint32_t pb, uint32_t toc);

static int32_t driver_io(struct disk *d, uint32_t toc, uint32_t contents, uint32_t code, uint64_t tb)
{
	switch (code) {
	case NDRV_INITIALIZE:
	case NDRV_REPLACE:      /* DriverInitInfo: refNum, RegEntryID */
		if (d->boot_gestalt)
			memcpy(mem_ptr(d->mem, toc + d->layout.extra + DATA_REG_ENTRY), mem_ptr(d->mem, contents + 2), 16);
		add_drives(d, toc, mem_r16(d->mem, contents));
		if (d->removable)
			show_media(d, toc + d->layout.extra);
		return NO_ERR;
	case NDRV_FINALIZE:
	case NDRV_SUPERSEDED:
	case NDRV_OPEN:
	case NDRV_CLOSE:
	case NDRV_KILL_IO:
		return NO_ERR;
	case NDRV_READ:
		return transfer(d, contents, false);
	case NDRV_WRITE:
		return transfer(d, contents, true);
	case NDRV_CONTROL:
		return d->floppy ? floppy_control(d, contents, toc) :
		       d->cdrom ? cdrom_control(d, contents, toc, tb) :
		       d->removable ? removable_control(d, contents, toc) : control(d, contents);
	case NDRV_STATUS:
		return d->floppy ? floppy_status(d, contents, toc) :
		       d->cdrom ? cdrom_status(d, contents, toc, tb) :
		       d->removable ? removable_status(d, contents, toc) : status(d, contents, toc);
	default:
		return PARAM_ERR;
	}
}

static int32_t driver_io_logged(struct disk *d, uint32_t toc, uint32_t contents, uint32_t code, uint32_t kind,
				uint64_t tb)
{
	d->calls++;
	int32_t err = driver_io(d, toc, contents, code, tb);
	if (d->log && code != NDRV_READ && code != NDRV_WRITE) {
		static const char *const names[] = { "open", "close", "read", "write", "control", "status",
						     "kill", "initialize", "finalize", "replace", "superseded" };
		printf("%s: %s", d->floppy ? "floppy" : "disk", code < 11 ? names[code] : "?");
		if (code == NDRV_CONTROL || code == NDRV_STATUS)
			printf(" %u (drive %d)", mem_r16(d->mem, contents + PB_CS_CODE),
			       (int16_t)mem_r16(d->mem, contents + PB_VREF_NUM));
		if (code == NDRV_STATUS && mem_r16(d->mem, contents + PB_CS_CODE) == 43)
			printf(" '%.4s'", (const char *)mem_ptr(d->mem, contents + PB_CS_PARAM));
		printf(" (kind %u) -> %d\n", kind, err);
	} else if (d->log && err) {
		printf("%s: -> %d\n", d->floppy ? "floppy" : "disk", err);
	}
	return err;
}

/*
 * Disk-inserted events: disk drivers post one per drive so that the Event
 * Manager mounts the volume when an application next asks for events. Ours
 * is loaded before events are enabled, so a timer (once a second) posts for
 * every drive whose volume hasn't been mounted yet, until it is.
 */
#define POST_RETRY_SECONDS 10           /* after a post the system accepted */

static void arm_timer(struct disk *d, struct ndrv_call *c, uint32_t timebase_hz, uint32_t step)
{
	uint32_t data = c->toc + d->layout.extra;
	mem_w64(d->mem, data + DATA_EXPIRATION, c->tb + timebase_hz);
	ndrv_set_state(c, 0, step);
	ndrv_callout(c, ndrv_import(c, &d->layout, IMP_SET_TIMER), data + DATA_EXPIRATION,
		     c->toc + d->layout.entry[1], 0, data + DATA_TIMER);
}

static bool all_mounted(const struct disk *d)
{
	if (d->removable)
		return false;           /* (its timer goes on: discs come and go) */
	for (unsigned k = 0; k < d->partitions; k++)
		if (d->part[k].drive_num && !d->part[k].mounted)
			return false;
	return true;
}

static bool volume_on(const struct disk *d, unsigned k);

/* Posts the event for the next drive (from state word 1) that needs one; false when none is left. */
static bool post_next_drive(struct disk *d, struct ndrv_call *c)
{
	unsigned k = ndrv_state(c, 1);
	for (unsigned j = k; d->cdrom && j < d->partitions; j++)
		if (!d->part[j].mounted && volume_on(d, j))
			d->part[j].mounted = true;      /* (other file systems than HFS: ISO 9660, Audio CD) */
	while (k < d->partitions && (!d->part[k].drive_num || d->part[k].mounted || c->tb < d->part[k].next_post ||
				     (d->removable && !in_place(d, k))))
		k++;
	if (k >= d->partitions)
		return false;
	ndrv_set_state(c, 0, STEP_POSTING);
	ndrv_set_state(c, 1, k + 1);
	ndrv_callout(c, ndrv_import(c, &d->layout, IMP_POST_EVENT), DISK_INSERTED_EVENT, d->part[k].drive_num, 0, 0);
	return true;
}

static void media_poll(struct disk *d, struct ndrv_call *c, uint32_t timebase_hz);

void disk_driver_call(struct disk *d, struct ndrv_call *c, uint32_t timebase_hz)
{
	switch (c->entry) {
	case 0: {                       /* DoDriverIO(spaceID, cmdID, contents, code, kind) */
		uint32_t code = c->arg[3];
		if (d->cdrom && !d->cd && (d->cd = cdrom_new(timebase_hz, d->unit << 8))) {
			d->cd->log = d->log;
			cdrom_disc(d->cd, d->disc);
		}
		int32_t status = driver_io_logged(d, c->toc, c->arg[2], code, c->arg[4], c->tb);
		if (code == NDRV_WRITE)
			d->written_tb = c->tb;
		if (code == NDRV_INITIALIZE && status == 0) {
			ndrv_set_state(c, 2, c->arg[1]);
			ndrv_set_state(c, 3, c->arg[4]);
			arm_timer(d, c, timebase_hz, STEP_ARMING);
			return;
		}
		ndrv_complete(c, &d->layout, IMP_IO_COMPLETE, c->arg[1], c->arg[4], status);
		return;
	}
	case 1:                         /* timer (secondary interrupt handler) */
		if (d->removable)
			media_poll(d, c, timebase_hz);
		ndrv_set_state(c, 1, 0);
		if (!post_next_drive(d, c)) {
			if (all_mounted(d))
				ndrv_finish(c, 0);
			else
				arm_timer(d, c, timebase_hz, STEP_REARMING);
		}
		return;
	}

	switch (ndrv_state(c, 0)) {     /* resuming after a callout */
	case STEP_ARMING:
		ndrv_complete(c, &d->layout, IMP_IO_COMPLETE, ndrv_state(c, 2), ndrv_state(c, 3), 0);
		return;
	case STEP_POSTING: {
		unsigned k = ndrv_state(c, 1) - 1;
		if (c->arg[0] == 0)     /* accepted: give the system time to mount it */
			d->part[k].next_post = c->tb + (uint64_t)POST_RETRY_SECONDS * timebase_hz;
		if (d->log)
			printf("%s: disk-inserted event for drive %u -> %d\n", d->floppy ? "floppy" : "disk",
			       d->part[k].drive_num, (int16_t)c->arg[0]);
		if (!post_next_drive(d, c))
			arm_timer(d, c, timebase_hz, STEP_REARMING);
		return;
	}
	case STEP_REARMING:
		ndrv_finish(c, 0);
		return;
	default:                        /* IOCommandIsComplete returned */
		ndrv_finish(c, c->arg[0]);
		return;
	}
}

/* ---- removable media: the floppy drive and CD-ROM drives --------------------- */

#define LM_VCB_QHDR 0x0356u             /* volume queue header: flags, head, tail */
#define VCB_DRV_NUM 72                  /* (0 while the volume is off line) */
#define LM_CUR_AP_NAME 0x0910u          /* the current application's name: empty until one runs */

#define FORMAT_TSS 0x80u                /* format list: tracks, sides and sectors are given */
#define FORMAT_CURRENT 0x40u            /* ... the disk in the drive has this format */
#define FORMAT_HIGH_DENSITY 0x10u
/*
 * DriverGestalt 'ejec': a CD or a floppy stays in at a restart and at
 * shutdown (as a CD does on an iMac), and is mounted again after a restart.
 * Both bits: 8.5's, 8.6's and 9.1's ShutDown Managers test the first at a
 * restart (as Apple's headers name them), 9.2.2's (its ROM's and its
 * System's) the second.
 */
#define RESTART_DONT_EJECT 1u
#define SHUT_DOWN_DONT_EJECT 2u
#define MEDIA_CDROM 129                 /* DriverGestalt 'minf' */
#define MEDIA_OVERWRITABLE 136
#define MEDIA_NONE (-1)
#define DRIVE_INFO_SUPERDRIVE 4u        /* Control 23: an internal 400K/800K/720K/1440K drive */
#define DRIVE_INFO_CDROM 0x0B01u        /* ... "unspecified", "external", "SCSI", removable, secondary */

static const char *drive_kind(const struct disk *d)
{
	return d->floppy ? "floppy" : d->cdrom ? "cdrom" : "disk";
}

void disk_open_floppy(struct disk *d, struct mem *mem)
{
	memset(d, 0, sizeof *d);
	d->mem = mem;
	d->fd = -1;
	d->path = d->media_path;
	d->removable = d->floppy = true;
	d->partitions = 1;
}

void disk_open_removable(struct disk *d, struct mem *mem, const struct disk_backend *b)
{
	memset(d, 0, sizeof *d);
	d->mem = mem;
	d->fd = -1;
	d->path = d->media_path;
	d->removable = true;
	d->partitions = 1;
	if (!b)
		return;
	disk_insert_backend(d, b);
	d->shown = true;                        /* (in at startup) */
	d->shown_gen = d->media_gen;
}

void disk_insert_backend(struct disk *d, const struct disk_backend *b)
{
	disk_eject(d);
	d->backend = b;
	d->size = b->size & ~(uint64_t)511;
	d->read_only = !b->write;
	d->part[0].offset = 0;
	d->part[0].size = d->size;
	d->part[0].mounted = false;
	d->media_parts = 1;
	snprintf(d->media_path, sizeof d->media_path, "%s", b->name);
	d->media = true;
	d->media_gen++;
}

/*
 * An image for a CD-ROM drive, opened read-only: its partitions and its disc
 * (in a disk struct of its own), or -1 and why. An image with tracks or a
 * compressed one gives its data through its disc (`backend` set:
 * take_image() points it at the drive's); a plain one is read as it is.
 */
static int cd_image(const char *path, struct disk *img, char *why, size_t len)
{
	struct stat st;
	memset(img, 0, sizeof *img);
	img->fd = -1;
	int format = cdimage_detect(path, NULL, why, len);
	if (format < 0)
		return -1;
	if (format != CDIMAGE_PLAIN) {
		const struct cdimage *c = img->disc = cdimage_open(path, why, len);
		if (!c)
			return -1;
		img->size = c->data >= 0 ? c->data_size & ~(uint64_t)511 : (uint64_t)c->leadout * CD_DATA;
		img->disc_data = (struct disk_backend){ path, img->disc, img->size, cdimage_read_data, NULL };
		img->backend = &img->disc_data;
		if (c->data >= 0)
			read_partition_map(img);
		if (!img->partitions)
			add_partition(img, 0, img->size, "", 0);
		return 0;
	}
	img->fd = open(path, O_RDONLY);
	if (img->fd < 0) {
		snprintf(why, len, "%s", strerror(errno));
		return -1;
	}
	const char *other = floppy_other_image(img->fd);
	if (fstat(img->fd, &st) || !S_ISREG(st.st_mode) || st.st_size < 2048 || other) {
		if (other && strstr(other, "2352"))
			snprintf(why, len, "%s: give Blue its .cue sheet (or .ccd, .mds), which says where its tracks are",
				 other);
		else if (other)
			snprintf(why, len, "%s: CD-ROM drives take plain images (.iso, .toast, .cdr, .img), compressed Mac "
				 "images (.dmg, Disk Copy 6), and images with tracks (.cue, .nrg, .mds, .ccd, .chd)", other);
		else
			snprintf(why, len, "not a disc image");
		close(img->fd);
		img->fd = -1;
		return -1;
	}
	img->size = (uint64_t)st.st_size & ~(uint64_t)511;
	read_partition_map(img);
	if (!img->partitions)
		add_partition(img, 0, img->size, "", 0);
	if (!(img->disc = cdimage_open(path, why, len))) {      /* (its table of contents: one data track) */
		close(img->fd);
		img->fd = -1;
		return -1;
	}
	return 0;
}

/* The image (from cd_image()) goes in the drive: its file or its disc's data, and its table of contents */
static void take_image(struct disk *d, struct disk *img)
{
	d->fd = img->fd;
	d->size = img->size;
	d->disc = img->disc;
	d->disc_data = img->disc_data;
	d->backend = img->backend ? &d->disc_data : NULL;
	if (d->cd)
		cdrom_disc(d->cd, d->disc);
}

int disk_check_cd(const char *path, char *why, size_t len)
{
	struct disk img;
	if (cd_image(path, &img, why, len))
		return -1;
	if (img.fd >= 0)
		close(img.fd);
	cdimage_close(img.disc);
	return 0;
}

int disk_open_cdrom(struct disk *d, struct mem *mem, const char *path)
{
	char why[400];
	struct disk img;
	memset(d, 0, sizeof *d);
	d->mem = mem;
	d->fd = -1;
	d->path = d->media_path;
	d->removable = d->cdrom = d->read_only = true;
	d->partitions = 1;
	if (!path)
		return 0;
	if (cd_image(path, &img, why, sizeof why)) {
		fprintf(stderr, "%s: %s\n", path, why);
		return -1;
	}
	d->partitions = img.partitions;         /* (a drive for each of them, from now on) */
	if (img.fd >= 0)
		close(img.fd);
	cdimage_close(img.disc);
	if (disk_insert(d, path, why, sizeof why)) {
		fprintf(stderr, "%s: %s\n", path, why);
		return -1;
	}
	d->shown = true;                        /* (in at startup: a startup disk it may be) */
	d->shown_gen = d->media_gen;
	return 0;
}

int disk_insert(struct disk *d, const char *path, char *why, size_t len)
{
	if (!d->floppy) {
		struct disk img;
		if (cd_image(path, &img, why, len))
			return -1;
		disk_eject(d);
		take_image(d, &img);
		read_ahead(d->fd, d->size, path);
		d->media_parts = img.partitions < d->partitions ? img.partitions : d->partitions;
		for (unsigned k = 0; k < d->partitions; k++) {
			struct disk_partition *p = &d->part[k], *q = &img.part[k];
			p->offset = k < d->media_parts ? q->offset : 0;
			p->size = k < d->media_parts ? q->size : 0;
			p->map_entry = k < d->media_parts ? q->map_entry : 0;
			snprintf(p->name, sizeof p->name, "%s", k < d->media_parts ? q->name : "");
		}
		if (img.partitions > d->partitions)
			fprintf(stderr, "%s: %u of its %u partitions go in (the drive has as many as its disc at "
				"startup had)\n", path, d->partitions, img.partitions);
		snprintf(d->media_path, sizeof d->media_path, "%s", path);
		d->media = true;
		d->media_gen++;
		return 0;
	}
	bool read_only = false;
	struct floppy_image image;
	struct dmg *packed;
	int fd = -1, rc = floppy_packed(path, &packed, &image, why, len);
	if (rc < 0)
		return -1;
	if (rc > 0) {                   /* (compressed: read-only) */
		read_only = true;
	} else {
		fd = open(path, O_RDWR);
		if (fd < 0 && (errno == EACCES || errno == EROFS || errno == EPERM)) {
			read_only = true;       /* (EPERM: locked in the Finder) */
			fd = open(path, O_RDONLY);
		}
		if (fd < 0) {
			snprintf(why, len, "%s", strerror(errno));
			return -1;
		}
		if (floppy_probe(fd, &image, why, len)) {
			close(fd);
			return -1;
		}
	}
	disk_eject(d);
	d->fd = fd;
	d->read_only = read_only;
	d->image = image;
	d->size = image.data_size;
	if (packed) {
		d->packed = packed;
		d->packed_data = (struct disk_backend){ d->media_path, packed, image.data_size, dmg_read, NULL };
		d->backend = &d->packed_data;
	}
	d->part[0].offset = image.data_offset;
	d->part[0].size = image.data_size;
	d->media_parts = 1;
	snprintf(d->media_path, sizeof d->media_path, "%s", path);
	d->media = true;
	d->media_gen++;
	return 0;
}

void disk_flush(struct disk *d)
{
	if (d->fd < 0)
		return;
	if (d->dirty && d->image.kind == FLOPPY_DC42 && floppy_dc42_update(d->fd, &d->image))
		fprintf(stderr, "%s: cannot update its Disk Copy checksums\n", d->path);
	d->dirty = false;
	if (!d->read_only)
		fsync(d->fd);
}

/*
 * fsync() in the background: on a slow drive (a USB stick) it can take a
 * second or more, which the Mac would spend stopped. One thread does them in
 * turn, each on a copy of the file descriptor; a file already waiting its
 * turn isn't queued again (its fsync, still to come, takes what's written
 * since). Closing an image still waits for its own (disk_close()).
 */
#define SYNC_QUEUE 8

static struct {
	pthread_mutex_t lock;
	pthread_cond_t wake;
	bool started;
	unsigned n;
	struct {
		int fd;
		dev_t dev;
		ino_t ino;
	} queue[SYNC_QUEUE];
} syncer = { PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, false, 0, { { 0 } } };

static void *syncer_main(void *arg)
{
	(void)arg;
	pthread_mutex_lock(&syncer.lock);
	for (;;) {
		while (!syncer.n)
			pthread_cond_wait(&syncer.wake, &syncer.lock);
		int fd = syncer.queue[0].fd;
		memmove(syncer.queue, syncer.queue + 1, --syncer.n * sizeof *syncer.queue);
		pthread_mutex_unlock(&syncer.lock);
		fsync(fd);
		close(fd);
		pthread_mutex_lock(&syncer.lock);
	}
	return NULL;
}

/* Whether fd's fsync is queued (or was already): false, try again later */
static bool sync_later(int fd)
{
	struct stat st;
	if (fstat(fd, &st))
		return false;
	bool queued = false;
	pthread_mutex_lock(&syncer.lock);
	if (!syncer.started) {
		pthread_t t;
		syncer.started = pthread_create(&t, NULL, syncer_main, NULL) == 0;
		if (syncer.started)
			pthread_detach(t);
	}
	for (unsigned k = 0; k < syncer.n && !queued; k++)
		queued = syncer.queue[k].dev == st.st_dev && syncer.queue[k].ino == st.st_ino;
	if (!queued && syncer.started && syncer.n < SYNC_QUEUE) {
		int copy = dup(fd);
		if (copy >= 0) {
			syncer.queue[syncer.n].fd = copy;
			syncer.queue[syncer.n].dev = st.st_dev;
			syncer.queue[syncer.n].ino = st.st_ino;
			syncer.n++;
			queued = true;
			pthread_cond_signal(&syncer.wake);
		}
	}
	pthread_mutex_unlock(&syncer.lock);
	return queued;
}

/* A second after the Mac last wrote: what it wrote goes to the drive, in the background */
static void flush_later(struct disk *d)
{
	if (d->image.kind == FLOPPY_DC42 || d->read_only) {
		disk_flush(d);
		return;
	}
	if (d->fd < 0 || sync_later(d->fd))
		d->dirty = false;
}

/*
 * BLUE_READ_AHEAD=1 (Blue's bootable images have it): a disk or CD image is
 * read through once in the background as it's attached, when it fits in half
 * the memory that's free, so that Mac OS's reads come from memory rather than
 * a USB stick, slow at reading a little here and there. (Linux: elsewhere the
 * memory free isn't known)
 */
#ifdef __linux__
static uint64_t memory_available(void)
{
	FILE *f = fopen("/proc/meminfo", "r");
	char line[128];
	unsigned long long kb = 0;
	while (f && fgets(line, sizeof line, f))
		if (sscanf(line, "MemAvailable: %llu kB", &kb) == 1)
			break;
	if (f)
		fclose(f);
	return (uint64_t)kb * 1024;
}

struct read_ahead {
	int fd;
	uint64_t size;
	char name[256];
};

static void *read_ahead_main(void *arg)
{
	struct read_ahead *r = arg;
	enum { CHUNK = 4 << 20 };
	char *buf = malloc(CHUNK);
	struct timespec t0, t1;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	uint64_t at = 0;
	ssize_t n = 0;
	while (buf && at < r->size && (n = pread(r->fd, buf, CHUNK, (off_t)at)) > 0)
		at += (uint64_t)n;
	clock_gettime(CLOCK_MONOTONIC, &t1);
	double s = (double)(t1.tv_sec - t0.tv_sec) + (double)(t1.tv_nsec - t0.tv_nsec) * 1e-9;
	printf("disk: %s read ahead: %llu MB in %.1f s\n", r->name, (unsigned long long)(at >> 20), s);
	fflush(stdout);
	free(buf);
	close(r->fd);
	free(r);
	return NULL;
}
#endif

static void read_ahead(int fd, uint64_t size, const char *path)
{
#ifdef __linux__
	const char *on = getenv("BLUE_READ_AHEAD");
	if (!on || !*on || !strcmp(on, "0") || fd < 0 || !size)
		return;
	/* (each file once: an image is opened again as the launcher looks at it, and as the Mac restarts) */
	static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
	static struct {
		dev_t dev;
		ino_t ino;
	} done[16];
	static unsigned ndone, next;
	struct stat st;
	bool seen = false;
	if (fstat(fd, &st))
		return;
	pthread_mutex_lock(&lock);
	for (unsigned k = 0; k < ndone && !seen; k++)
		seen = done[k].dev == st.st_dev && done[k].ino == st.st_ino;
	if (!seen) {
		done[next].dev = st.st_dev;
		done[next].ino = st.st_ino;
		next = (next + 1) % 16;
		ndone = ndone < 16 ? ndone + 1 : 16;
	}
	pthread_mutex_unlock(&lock);
	if (seen)
		return;
	const char *slash = strrchr(path, '/');
	uint64_t free_memory = memory_available();
	if (size > free_memory / 2) {
		printf("disk: %s isn't read ahead: %llu MB, with %llu MB of memory free\n", slash ? slash + 1 : path,
		       (unsigned long long)(size >> 20), (unsigned long long)(free_memory >> 20));
		return;
	}
	struct read_ahead *r = calloc(1, sizeof *r);
	pthread_t t;
	if (!r || (r->fd = dup(fd)) < 0) {
		free(r);
		return;
	}
	r->size = size;
	snprintf(r->name, sizeof r->name, "%s", slash ? slash + 1 : path);
	if (pthread_create(&t, NULL, read_ahead_main, r)) {
		close(r->fd);
		free(r);
		return;
	}
	pthread_detach(t);
#else
	(void)fd;
	(void)size;
	(void)path;
#endif
}

void disk_eject(struct disk *d)
{
	if (!d->media)
		return;
	disk_flush(d);
	if (d->fd >= 0)
		close(d->fd);
	d->fd = -1;
	d->media = false;
	if (d->cd)
		cdrom_disc(d->cd, NULL);
	cdimage_close(d->disc);
	d->disc = NULL;
	dmg_close(d->packed);
	d->packed = NULL;
	d->backend = NULL;
}

/* Whether Mac OS has a volume mounted on drive k of the disk's (k past them: on any) */
static bool volume_on(const struct disk *d, unsigned k)
{
	const struct mem *m = d->mem;
	unsigned guard = 0;
	if (!mem_ok(m, LM_VCB_QHDR, 10, MEM_R))
		return false;
	for (uint32_t q = mem_r32(m, LM_VCB_QHDR + 2); q && guard < 256; q = mem_r32(m, q), guard++) {
		if (!mem_ok(m, q, VCB_DRV_NUM + 2, MEM_R))
			break;
		uint16_t drive = mem_r16(m, q + VCB_DRV_NUM);
		for (unsigned j = 0; j < d->partitions; j++)
			if (drive && drive == d->part[j].drive_num && (j == k || k >= d->partitions))
				return true;
	}
	return false;
}

bool disk_in_use(const struct disk *d)
{
	return volume_on(d, d->partitions);
}

#define VCB_DREF_NUM 74                 /* (off line: the drive's number, or its negation) */

bool disk_volume_held(const struct disk *d)
{
	const struct mem *m = d->mem;
	unsigned guard = 0;
	if (!mem_ok(m, LM_VCB_QHDR, 10, MEM_R))
		return false;
	for (uint32_t q = mem_r32(m, LM_VCB_QHDR + 2); q && guard < 256; q = mem_r32(m, q), guard++) {
		if (!mem_ok(m, q, VCB_DREF_NUM + 2, MEM_R))
			break;
		int drive = (int16_t)mem_r16(m, q + VCB_DRV_NUM), dref = (int16_t)mem_r16(m, q + VCB_DREF_NUM);
		for (unsigned j = 0; j < d->partitions; j++)
			if (d->part[j].drive_num &&
			    (drive == d->part[j].drive_num || (!drive && (dref == d->part[j].drive_num ||
									 dref == -d->part[j].drive_num))))
				return true;
	}
	return false;
}

/*
 * The FCB table (Technical Note TN1184): its size, then the FCBs, each of
 * FSFCBLen bytes (94). Mac OS 9 keeps its FCBs elsewhere, and this is a
 * stand-in of 4-byte entries, one for each FCB, of which only the VCB
 * pointer (at +20) is kept: there the volume's own four forks (its two
 * B-trees, the desktop database's two files) are counted out (on 9.2.2,
 * a Finder window on it adds none).
 */
#define LM_FCBS_PTR 0x034Eu
#define LM_FSFCB_LEN 0x03F6u
#define FCB_FILE_NUM 0
#define FCB_VCB 20
#define FCB_DIR_ID 58
#define FCB_NAME 62
#define FCB_CLASSIC_LEN 94u
#define FIRST_USER_FILE 16u             /* (file numbers below: the volume's B-trees) */
#define VOLUME_OWN_FORKS 4u

unsigned disk_files_open(const struct disk *d)
{
	const struct mem *m = d->mem;
	uint32_t vcb = 0;
	unsigned guard = 0, open = 0;
	if (!d->part[0].drive_num || !mem_ok(m, LM_VCB_QHDR, 10, MEM_R) || !mem_ok(m, LM_FSFCB_LEN, 2, MEM_R))
		return 0;
	for (uint32_t q = mem_r32(m, LM_VCB_QHDR + 2); q && guard < 256 && !vcb; q = mem_r32(m, q), guard++) {
		if (!mem_ok(m, q, VCB_DRV_NUM + 2, MEM_R))
			break;
		if (mem_r16(m, q + VCB_DRV_NUM) == d->part[0].drive_num)
			vcb = q;
	}
	uint32_t table = mem_r32(m, LM_FCBS_PTR);
	uint16_t len = mem_r16(m, LM_FSFCB_LEN);
	if (!vcb || !len || len > 0x7FFF || !mem_ok(m, table, 2, MEM_R))
		return 0;
	uint16_t size = mem_r16(m, table);
	for (uint32_t ref = 2; ref + (len < FCB_CLASSIC_LEN ? FCB_VCB + 4 : len) <= size; ref += len) {
		uint32_t f = table + ref;
		if (!mem_ok(m, f, len < FCB_CLASSIC_LEN ? FCB_VCB + 4 : len, MEM_R) || mem_r32(m, f + FCB_VCB) != vcb)
			continue;
		if (len < FCB_CLASSIC_LEN) {
			open++;
			continue;
		}
		uint32_t file = mem_r32(m, f + FCB_FILE_NUM);
		const uint8_t *name = mem_ptr(m, f + FCB_NAME);
		bool desktop = mem_r32(m, f + FCB_DIR_ID) == 2 && name[0] == 10 &&
			       (!memcmp(name + 1, "Desktop DB", 10) || !memcmp(name + 1, "Desktop DF", 10));
		open += file >= FIRST_USER_FILE && !desktop;
	}
	if (len < FCB_CLASSIC_LEN)
		open = open > VOLUME_OWN_FORKS ? open - VOLUME_OWN_FORKS : 0;
	return open;
}

/* Whether Mac OS knows of the disc in the drive (and it's still the one it knows of) */
static bool media_shown(const struct disk *d)
{
	return d->media && d->shown && d->shown_gen == d->media_gen;
}

/* ... and that drive k has one of its volumes (it may have fewer partitions, or Mac OS ejected that one) */
static bool in_place(const struct disk *d, unsigned k)
{
	return media_shown(d) && k < d->media_parts && !d->part[k].ejected && d->part[k].size;
}

/* The drives' flags and sizes as Mac OS sees them: a disc in it (ejectable; locked or not), or none */
static void show_media(struct disk *d, uint32_t data)
{
	struct mem *m = d->mem;
	for (unsigned k = 0; k < d->partitions; k++) {
		uint32_t at = data + DRIVE_DATA * k;
		bool in = in_place(d, k);
		uint64_t blocks = in ? d->part[k].size / 512 : 0;
		if (blocks > 0xFFFFFFFFu)
			blocks = 0xFFFFFFFFu;
		mem_w8(m, at + DRIVE_FLAGS + 0, in && d->read_only ? 0x80 : 0);
		mem_w8(m, at + DRIVE_FLAGS + 1, in ? 1 : 0);
		mem_w8(m, at + DRIVE_FLAGS + 3, d->floppy ? 0xFF : 0);         /* (two-sided) */
		mem_w16(m, at + DRIVE_QUEUE_ELEMENT + 12, (uint16_t)blocks);
		mem_w16(m, at + DRIVE_QUEUE_ELEMENT + 14, (uint16_t)(blocks >> 16));
	}
}

/*
 * The timer's look at the drive: Mac OS learns that a disc went in (once
 * applications run: before, it could become the startup disk) or came out,
 * and the timer then posts disk-inserted events. What was written is
 * flushed once writes have stopped for a second.
 */
static void media_poll(struct disk *d, struct ndrv_call *c, uint32_t timebase_hz)
{
	/* (until an application runs, the name holds whatever startup left there, 0xFF bytes with 8.5) */
	unsigned app = mem_ok(d->mem, LM_CUR_AP_NAME, 1, MEM_R) ? mem_r8(d->mem, LM_CUR_AP_NAME) : 0;
	bool ready = app >= 1 && app <= 31;
	if (d->shown && (!d->media || d->shown_gen != d->media_gen)) {
		d->shown = false;
		show_media(d, c->toc + d->layout.extra);
		if (d->log)
			printf("%s: drive %u is empty\n", drive_kind(d), d->part[0].drive_num);
	} else if (!d->shown && d->media && ready) {
		d->shown = true;
		d->shown_gen = d->media_gen;
		for (unsigned k = 0; k < d->partitions; k++) {
			d->part[k].mounted = d->part[k].ejected = false;
			d->part[k].next_post = 0;
		}
		show_media(d, c->toc + d->layout.extra);
		if (d->log)
			printf("%s: drive %u has a disc in it (the current application: \"%.*s\")\n", drive_kind(d),
			       d->part[0].drive_num, (int)app, (const char *)mem_ptr(d->mem, LM_CUR_AP_NAME + 1));
	}
	if (d->dirty && c->tb - d->written_tb >= timebase_hz)
		flush_later(d);
}

/*
 * Mac OS ejects a drive (Control 7), after taking its volume off line or
 * unmounting it: the disc comes out once none of its volumes is in use
 * (a CD with several partitions: the last of them), and the drives are
 * empty.
 */
static int32_t eject(struct disk *d, uint32_t pb, uint32_t data)
{
	int k = partition_of(d, pb);
	if (k < 0)
		return NO_SUCH_DRIVE_ERR;
	if (in_place(d, (unsigned)k)) {
		d->part[k].ejected = true;
		if (!disk_in_use(d)) {
			if (d->floppy || d->cdrom)
				printf("%s: Mac OS ejected %s\n", drive_kind(d), d->path);
			disk_eject(d);
			d->ejects++;
			d->shown = false;
		}
	}
	show_media(d, data);
	return NO_ERR;
}

/* The disc in a CD-ROM drive, as far as Mac OS knows (NULL: none) */
static const struct cdimage *disc_in(const struct disk *d)
{
	return !d->removable || media_shown(d) ? d->disc : NULL;
}

/* A CD-ROM drive: Apple's CD-ROM driver's calls (cdrom.c), its icons, ejecting its disc, the rest as the disks */
static int32_t cdrom_control(struct disk *d, uint32_t pb, uint32_t toc, uint64_t tb)
{
	uint32_t data = toc + d->layout.extra, p = pb + PB_CS_PARAM;
	int32_t err;
	switch (mem_r16(d->mem, pb + PB_CS_CODE)) {
	case 7:         /* Eject: a disc that can be swapped */
		return d->removable ? eject(d, pb, data) : CONTROL_ERR;
	case 21:        /* the drive's icon, and where it is (for Get Info) */
		mem_w32(d->mem, p, data + DRIVE_ICN);
		return NO_ERR;
	case 22:        /* the disc's icon */
		mem_w32(d->mem, p, data + MEDIA_ICN);
		return NO_ERR;
	case 23:        /* drive info, as Apple's CD-ROM driver gives it */
		mem_w32(d->mem, p, DRIVE_INFO_CDROM);
		return NO_ERR;
	}
	if (d->cd && cdrom_control_call(d->cd, disc_in(d), d->mem, pb, tb, &err))
		return err;
	return control(d, pb);
}

static int32_t cdrom_status(struct disk *d, uint32_t pb, uint32_t toc, uint64_t tb)
{
	struct mem *m = d->mem;
	uint32_t data = toc + d->layout.extra, p = pb + PB_CS_PARAM;
	int32_t err;
	if (mem_r16(m, pb + PB_CS_CODE) == 43) {        /* DriverGestalt: as a CD-ROM drive */
		uint32_t sel = mem_r32(m, p);
		if (sel == os_type("devt")) {
			mem_w32(m, p + 4, os_type("cdrm"));
		} else if (sel == os_type("intf")) {
			mem_w32(m, p + 4, os_type("scsi"));     /* (as with boot_gestalt: see status()) */
		} else if (sel == os_type("dvrf")) {
			mem_w32(m, p + 4, d->unit << 8);
		} else if (sel == os_type("ejec")) {
			mem_w32(m, p + 4, RESTART_DONT_EJECT | SHUT_DOWN_DONT_EJECT);
		} else if (sel == os_type("mics")) {
			mem_w32(m, p + 4, data + MEDIA_ICNS);
		} else if (sel == os_type("dics")) {
			mem_w32(m, p + 4, data + DRIVE_ICNS);
		} else if (sel == os_type("mnam")) {
			mem_w32(m, p + 4, data + DRIVE_WHERE);
		} else if (sel == os_type("minf")) {   /* the disc's size (512-byte blocks), and that it's a CD */
			int k = partition_of(d, pb);
			bool in = k >= 0 && disc_in(d) && (!d->removable || in_place(d, (unsigned)k));
			mem_w32(m, p + 4, in ? (uint32_t)(d->part[k].size / 512) : 0);
			mem_w32(m, p + 8, 512);
			mem_w16(m, p + 12, (uint16_t)(in ? MEDIA_CDROM : MEDIA_NONE));
		} else {
			return status(d, pb, toc);
		}
		return NO_ERR;
	}
	if (mem_r16(m, pb + PB_CS_CODE) == 8) {         /* DriveStatus: the disc in place is 1, as Apple's driver has it */
		int32_t err = status(d, pb, toc);
		int k = partition_of(d, pb);
		if (!err)
			mem_w8(m, p + 3, k >= 0 && disc_in(d) && (!d->removable || in_place(d, (unsigned)k)) ? 1 : 0);
		return err;
	}
	if (d->cd && cdrom_status_call(d->cd, disc_in(d), m, pb, tb, &err))
		return err;
	return status(d, pb, toc);
}

static int32_t floppy_control(struct disk *d, uint32_t pb, uint32_t toc)
{
	struct mem *m = d->mem;
	uint32_t data = toc + d->layout.extra, p = pb + PB_CS_PARAM;
	bool in = media_shown(d);

	switch (mem_r16(m, pb + PB_CS_CODE)) {
	case 1:         /* KillIO */
	case 8:         /* tag buffer (tags aren't kept) */
	case 9:         /* track cache */
		return NO_ERR;
	case 5:         /* Verify */
		return in ? NO_ERR : OFFLINE_ERR;
	case 6:         /* Format: the disk is erased (Mac OS then writes a new volume on it) */
		if (!in)
			return OFFLINE_ERR;
		if (d->read_only)
			return WRITE_PROTECTED_ERR;
		if (floppy_erase(d->fd, &d->image)) {
			fprintf(stderr, "%s: cannot erase it\n", d->path);
			return IO_ERR;
		}
		d->dirty = true;
		d->writes++;
		d->bytes_written += d->image.data_size;
		printf("floppy: Mac OS formatted %s\n", d->path);
		return NO_ERR;
	case 7:         /* Eject */
		return eject(d, pb, data);
	case 21:        /* the drive's icon, and where it is (for Get Info) */
		mem_w32(m, p, data + DRIVE_ICN);
		return NO_ERR;
	case 22:        /* the disk's icon */
		mem_w32(m, p, data + MEDIA_ICN);
		return NO_ERR;
	case 23:        /* drive info */
		mem_w32(m, p, DRIVE_INFO_SUPERDRIVE);
		return NO_ERR;
	case 43:        /* DriverConfigure */
		if (mem_r32(m, p) != os_type("flus"))
			return CONTROL_ERR;
		disk_flush(d);
		return NO_ERR;
	default:
		return CONTROL_ERR;
	}
}

/* The format list's entry for a disk of this many blocks: flags, sectors per track, tracks */
static void disk_format(uint32_t blocks, uint8_t *flags, uint8_t *sectors, uint16_t *tracks)
{
	static const struct { uint32_t blocks; uint8_t flags, sectors; } formats[] = {
		{ 800, FORMAT_TSS | 1, 0 },                             /* 400K GCR (sectors vary by zone) */
		{ 1600, FORMAT_TSS | 2, 0 },                            /* 800K GCR */
		{ 1440, FORMAT_TSS | 2, 9 },                            /* 720K MFM */
		{ 2880, FORMAT_TSS | FORMAT_HIGH_DENSITY | 2, 18 },     /* 1440K MFM */
		{ 5760, FORMAT_TSS | FORMAT_HIGH_DENSITY | 2, 36 },     /* 2880K MFM */
	};
	*flags = FORMAT_CURRENT;
	*sectors = 0;
	*tracks = 0;
	for (size_t k = 0; k < sizeof formats / sizeof formats[0]; k++)
		if (formats[k].blocks == blocks) {
			*flags |= formats[k].flags;
			*sectors = formats[k].sectors;
			*tracks = 80;
		}
}

static int32_t floppy_status(struct disk *d, uint32_t pb, uint32_t toc)
{
	struct mem *m = d->mem;
	uint32_t data = toc + d->layout.extra, p = pb + PB_CS_PARAM;
	bool in = media_shown(d);
	uint32_t blocks = in ? (uint32_t)(d->part[0].size / 512) : 0;

	switch (mem_r16(m, pb + PB_CS_CODE)) {
	case 6: {       /* format list: max entries, the list; just the disk's own format */
		uint32_t list = mem_r32(m, p + 2);
		uint8_t flags, sectors;
		uint16_t tracks;
		if (!in)
			return OFFLINE_ERR;
		if (mem_r16(m, p) < 1 || !guest_range_ok(m, list, 8, MEM_W))
			return PARAM_ERR;
		disk_format(blocks, &flags, &sectors, &tracks);
		mem_w32(m, list, blocks);
		mem_w8(m, list + 4, flags);
		mem_w8(m, list + 5, sectors);
		mem_w16(m, list + 6, tracks);
		mem_w16(m, p, 1);
		return NO_ERR;
	}
	case 43: {      /* DriverGestalt: as a floppy drive (other selectors as the disks) */
		uint32_t sel = mem_r32(m, p);
		if (sel == os_type("devt")) {
			mem_w32(m, p + 4, os_type("flop"));
		} else if (sel == os_type("ejec")) {
			mem_w32(m, p + 4, RESTART_DONT_EJECT | SHUT_DOWN_DONT_EJECT);
		} else if (sel == os_type("minf")) {
			mem_w32(m, p + 4, blocks);
			mem_w32(m, p + 8, 512);
			mem_w16(m, p + 12, (uint16_t)(in ? MEDIA_OVERWRITABLE : MEDIA_NONE));
		} else if (sel == os_type("mics")) {
			mem_w32(m, p + 4, data + MEDIA_ICNS);
		} else if (sel == os_type("dics")) {
			mem_w32(m, p + 4, data + DRIVE_ICNS);
		} else if (sel == os_type("mnam")) {
			mem_w32(m, p + 4, data + DRIVE_WHERE);
		} else if (sel == os_type("flus")) {
			mem_w8(m, p + 4, 1);                    /* can flush (DriverConfigure 'flus') */
			mem_w8(m, p + 5, d->dirty);             /* ... and has something to */
			mem_w16(m, p + 6, 0);
		} else {
			return status(d, pb, toc);
		}
		return NO_ERR;
	}
	default:
		return status(d, pb, toc);
	}
}

/*
 * A removable disk (the shared folder's volume): a disk drive whose disk
 * Mac OS ejects (Put Away, Eject), and which, like the CD-ROM drives and the
 * floppy drive, keeps it in at a restart and at shutdown, and gives its
 * icons (without them, Mac OS 8.5's Finder ejected a disk mounted after it
 * had put one away with its window open, as soon as it was mounted).
 */
static int32_t removable_control(struct disk *d, uint32_t pb, uint32_t toc)
{
	uint32_t data = toc + d->layout.extra;
	switch (mem_r16(d->mem, pb + PB_CS_CODE)) {
	case 7:         /* Eject */
		return eject(d, pb, data);
	case 21:        /* the drive's icon, and where it is (for Get Info) */
		mem_w32(d->mem, pb + PB_CS_PARAM, data + DRIVE_ICN);
		return NO_ERR;
	case 22:        /* the disk's icon */
		mem_w32(d->mem, pb + PB_CS_PARAM, data + MEDIA_ICN);
		return NO_ERR;
	default:
		return control(d, pb);
	}
}

static int32_t removable_status(struct disk *d, uint32_t pb, uint32_t toc)
{
	struct mem *m = d->mem;
	uint32_t data = toc + d->layout.extra, p = pb + PB_CS_PARAM, sel = mem_r32(m, p);
	if (mem_r16(m, pb + PB_CS_CODE) != 43)
		return status(d, pb, toc);
	if (sel == os_type("ejec"))
		mem_w32(m, p + 4, RESTART_DONT_EJECT | SHUT_DOWN_DONT_EJECT);
	else if (sel == os_type("mics"))
		mem_w32(m, p + 4, data + MEDIA_ICNS);
	else if (sel == os_type("dics"))
		mem_w32(m, p + 4, data + DRIVE_ICNS);
	else if (sel == os_type("mnam"))
		mem_w32(m, p + 4, data + DRIVE_WHERE);
	else
		return status(d, pb, toc);
	return NO_ERR;
}
