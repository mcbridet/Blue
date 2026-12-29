/*
 * Creates HFS volumes, laid out the way Mac OS's Disk Initialization
 * package does it (Inside Macintosh: Files, "Data Organization on Volumes"):
 * boot blocks, master directory block, volume bitmap, then the extents
 * overflow and catalog B-trees, and the alternate MDB near the end. A
 * volume may start out with files and folders, each fork in one extent.
 */
#ifndef BLUE_HFS_H
#define BLUE_HFS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HFS_MAX_NAME 27                 /* a volume's name */
#define HFS_MAX_FILE_NAME 31
#define HFS_FIRST_ID 16u                /* the first catalog node ID for files and folders (the root's is 2) */
#define HFS_UNMOUNTED 0x0100u           /* MDB attributes: the volume was put away cleanly */
#define HFS_MAX_FORK 0x7FFFFFFFu

struct hfs_file {
	const char *name;               /* 1-31 characters of Mac OS Roman, no colons */
	uint32_t type, creator;
	uint16_t finder_flags;
	int16_t v, h;                   /* icon position in the folder's window */
	const uint8_t *data, *rsrc;     /* the forks */
	uint32_t data_len, rsrc_len;
};

/*
 * Formats `size` bytes of the open file `fd` (from offset 0), with `nfiles`
 * files in the root folder. If one is HFS_VOLUME_ICON (its resource fork
 * holding a custom icon), the Finder shows that as the volume's icon.
 * Returns 0 on success.
 */
#define HFS_VOLUME_ICON "Icon\r"
int hfs_format(int fd, uint64_t size, const char *name, uint32_t mac_time, const struct hfs_file *files,
	       unsigned nfiles);

/* An entry of a volume being laid out: a folder or a file */
struct hfs_entry {
	uint8_t name[32];               /* a Pascal string of Mac OS Roman: 1-31 characters (the root's, the
					 * volume's name: 1-27), no colons */
	unsigned parent;                /* the folder it's in, an earlier entry (the root's: 0, itself) */
	bool folder;
	uint8_t finder[32];             /* FInfo and FXInfo (DInfo and DXInfo for a folder) */
	uint32_t created, modified;     /* Mac OS times */
	uint32_t data_len, rsrc_len;    /* a file's forks, at most HFS_MAX_FORK bytes */
	uint32_t id;                    /* catalog node ID, at least HFS_FIRST_ID; 0: hfs_build() gives it the
					 * next after the highest given, in order (entry k: 15 + k if none is) */
	/* set by hfs_build(): */
	uint32_t data_start, rsrc_start; /* each fork's first allocation block (one extent each; 0 if empty) */
};

/* A laid-out volume: its metadata, and where the forks' data goes */
struct hfs_layout {
	uint64_t size;                  /* bytes */
	uint32_t block_size;            /* allocation block size */
	uint64_t first_block;           /* the offset of allocation block 0 */
	uint8_t *meta;                  /* the volume's first meta_len bytes (malloc'd): boot blocks (none), the
					 * MDB, the bitmap and the B-trees */
	size_t meta_len;
	uint8_t mdb[512];               /* the MDB, as at 1024 and at size - 1024 (the alternate) */
	uint32_t blocks, free_blocks;
};

/*
 * Lays out a volume holding entries[0..n-1], entry 0 being the root folder:
 * `size` bytes, or with size 0 as small as the entries allow with `free`
 * bytes free. Entry k's data fork goes at first_block + data_start *
 * block_size, and likewise its resource fork. Returns 0, or -1 if two
 * names in a folder are the same to Mac OS, a name is invalid, or it can't
 * all fit (HFS has at most 65535 allocation blocks). hfs_layout_free()
 * frees `meta`.
 */
int hfs_build(struct hfs_layout *l, struct hfs_entry *entries, unsigned n, uint64_t size, uint64_t free_bytes,
	      uint32_t mac_time);
void hfs_layout_free(struct hfs_layout *l);

