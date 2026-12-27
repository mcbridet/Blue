#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../src/be.h"
#include "../src/disk.h"
#include "../src/hfs.h"
#include "../src/hfsplus.h"
#include "../src/hfsread.h"
#include "test.h"

#define MB (1ull << 20)

static int temp_file(char *path, size_t len)
{
	const char *dir = getenv("TMPDIR");
	snprintf(path, len, "%s/blue-test-XXXXXX", dir ? dir : "/tmp");
	return mkstemp(path);
}

/* A volume's header (at `offset`) and its allocation file's bits, checked against each other */
static void check_volume(int fd, uint64_t offset, uint64_t size)
{
	uint8_t vh[512], alt[512];
	CHECK(pread(fd, vh, 512, (off_t)(offset + 1024)) == 512);
	CHECK(pread(fd, alt, 512, (off_t)(offset + size - 1024)) == 512);
	CHECK(memcmp(vh, alt, 512) == 0);
	CHECK_EQ(be16(vh), 0x482B);
	uint32_t bs = be32(vh + 40), total = be32(vh + 44);
	CHECK_EQ(total, (uint32_t)(size / bs));
	/* the allocation file: its extents, in order */
	uint64_t len = be64(vh + 112);
	CHECK(len >= (total + 7) / 8);
	uint8_t *map = malloc(len);
	uint64_t at = 0;
	for (unsigned k = 0; k < 8 && at < len; k++) {
		uint32_t start = be32(vh + 112 + 16 + 8 * k), count = be32(vh + 112 + 16 + 8 * k + 4);
		CHECK(count != 0);
		CHECK(pread(fd, map + at, (size_t)count * bs, (off_t)(offset + (uint64_t)start * bs)) ==
		      (ssize_t)count * bs);
		at += (uint64_t)count * bs;
	}
	uint32_t free_blocks = 0;
	for (uint32_t b = 0; b < total; b++)
		free_blocks += !(map[b / 8] & (0x80u >> (b % 8)));
	CHECK_EQ(be32(vh + 48), free_blocks);
	CHECK(map[0] & 0x80);                                           /* the volume header's block */
	uint32_t last = (uint32_t)((size - 1024) / bs);
	CHECK(map[last / 8] & (0x80u >> (last % 8)));                   /* the alternate's */
	for (uint64_t b = total; b < len * 8; b++)
		CHECK(!(map[b / 8] & (0x80u >> (b % 8))));
	free(map);
}

static void test_format(void)
{
	char path[256];
	int fd = temp_file(path, sizeof path);
	CHECK(fd >= 0);
	if (fd < 0)
		return;
	const uint64_t size = 64 * MB;
	CHECK(ftruncate(fd, (off_t)size) == 0);
	CHECK(hfsplus_format(fd, size, "", 0) != 0);                    /* names: 1-27 characters, no colons */
	CHECK(hfsplus_format(fd, size, "a:b", 0) != 0);
	CHECK(hfsplus_format(fd, 4 * MB, "Small", 0) != 0);             /* 8 MB on */
	CHECK_EQ(hfsplus_format(fd, size, "Café Disk", 1000000000), 0);
	check_volume(fd, 0, size);

	struct hfsread_volume v;
	CHECK_EQ(hfsread_open(&v, fd, 0, size), 0);
	CHECK(v.plus && !v.wrapped && (v.attributes & HFS_UNMOUNTED));
	char name[300];
	CHECK_EQ(hfsread_path(&v, 2, name, sizeof name), 0);
	CHECK(!strcmp(name, "Cafe\xCC\x81 Disk"));                     /* (decomposed, as HFS+ has it) */
	uint8_t vh[512];
	CHECK(pread(fd, vh, 512, 1024) == 512);
	CHECK_EQ(be32(vh + 20), 1000000000u + 2082844800u);            /* modified: GMT */
	CHECK_EQ(be32(vh + 64), 16);                                    /* the next catalog ID */
	close(fd);
	unlink(path);

	uint16_t u[8];
	const uint8_t roman[] = { 'e', 0x8E, 0xD8, 0xAE };              /* e é ÿ Æ */
	CHECK_EQ(hfs_to_unicode(roman, 4, u, 8), 6);
	CHECK(u[0] == 'e' && u[1] == 'e' && u[2] == 0x301 && u[3] == 'y' && u[4] == 0x308 && u[5] == 0xC6);
}

