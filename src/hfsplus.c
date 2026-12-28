#include "hfsplus.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "be.h"
#include "hfs.h"

#define MAC_EPOCH 2082844800            /* 1904-01-01 in Unix time */
#define SIG_PLUS 0x482Bu                /* 'H+' */
#define SIG_X 0x4858u                   /* 'HX': HFSX, case-sensitive (Mac OS X's) */
#define VERSION_PLUS 4u
#define VH_OFFSET 1024u                 /* the volume header, after the boot blocks; the alternate at the end - 1024 */
#define VH_SIZE 512u
#define BLOCK 4096u                     /* allocation block size, as Mac OS's Drive Setup gives */
#define NODE 4096u                      /* B-tree node size */
#define FIRST_ID 16u
#define ROOT_PAR_ID 1u
#define ROOT_DIR_ID 2u

/* the volume header */
enum {
	VH_SIG = 0, VH_VERSION = 2, VH_ATTRIBUTES = 4, VH_LAST_MOUNTED = 8, VH_CREATE = 16, VH_MODIFY = 20,
	VH_CHECKED = 28, VH_BLOCK_SIZE = 40, VH_TOTAL = 44, VH_FREE = 48, VH_NEXT_ALLOC = 52, VH_RSRC_CLUMP = 56,
	VH_DATA_CLUMP = 60, VH_NEXT_ID = 64, VH_WRITE_COUNT = 68, VH_ENCODINGS = 72, VH_ALLOCATION = 112,
	VH_EXTENTS = 192, VH_CATALOG = 272,
};
/* ... its fork data */
enum { FORK_LOGICAL = 0, FORK_CLUMP = 8, FORK_BLOCKS = 12, FORK_EXTENTS = 16, FORK_EXTENT_COUNT = 8 };
/* ... its attributes */
#define ATTR_UNMOUNTED 0x0100u          /* put away cleanly */
#define ATTR_INCONSISTENT 0x0800u
#define ATTR_JOURNALED 0x2000u
#define LAST_MOUNTED_8_10 0x382E3130u   /* '8.10': Mac OS 8.1 and later */

/* B-trees: the header record's attributes, the node kinds */
#define BT_BIG_KEYS 2u
#define BT_VARIABLE_INDEX_KEYS 4u
#define EXTENTS_KEY_MAX 10u
#define CATALOG_KEY_MAX 516u
#define NODE_LEAF 0xFFu
#define NODE_HEADER 1u
#define HEADER_MAP 248u                 /* the header node's map record (after the header and user data records) */

/* catalog records */
#define FOLDER_RECORD 1u
#define FOLDER_THREAD_RECORD 3u
#define FOLDER_RECORD_SIZE 88u

static uint32_t blocks_for(uint64_t bytes, uint32_t block_size)
{
	return (uint32_t)((bytes + block_size - 1) / block_size);
}

static int write_at(int fd, const void *p, size_t n, uint64_t at)
{
	return pwrite(fd, p, n, (off_t)at) == (ssize_t)n ? 0 : -1;
}

static void put_fork(uint8_t *f, uint64_t logical, uint32_t clump, uint32_t start, uint32_t blocks)
{
	put_be64(f + FORK_LOGICAL, logical);
	put_be32(f + FORK_CLUMP, clump);
	put_be32(f + FORK_BLOCKS, blocks);
	put_be32(f + FORK_EXTENTS, start);
	put_be32(f + FORK_EXTENTS + 4, blocks);
}

/* A B-tree's header node: `nodes` in all, the first `used` in use */
static void header_node(uint8_t *node, unsigned depth, uint32_t root, uint32_t leaf_records, uint32_t leaf,
			uint16_t max_key, uint32_t nodes, uint32_t used, uint32_t attributes)
{
	memset(node, 0, NODE);
	node[8] = NODE_HEADER;
	put_be16(node + 10, 3);
	uint8_t *h = node + 14;
	put_be16(h + 0, (uint16_t)depth);
	put_be32(h + 2, root);
	put_be32(h + 6, leaf_records);
	put_be32(h + 10, leaf);                 /* first leaf */
	put_be32(h + 14, leaf);                 /* last leaf */
	put_be16(h + 18, NODE);
	put_be16(h + 20, max_key);
	put_be32(h + 22, nodes);
	put_be32(h + 26, nodes - used);
	put_be32(h + 32, nodes * NODE);         /* clump size */
	put_be32(h + 38, attributes);
	for (uint32_t k = 0; k < used; k++)
		node[HEADER_MAP + k / 8] |= (uint8_t)(0x80u >> (k % 8));
	put_be16(node + NODE - 2, 14);
	put_be16(node + NODE - 4, 14 + 106);
	put_be16(node + NODE - 6, HEADER_MAP);
	put_be16(node + NODE - 8, NODE - 8);
}

