/*
 * Native block storage: a host file presented to Mac OS as one or more
 * drives. Like the display, Mac OS loads a generated NDRV for it from the
 * device tree; DoDriverIO is a host call, and on Initialize the driver puts
 * its drives in the drive queue so the Start Manager and File Manager can use
 * them. A file with an Apple partition map gives one drive per HFS
 * partition (as Apple's own disk drivers do); otherwise the whole file is
 * one drive.
 *
 * Drives with removable media are too, the floppy drive (see
 * disk_open_floppy()) and CD-ROM drives whose discs can be swapped (see
 * disk_open_cdrom()): images go in and come out while the machine runs,
 * and Mac OS ejects them through the driver.
 *
 * CD-ROM drives (`cdrom`, swappable or not) answer as Apple's CD-ROM driver
 * does (cdrom.h): DriverGestalt 'devt' 'cdrm', the disc's table of contents,
 * playing and reading audio, a CD-ROM drive's icons. Their images are plain
 * (2048-byte sectors), compressed (UDIF, NDIF) or have tracks (cue sheets,
 * Nero, Alcohol, CloneCD, CHD: cdimage.h), whose data track Mac OS mounts; a
 * disc of audio alone has a drive whose reads fail. Disks and floppies may be
 * compressed images too (dmg.h), read-only.
 */
#ifndef BLUE_DISK_H
#define BLUE_DISK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cdimage.h"
#include "cdrom.h"
#include "floppy.h"
#include "mem.h"
#include "ndrv.h"

#define DISK_MAX_PARTITIONS 8

/* A drive whose blocks come from code rather than a file (a shared folder): one writable volume */
struct disk_backend {
	const char *name;               /* for messages */
	void *ctx;
	uint64_t size;                  /* bytes */
	int (*read)(void *ctx, void *buf, size_t len, uint64_t at);             /* 0, or -1 */
	int (*write)(void *ctx, const void *buf, size_t len, uint64_t at);
};

struct disk_partition {
	uint64_t offset, size;          /* bytes */
	unsigned map_entry;             /* its entry in the partition map (from 1), 0 without a map */
	char name[33];
	uint16_t drive_num;             /* 0 until queued */
	bool mounted;                   /* the File Manager has read its MDB */
	uint64_t next_post;             /* timebase of the next disk-inserted event, 0: now */
	bool ejected;                   /* (removable) Mac OS ejected this drive, the disc staying for another's
					 * volume in use */
};

struct disk {
	struct mem *mem;
	const char *path;
	int fd;
	const struct disk_backend *backend;     /* instead of the file, if set */
	uint64_t size;                  /* bytes */
	bool read_only;
	bool cdrom;                     /* report as a CD-ROM */
	struct disk_partition part[DISK_MAX_PARTITIONS];
	unsigned partitions;
	uint16_t ref_num;
	unsigned long calls, reads, writes;
	uint64_t bytes_read, bytes_written;
	uint64_t io_ns;                 /* the time the Mac waited for those reads and writes */
	bool log;
	/*
	 * For ROM files with parcels: the DriverGestalt answers that tie the
	 * drives to the node in the device tree ('nmrg', 'intf', 'dvrf', 'ofpt'),
	 * by which Mac OS 9.1's StartLib finds the drive /chosen's bootpath names
	 * (see status()). `unit` is the node's unit address, its PCI device.
	 */
	bool boot_gestalt;
	unsigned unit;
	struct ndrv_layout layout;
	/*
	 * Removable media (`removable`): the floppy drive (`floppy`, one drive),
	 * and swappable CD-ROM drives (one drive per partition of the disc in
	 * at startup, at least one). The image is in it (`media`, host side) or
	 * not. The driver's timer tells Mac OS (`shown`, in the drives' flags)
	 * and posts disk-inserted events; of an image put in while the machine
	 * runs, only once applications run, so that it is never the startup disk
	 * (a CD in at startup may be).
	 */
	bool removable, floppy;
	bool media, shown;
	unsigned media_gen, shown_gen;  /* (an image put in after another before Mac OS saw that one go) */
	unsigned media_parts;           /* the drives the image has partitions for (the others are empty) */
	struct floppy_image image;
	char media_path[1024];
	/* a CD-ROM drive's: the disc's tracks (its data through disc_data for a cue sheet), the drive's state */
	struct cdimage *disc;
	struct disk_backend disc_data;
	struct cdrom *cd;               /* (made at the driver's first call) */
	/* a compressed image's (a disk's or a floppy's, read-only): read through packed_data */
	struct dmg *packed;
	struct disk_backend packed_data;
	bool dirty;                     /* written since last flushed (and a DC42 image's checksums worked out) */
	uint64_t written_tb;            /* ... last, at this timebase */
	unsigned long ejects;           /* by Mac OS */
};