/* An image of `size` with an Apple partition map: the map, an HFS+ volume of `vol` bytes, then free space */
static int partitioned(char *path, size_t len, uint64_t size, uint64_t vol)
{
	int fd = temp_file(path, len);
	if (fd < 0 || ftruncate(fd, (off_t)size))
		return -1;
	uint8_t b[512] = { 0 };
	put_be16(b, 0x4552);
	put_be16(b + 2, 512);
	put_be32(b + 4, (uint32_t)(size / 512));
	int rc = pwrite(fd, b, 512, 0) == 512 ? 0 : -1;
	static const char *const types[] = { "Apple_partition_map", "Apple_HFS", "Apple_Free" };
	const uint32_t start[] = { 1, 64, (uint32_t)(64 + vol / 512) };
	const uint32_t count[] = { 63, (uint32_t)(vol / 512), (uint32_t)(size / 512 - 64 - vol / 512) };
	for (unsigned k = 0; k < 3; k++) {
		memset(b, 0, sizeof b);
		put_be16(b, 0x504D);
		put_be32(b + 4, 3);
		put_be32(b + 8, start[k]);
		put_be32(b + 12, count[k]);
		strcpy((char *)b + 48, types[k]);
		put_be32(b + 84, count[k]);
		if (pwrite(fd, b, 512, (off_t)(k + 1) * 512) != 512)
			rc = -1;
	}
	char vpath[256];                /* (formatted on its own, then copied in) */
	int vfd = temp_file(vpath, sizeof vpath);
	uint8_t *data = malloc(vol);
	rc |= vfd >= 0 && data && !ftruncate(vfd, (off_t)vol) && !hfsplus_format(vfd, vol, "Partition", 0) &&
		 pread(vfd, data, vol, 0) == (ssize_t)vol && pwrite(fd, data, vol, 64 * 512) == (ssize_t)vol ? 0 : -1;
	free(data);
	if (vfd >= 0) {
		close(vfd);
		unlink(vpath);
	}
	close(fd);
	return rc;
}

static void test_grow(void)
{
	char path[256], why[400];
	int fd = temp_file(path, sizeof path);
	CHECK(fd >= 0);
	if (fd < 0)
		return;
	close(fd);
	unlink(path);
	CHECK_EQ(disk_create(path, 16 * MB, "Grows", true), 0);
	/* a little bigger: the allocation file has room for its bits */
	CHECK_EQ(disk_grow(path, 20 * MB, true, why, sizeof why), 0);
	CHECK_EQ(disk_grow(path, 20 * MB, false, why, sizeof why), 0);
	fd = open(path, O_RDONLY);
	check_volume(fd, 0, 20 * MB);
	uint8_t old[512];
	CHECK(pread(fd, old, 512, (off_t)(16 * MB - 1024)) == 512);
	CHECK(be16(old) == 0);                                          /* (the old alternate header is gone) */
	close(fd);
	/* much bigger: the allocation file grows too, in the new room */
	CHECK_EQ(disk_grow(path, 3ull << 30, false, why, sizeof why), 0);
	fd = open(path, O_RDONLY);
	check_volume(fd, 0, 3ull << 30);
	struct hfsread_volume v;
	CHECK_EQ(hfsread_open(&v, fd, 0, 3ull << 30), 0);
	CHECK(v.plus && v.blocks == (3u << 30) / 4096);
	uint8_t vh[512];
	CHECK(pread(fd, vh, 512, 1024) == 512);
	CHECK_EQ(be32(vh + 112 + 16 + 8), (uint32_t)(20 * MB / 4096));  /* its second extent: where the old end was */
	close(fd);

	/* what doesn't grow */
	CHECK(disk_grow(path, 2ull << 30, false, why, sizeof why) != 0 && strstr(why, "only get bigger"));
	CHECK(disk_grow(path, DISK_MAX_SIZE + 512, false, why, sizeof why) != 0 && strstr(why, "128 GB"));
	fd = open(path, O_RDWR);
	put_be32(vh + 4, 0);                                            /* not put away cleanly */
	CHECK(pwrite(fd, vh, 512, 1024) == 512);
	close(fd);
	CHECK(disk_grow(path, 4ull << 30, false, why, sizeof why) != 0 && strstr(why, "put away cleanly"));
	fd = open(path, O_RDWR);
	put_be32(vh + 4, 0x2100);                                       /* journaled */
	CHECK(pwrite(fd, vh, 512, 1024) == 512);
	close(fd);
	CHECK(disk_grow(path, 4ull << 30, false, why, sizeof why) != 0 && strstr(why, "journaled"));
	unlink(path);
	CHECK_EQ(disk_create(path, 16 * MB, "Standard", false), 0);
	CHECK(disk_grow(path, 32 * MB, false, why, sizeof why) != 0 && strstr(why, "Mac OS Standard"));
	struct stat st;
	CHECK(stat(path, &st) == 0 && st.st_size == (off_t)(16 * MB));  /* (left as it was) */
	unlink(path);

	/* with a partition map: the last HFS partition grows over the free space after it, which goes */
	CHECK_EQ(partitioned(path, sizeof path, 32 * MB, 16 * MB), 0);
	CHECK_EQ(disk_grow(path, 64 * MB, false, why, sizeof why), 0);
	fd = open(path, O_RDONLY);
	uint8_t b[512];
	CHECK(pread(fd, b, 512, 0) == 512 && be32(b + 4) == 64 * MB / 512);
	CHECK(pread(fd, b, 512, 1024) == 512 && be32(b + 4) == 2 && !strcmp((char *)b + 48, "Apple_HFS"));
	CHECK(be32(b + 8) == 64 && be32(b + 12) == 64 * MB / 512 - 64 && be32(b + 84) == be32(b + 12));
	CHECK(pread(fd, b, 512, 512) == 512 && be32(b + 4) == 2);
	CHECK(pread(fd, b, 512, 1536) == 512 && be16(b) == 0);          /* (the free partition's entry is gone) */
	check_volume(fd, 64 * 512, 64 * MB - 64 * 512);
	close(fd);
	unlink(path);
}

void test_hfsplus(void)
{
	test_format();
	test_grow();
}