static size_t catalog_key(uint8_t *p, uint32_t parent, const uint16_t *name, size_t len)
{
	put_be16(p, (uint16_t)(6 + 2 * len));
	put_be32(p + 2, parent);
	put_be16(p + 6, (uint16_t)len);
	for (size_t k = 0; k < len; k++)
		put_be16(p + 8 + 2 * k, name[k]);
	return 8 + 2 * len;
}

/* The catalog's one leaf: the root folder's record, and its thread */
static void root_leaf(uint8_t *node, const uint16_t *name, size_t len, uint32_t gmt)
{
	memset(node, 0, NODE);
	node[8] = NODE_LEAF;
	node[9] = 1;                            /* height */
	put_be16(node + 10, 2);
	size_t at = 14;
	put_be16(node + NODE - 2, (uint16_t)at);
	at += catalog_key(node + at, ROOT_PAR_ID, name, len);
	uint8_t *f = node + at;
	put_be16(f + 0, FOLDER_RECORD);
	put_be32(f + 8, ROOT_DIR_ID);
	put_be32(f + 12, gmt);                  /* created */
	put_be32(f + 16, gmt);                  /* content modified */
	put_be32(f + 20, gmt);                  /* attributes modified */
	put_be32(f + 24, gmt);                  /* accessed */
	at += FOLDER_RECORD_SIZE;
	put_be16(node + NODE - 4, (uint16_t)at);
	at += catalog_key(node + at, ROOT_DIR_ID, NULL, 0);
	uint8_t *t = node + at;
	put_be16(t + 0, FOLDER_THREAD_RECORD);
	put_be32(t + 4, ROOT_PAR_ID);
	put_be16(t + 8, (uint16_t)len);
	for (size_t k = 0; k < len; k++)
		put_be16(t + 10 + 2 * k, name[k]);
	at += 10 + 2 * len;
	put_be16(node + NODE - 6, (uint16_t)at);
}

static void set_bit(uint8_t *map, uint32_t block)
{
	map[block / 8] |= (uint8_t)(0x80u >> (block % 8));
}

static void clear_bit(uint8_t *map, uint32_t block)
{
	map[block / 8] &= (uint8_t)~(0x80u >> (block % 8));
}

static bool bit(const uint8_t *map, uint32_t block)
{
	return map[block / 8] & (0x80u >> (block % 8));
}