/*
 * Opens the backing file and reads its partition map; returns 0 on success.
 * A CD (`cdrom`, then read-only) may be any image cdimage.h reads; a
 * compressed image (dmg.h) is read-only.
 */
int disk_open(struct disk *d, struct mem *mem, const char *path, bool read_only, bool cdrom);

/*
 * Reads `len` bytes at `at` of a partition's (a `struct disk_reader`):
 * the image's data, whatever it's in (for hfsread_open_with()). 0, or -1.
 */
struct disk_reader {
	const struct disk *d;
	unsigned part;
};
int disk_read(void *reader, void *buf, size_t len, uint64_t at);
void disk_close(struct disk *d);

/* Attaches a drive whose blocks come from `b`; returns 0 on success. */
int disk_open_backend(struct disk *d, struct mem *mem, const struct disk_backend *b);

/* Whether a partition starts with boot blocks (what the Start Manager looks for) */
bool disk_bootable(const struct disk *d, unsigned part);

/*
 * The biggest disk Blue makes, or makes a disk into: 2^28 blocks of 512
 * bytes (128 GB), as far as an ATA drive's 28-bit block addresses reached
 * in Mac OS 9's day.
 */
#define DISK_MAX_SIZE (1ull << 37)
#define DISK_MIN_HFSPLUS (20u << 20)    /* an HFS+ disk: its volume (8 MB on) and its wrapper (8 MB) */

/*
 * Creates a (sparse) image of `size` bytes holding an empty volume: HFS+
 * (Mac OS Extended, DISK_MIN_HFSPLUS on) with `extended`, in an HFS
 * wrapper as Mac OS 9 makes them (hfs.h: Mac OS 9 starts up only from
 * those), else HFS. Returns 0 on success.
 */
int disk_create(const char *path, uint64_t size, const char *volume_name, bool extended);

/*
 * Makes the disk image at `path` `size` bytes (at most DISK_MAX_SIZE), and
 * its volume as big: an HFS+ volume, filling the image or the last
 * partition of its Apple partition map (Apple_Free partitions after it
 * go). With `check_only`, nothing changes: whether it could. Returns 0, or
 * -1 with why not in `why` (a clause: "it's ...", "its volume ...").
 */
int disk_grow(const char *path, uint64_t size, bool check_only, char *why, size_t len);

/*
 * Puts the Mac OS Extended (HFS+) volume filling the disk image at `path`
 * in an HFS wrapper, so that Mac OS 9 starts up from it (hfs.h): the image
 * is made again, the volume HFS_WRAPPER_OFFSET into it, and a little
 * bigger for that; its boot blocks go to the wrapper's. Returns 0, or -1
 * with why not in `why` (as disk_grow()'s).
 */
int disk_wrap(const char *path, char *why, size_t len);

/*
 * Brings the HFS wrapper of the disk (or partition) of `size` bytes at
 * `base` in `fd` up to date, if it's Blue's (hfs.h): named as its HFS+
 * volume is, with the System file its System Folder calls for (Mac OS
 * having installed or changed that). Returns 1 if it changed it, 0 if
 * not, -1 if it can't.
 */