/*
 * The HFS wrapper Mac OS 8.1 to 9 put around an HFS+ volume (Technical Note
 * TN1150), which they need to start up from it: an HFS volume,
 * software-locked, whose allocation blocks after its own files, recorded
 * as its bad blocks, are the HFS+ volume (embedded in it) to Mac OS, and
 * to a Mac OS without HFS+ a locked, full volume. Its own files are a
 * System file, whose 'boot' resource the Start Manager runs to mount the
 * HFS+ volume (that, and a few resources it uses, from the startup System
 * file's: hfs_wrapper_system()), and an empty Finder; or, while the HFS+
 * volume has no System Folder, none (a disk just made) or the System file
 * Mac OS started up with (disk_wrapper_fill()).
 *
 * On a disk of `size` bytes with the HFS+ volume `offset` bytes in,
 * hfs_wrapper_fit() says how big the HFS+ volume is (whole allocation
 * blocks of the wrapper's, up to the alternate MDB at the end), or 0 if it
 * doesn't fit. HFS_WRAPPER_OFFSET leaves room for the wrapper of a disk of
 * any size up to 128 GB, so that it can be laid out again, the volume
 * staying where it is, as the disk grows. hfs_wrapper_write() writes it at
 * `base` in `fd` (the disk's start, or its partition's), but not the boot
 * blocks: named `name` (a Pascal string), made at `created`, changed at
 * `now` (Mac OS times), with the System file's resource fork (at most
 * HFS_WRAPPER_ROOM bytes) if `system_len`. 0 on success.
 * hfs_wrapper_ours() says whether the wrapper whose MDB is `mdb`, of a
 * disk (or partition) of `size` bytes, is one hfs_wrapper_write() made,
 * and where its HFS+ volume is.
 */
#define HFS_WRAPPER_OFFSET 0x800000u    /* 8 MB */
#define HFS_WRAPPER_ROOM 0x10000u
uint64_t hfs_wrapper_fit(uint64_t size, uint64_t offset);
int hfs_wrapper_write(int fd, uint64_t base, uint64_t size, uint64_t offset, const uint8_t *name, uint32_t created,
		      uint32_t now, const uint8_t *system, size_t system_len);
bool hfs_wrapper_ours(const uint8_t *mdb, uint64_t size, uint64_t *offset);

/*
 * The wrapper's System file's resource fork, made from the startup System
 * file's (`system`): its size, or 0. And the boot blocks (1024 bytes),
 * which Mac OS makes from it too. Of that, it needs only the resource map
 * and the data of the resources hfs_wrapper_wants().
 */
size_t hfs_wrapper_system(const uint8_t *system, size_t len, uint8_t *out, size_t size, uint8_t *boot_blocks);
bool hfs_wrapper_wants(uint32_t type, int16_t id);

/*
 * The catalog's order of names (Pascal strings' characters): Mac OS's
 * RelString without regard to case, but with regard to diacritical marks.
 */
int hfs_compare_names(const uint8_t *a, size_t alen, const uint8_t *b, size_t blen);

/* Mac OS Roman characters 0x80-0xFF in Unicode */
extern const uint16_t hfs_mac_roman[128];

/*
 * A name in UTF-8 (precomposed or decomposed) in Mac OS Roman: characters
 * it lacks become '_' (combining marks it can't combine are dropped).
 * Writes at most `max` characters, and returns how many there were in all.
 */
size_t hfs_from_utf8(const char *s, uint8_t *out, size_t max);

/* Mac OS Roman in UTF-8 (precomposed), NUL-terminated as far as `len` allows. Returns its length. */
size_t hfs_to_utf8(const uint8_t *s, size_t n, char *out, size_t len);

/*
 * Mac OS Roman in UTF-16, decomposed as HFS+ names are (TN1150: a letter
 * with a mark is the letter, then the combining mark). Writes at most `max`
 * units, and returns how many there were in all.
 */
size_t hfs_to_unicode(const uint8_t *s, size_t n, uint16_t *out, size_t max);

/* Seconds since 1904-01-01 in local time, as Mac OS counts dates ($SOURCE_DATE_EPOCH if set). */
uint32_t hfs_mac_time_now(void);

/* The time now, in Unix time ($SOURCE_DATE_EPOCH if set) */
int64_t hfs_unix_now(void);

/* A Unix time as Mac OS counts it (local time, from 1904), and back */
uint32_t hfs_mac_time(int64_t unix_time);
int64_t hfs_unix_time(uint32_t mac_time);

#endif