int hfsplus_format(int fd, uint64_t offset, uint64_t size, const char *name, int64_t unix_time)
{
	uint8_t roman[HFS_MAX_NAME + 1];
	size_t n = hfs_from_utf8(name, roman, sizeof roman);
	uint16_t uname[2 * HFS_MAX_NAME];
	if (!n || n > HFS_MAX_NAME || memchr(roman, ':', n))
		return -1;
	size_t ulen = hfs_to_unicode(roman, n, uname, sizeof uname / sizeof uname[0]);
	size &= ~(uint64_t)511;
	if (size < HFSPLUS_MIN_SIZE || size / BLOCK > UINT32_MAX)
		return -1;
	uint32_t local = hfs_mac_time(unix_time), gmt = (uint32_t)(unix_time + MAC_EPOCH);

	/* the layout: the volume header in block 0, then the allocation file, the B-trees, and the last block */
	uint32_t total = (uint32_t)(size / BLOCK);
	uint32_t alloc_blocks = blocks_for((total + 7) / 8, BLOCK);
	uint32_t ext_nodes = size < (1ull << 30) ? 64 : 256;
	uint32_t cat_nodes = size < (1ull << 30) ? 256 : size < (16ull << 30) ? 1024 : 2048;
	uint32_t ext_blocks = ext_nodes * (NODE / BLOCK), cat_blocks = cat_nodes * (NODE / BLOCK);
	uint32_t ext_start = 1 + alloc_blocks, cat_start = ext_start + ext_blocks, next = cat_start + cat_blocks;
	uint64_t alt_block = (size - VH_OFFSET) / BLOCK;
	bool alt_in = alt_block < total;
	if (next >= total - (alt_in ? 1 : 0))
		return -1;

	size_t alloc_len = (size_t)alloc_blocks * BLOCK, ext_len = (size_t)ext_blocks * BLOCK,
	       cat_len = (size_t)cat_blocks * BLOCK;
	uint8_t *map = calloc(1, alloc_len), *ext = calloc(1, ext_len), *cat = calloc(1, cat_len);
	int rc = -1;
	if (!map || !ext || !cat)
		goto out;
	for (uint32_t k = 0; k < next; k++)
		set_bit(map, k);
	if (alt_in)
		set_bit(map, (uint32_t)alt_block);
	header_node(ext, 0, 0, 0, 0, EXTENTS_KEY_MAX, ext_nodes, 1, BT_BIG_KEYS);
	header_node(cat, 1, 1, 2, 1, CATALOG_KEY_MAX, cat_nodes, 2, BT_BIG_KEYS | BT_VARIABLE_INDEX_KEYS);
	root_leaf(cat + NODE, uname, ulen, gmt);

	uint8_t head[VH_OFFSET + VH_SIZE] = { 0 }, *vh = head + VH_OFFSET;     /* (boot blocks: none yet) */
	put_be16(vh + VH_SIG, SIG_PLUS);
	put_be16(vh + VH_VERSION, VERSION_PLUS);
	put_be32(vh + VH_ATTRIBUTES, ATTR_UNMOUNTED);
	put_be32(vh + VH_LAST_MOUNTED, LAST_MOUNTED_8_10);
	put_be32(vh + VH_CREATE, local);        /* (the one date in local time) */
	put_be32(vh + VH_MODIFY, gmt);
	put_be32(vh + VH_CHECKED, gmt);
	put_be32(vh + VH_BLOCK_SIZE, BLOCK);
	put_be32(vh + VH_TOTAL, total);
	put_be32(vh + VH_FREE, total - next - (alt_in ? 1 : 0));
	put_be32(vh + VH_NEXT_ALLOC, next);
	put_be32(vh + VH_RSRC_CLUMP, 16 * BLOCK);
	put_be32(vh + VH_DATA_CLUMP, 16 * BLOCK);
	put_be32(vh + VH_NEXT_ID, FIRST_ID);
	put_be64(vh + VH_ENCODINGS, 1);         /* Mac OS Roman's names */
	put_fork(vh + VH_ALLOCATION, alloc_len, (uint32_t)alloc_len, 1, alloc_blocks);
	put_fork(vh + VH_EXTENTS, ext_len, (uint32_t)ext_len, ext_start, ext_blocks);
	put_fork(vh + VH_CATALOG, cat_len, (uint32_t)cat_len, cat_start, cat_blocks);

	if (!write_at(fd, head, sizeof head, offset) && !write_at(fd, map, alloc_len, offset + BLOCK) &&
	    !write_at(fd, ext, ext_len, offset + (uint64_t)ext_start * BLOCK) &&
	    !write_at(fd, cat, cat_len, offset + (uint64_t)cat_start * BLOCK) &&
	    !write_at(fd, vh, VH_SIZE, offset + size - VH_OFFSET))
		rc = 0;
out:
	free(map);
	free(ext);
	free(cat);
	return rc;
}

static int say(char *why, size_t len, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(why, len, fmt, ap);
	va_end(ap);
	return -1;
}