int disk_wrapper_refresh(int fd, uint64_t base, uint64_t size);

/*
 * The same disk's wrapper, while its HFS+ volume has no System Folder (a
 * new disk, Mac OS not yet installed on it): given the System file Mac OS
 * starts up with (`system`, its resource fork: the installer CD's), its
 * System file and boot blocks are made from that, as a Mac running that
 * System has them. The Mac OS installer's disk check (Disk First Aid's)
 * finds a wrapper without a System file damaged ("Problems were found on
 * the disk ..., but the disk cannot be fixed now"). Returns 1 if it wrote
 * them, 0 if not (not Blue's wrapper, or it has a System file already), -1
 * if it can't.
 */
int disk_wrapper_fill(int fd, uint64_t base, uint64_t size, const uint8_t *system, size_t len);

size_t disk_build_ndrv(struct disk *d, uint8_t *out, size_t size, uint32_t hostcall);

/*
 * Runs the driver for one host call: DoDriverIO (entry 0), its timer (entry
 * 1), or their resumption after a callout. `timebase_hz` paces the timer.
 */
void disk_driver_call(struct disk *d, struct ndrv_call *c, uint32_t timebase_hz);

/*
 * The floppy drive, empty: a drive whose disk comes and goes. Its driver
 * (disk_build_ndrv()) is for a node named "blue,floppy", answers as a
 * floppy drive (icons, format list, DriverGestalt 'devt' 'flop'), and
 * ejects when Mac OS asks (Put Away, Eject), which empties the drive.
 */
void disk_open_floppy(struct disk *d, struct mem *mem);

/*
 * A CD-ROM drive whose discs can be swapped, with the image at `path` in
 * it (NULL: empty), shown to Mac OS at once. It answers as the disks do
 * (it looks like one), but says its disc is ejectable, and Mac OS ejects it
 * through the driver; the disc comes out once none of its volumes is in use.
 * Returns 0, or -1 (having said why).
 */
int disk_open_cdrom(struct disk *d, struct mem *mem, const char *path);

/*
 * A disk drive whose disk comes and goes (the shared folder's), with the
 * volume `b` in it (NULL: empty), shown to Mac OS at once: writable,
 * ejectable, a disk that stays in at a restart and at shutdown. Mac OS
 * ejects it through the driver (Put Away, Eject), and
 * disk_insert_backend() puts one in again (a second later, Mac OS sees it
 * go in and mounts it).
 */
void disk_open_removable(struct disk *d, struct mem *mem, const struct disk_backend *b);
void disk_insert_backend(struct disk *d, const struct disk_backend *b);

/*
 * Puts an image in the drive (taking out the one in it, if any): read-only
 * if the file can't be written (a CD always). Returns 0, or -1 with the
 * reason in `why` (the drive is left as it was).
 */
int disk_insert(struct disk *d, const char *path, char *why, size_t len);

/* Whether an image would go in a CD-ROM drive: 0, or -1 with the reason in `why` */
int disk_check_cd(const char *path, char *why, size_t len);

/* Takes the image out, host side (what was written is flushed); Mac OS learns of it from the driver's timer. */
void disk_eject(struct disk *d);

/* Writes what's pending: a DC42 image's checksums, and the file to its disk. */
void disk_flush(struct disk *d);

/* Whether Mac OS has a volume on the drive (one of its drives) mounted, so that only it can eject it */
bool disk_in_use(const struct disk *d);

/*
 * ... or has one of the drive's volumes at all: mounted, or off line (as
 * Eject leaves a volume that wasn't unmounted, Mac OS asking for its disk
 * when it's needed again)
 */
bool disk_volume_held(const struct disk *d);

/*
 * The files Mac OS has open on the volume of the drive's first (or only)
 * drive, but for those the volume keeps open itself (its B-trees, the
 * desktop database): 0 if it isn't mounted.
 */
unsigned disk_files_open(const struct disk *d);

#endif