int hfsplus_grow(int fd, uint64_t offset, uint64_t old_size, uint64_t new_size, bool check_only, int64_t unix_time,
		 char *why, size_t len)
{
	uint8_t vh[VH_SIZE], alt[VH_SIZE];
	if (old_size < 2 * VH_OFFSET || pread(fd, vh, sizeof vh, (off_t)(offset + VH_OFFSET)) != (ssize_t)sizeof vh)
		return say(why, len, "its volume can't be read");
	if (be16(vh + VH_SIG) == SIG_X)
		return say(why, len, "its volume is case-sensitive HFS+ (HFSX), which Mac OS doesn't use");
	if (be16(vh + VH_SIG) != SIG_PLUS || be16(vh + VH_VERSION) != VERSION_PLUS)
		return say(why, len, "its volume isn't Mac OS Extended (HFS+)");
	uint32_t attributes = be32(vh + VH_ATTRIBUTES);
	if (attributes & ATTR_JOURNALED)
		return say(why, len, "its volume is journaled (as Mac OS X makes them): turn journaling off first");
	if (!(attributes & ATTR_UNMOUNTED) || (attributes & ATTR_INCONSISTENT))
		return say(why, len, "its volume wasn't put away cleanly: start Mac OS with it, and shut down, first");
	uint32_t bs = be32(vh + VH_BLOCK_SIZE), total = be32(vh + VH_TOTAL);
	if (bs < 512 || (bs & (bs - 1)) || (uint64_t)total * bs > old_size || be32(vh + VH_FREE) > total)
		return say(why, len, "its volume is damaged");
	if (pread(fd, alt, sizeof alt, (off_t)(offset + old_size - VH_OFFSET)) != (ssize_t)sizeof alt ||
	    be16(alt + VH_SIG) != SIG_PLUS)
		return say(why, len, "its volume doesn't end where its disk does");
	uint64_t new_total64 = new_size / bs;
	if (new_total64 > UINT32_MAX)
		return say(why, len, "its volume's allocation blocks (%u bytes) are too small for that size", bs);
	uint32_t new_total = (uint32_t)new_total64;
	if (new_total <= total)
		return say(why, len, "that's no bigger by a whole allocation block (%u bytes)", bs);

	/* the allocation file: in at most 8 extents (none in the extents overflow file), and long enough */
	uint8_t *af = vh + VH_ALLOCATION;
	uint32_t af_blocks = be32(af + FORK_BLOCKS), sum = 0;
	unsigned extents = 0;
	for (; extents < FORK_EXTENT_COUNT; extents++) {
		uint32_t count = be32(af + FORK_EXTENTS + 8 * extents + 4);
		if (!count)
			break;
		if (be32(af + FORK_EXTENTS + 8 * extents) + (uint64_t)count > total)
			return say(why, len, "its volume is damaged");
		sum += count;
	}
	if (sum != af_blocks)
		return say(why, len, "its volume's allocation file is in too many pieces to grow");
	uint64_t need = ((uint64_t)new_total + 7) / 8, have = (uint64_t)af_blocks * bs;
	if (have < ((uint64_t)total + 7) / 8)
		return say(why, len, "its volume is damaged");
	uint32_t extra = need > have ? blocks_for(need - have, bs) : 0;
	if (extra && extents == FORK_EXTENT_COUNT)
		return say(why, len, "its volume's allocation file is in too many pieces to grow");
	uint64_t old_alt = (old_size - VH_OFFSET) / bs, new_alt = (new_size - VH_OFFSET) / bs;
	bool old_alt_in = old_alt < total, new_alt_in = new_alt < new_total;
	if ((uint64_t)total + extra > (new_alt_in ? new_alt : new_total))
		return say(why, len, "that's too little bigger");
	if (check_only)
		return 0;

	size_t map_len = (size_t)(af_blocks + extra) * bs;
	uint8_t *map = calloc(1, map_len);
	if (!map)
		return say(why, len, "there's no memory for it");
	if (extra) {
		put_be32(af + FORK_EXTENTS + 8 * extents, total);
		put_be32(af + FORK_EXTENTS + 8 * extents + 4, extra);
		extents++;
	}
	size_t at = 0;
	for (unsigned k = 0; k < extents; k++) {
		uint32_t start = be32(af + FORK_EXTENTS + 8 * k), count = be32(af + FORK_EXTENTS + 8 * k + 4);
		if (k < extents - (extra ? 1 : 0) &&
		    pread(fd, map + at, (size_t)count * bs, (off_t)(offset + (uint64_t)start * bs)) != (ssize_t)count * bs) {
			free(map);
			return say(why, len, "its volume can't be read");
		}
		at += (size_t)count * bs;
	}
	for (uint32_t b = total; b < new_total; b++)
		clear_bit(map, b);
	if (old_alt_in)
		clear_bit(map, (uint32_t)old_alt);
	for (uint32_t k = 0; k < extra; k++)
		set_bit(map, total + k);
	if (new_alt_in)
		set_bit(map, (uint32_t)new_alt);
	uint32_t free_blocks = 0;
	for (uint32_t b = 0; b < new_total; b++)
		free_blocks += !bit(map, b);

	put_be32(vh + VH_TOTAL, new_total);
	put_be32(vh + VH_FREE, free_blocks);
	put_be32(af + FORK_BLOCKS, af_blocks + extra);
	if (extra || be64(af + FORK_LOGICAL) < need)
		put_be64(af + FORK_LOGICAL, (uint64_t)(af_blocks + extra) * bs);
	put_be32(vh + VH_MODIFY, (uint32_t)(unix_time + MAC_EPOCH));
	put_be32(vh + VH_WRITE_COUNT, be32(vh + VH_WRITE_COUNT) + 1);

	/* the old alternate header goes (its block may be the allocation file's now), then the new headers */
	static const uint8_t zero[VH_SIZE];
	int rc = write_at(fd, zero, sizeof zero, offset + old_size - VH_OFFSET);
	at = 0;
	for (unsigned k = 0; k < extents && !rc; k++) {
		uint32_t start = be32(af + FORK_EXTENTS + 8 * k), count = be32(af + FORK_EXTENTS + 8 * k + 4);
		rc = write_at(fd, map + at, (size_t)count * bs, offset + (uint64_t)start * bs);
		at += (size_t)count * bs;
	}
	free(map);
	if (!rc)
		rc = write_at(fd, vh, sizeof vh, offset + new_size - VH_OFFSET);
	if (!rc)
		rc = write_at(fd, vh, sizeof vh, offset + VH_OFFSET);
	return rc ? say(why, len, "it can't be written") : 0;
}
