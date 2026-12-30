/*
 * The guest tools and what they're made with: resource forks, HFS volumes
 * with files, application fragments, the display's custom modes and the
 * helper's mode switching (driven here as the guest would drive it).
 */
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "../src/be.h"
#include "../src/hfs.h"
#include "../src/hfsread.h"
#include "../src/rsrc.h"
#include "../src/tools.h"
#include "../src/video.h"
#include "test.h"

#define FOURCC(a, b, c, d) ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))

/* A resource of the given type and ID in a fork, or NULL (with its length in *len) */
static const uint8_t *find_resource(const uint8_t *fork, uint32_t type, int16_t id, uint32_t *len)
{
	const uint8_t *data = fork + be32(fork), *map = fork + be32(fork + 4);
	const uint8_t *types = map + be16(map + 24);
	for (unsigned t = 0; t <= be16(types); t++) {
		const uint8_t *e = types + 2 + 8 * t;
		if (be32(e) != type)
			continue;
		for (unsigned k = 0; k <= be16(e + 4); k++) {
			const uint8_t *ref = types + be16(e + 6) + 12 * k;
			if ((int16_t)be16(ref) == id) {
				const uint8_t *r = data + (be32(ref + 4) & 0xFFFFFF);
				*len = be32(r);
				return r + 4;
			}
		}
	}
	return NULL;
}

static void test_rsrc(void)
{
	static const uint8_t a[3] = { 1, 2, 3 }, b[5] = { 4, 5, 6, 7, 8 }, c[1] = { 9 };
	const struct rsrc r[] = {
		{ FOURCC('S', 'I', 'Z', 'E'), -1, a, sizeof a },
		{ FOURCC('c', 'f', 'r', 'g'), 0, b, sizeof b },
		{ FOURCC('c', 'f', 'r', 'g'), 1, c, sizeof c },
	};
	uint8_t fork[512];
	CHECK_EQ(rsrc_build(r, 3, fork, 100), 0);
	size_t n = rsrc_build(r, 3, fork, sizeof fork);
	CHECK(n > 256);
	uint32_t len = 0;
	const uint8_t *p = find_resource(fork, FOURCC('c', 'f', 'r', 'g'), 1, &len);
	CHECK(p && len == 1 && p[0] == 9);
	p = find_resource(fork, FOURCC('S', 'I', 'Z', 'E'), -1, &len);
	CHECK(p && len == 3 && !memcmp(p, a, 3));
	CHECK(!find_resource(fork, FOURCC('c', 'f', 'r', 'g'), 2, &len));
	CHECK_EQ(be16(fork + be32(fork + 4) + 28), 1);  /* two types */
}

static int temp_file(char *path, size_t len)
{
	const char *dir = getenv("TMPDIR");
	snprintf(path, len, "%s/blue-test-XXXXXX", dir ? dir : "/tmp");
	return mkstemp(path);
}

/* Enough files for several catalog leaves under an index node */
static void test_hfs_files(void)
{
	char path[256];
	int fd = temp_file(path, sizeof path);
	CHECK(fd >= 0);
	if (fd < 0)
		return;
	static char names[12][32];
	static uint8_t data[12][700];
	struct hfs_file files[12];
	for (unsigned k = 0; k < 12; k++) {
		static const char *const fruit[3] = { "apple %u", "Banana %u", "cherry %u" };  /* (case matters not) */
		snprintf(names[k], sizeof names[k], fruit[k % 3], 12 - k);
		memset(data[k], (int)k + 1, sizeof data[k]);
		files[k] = (struct hfs_file){ names[k], FOURCC('T', 'E', 'X', 'T'), FOURCC('t', 't', 'x', 't'), 0, 0, 0,
					      data[k], data[k], 600 + k, k };
	}
	const uint64_t size = 2u << 20;
	CHECK(ftruncate(fd, (off_t)size) == 0);
	struct hfs_file bad = files[0];
	bad.name = "a:b";
	CHECK(hfs_format(fd, size, "Files", 0, &bad, 1) != 0);
	struct hfs_file twice[2] = { files[0], files[0] };
	CHECK(hfs_format(fd, size, "Files", 0, twice, 2) != 0);
	CHECK_EQ(hfs_format(fd, size, "Files", 0x12345678u, files, 12), 0);

	uint8_t mdb[512], node[512];
	CHECK(pread(fd, mdb, 512, 1024) == 512);
	CHECK_EQ(be16(mdb + 12), 12);                           /* files in the root */
	CHECK_EQ(be32(mdb + 84), 12);                           /* files on the volume */
	CHECK_EQ(be32(mdb + 30), 16 + 12);                      /* next catalog node ID */
	uint32_t al_bl_st = be16(mdb + 28), al_siz = be32(mdb + 20);
	off_t cat = (off_t)al_bl_st * 512 + (off_t)be16(mdb + 150) * al_siz;
	CHECK(pread(fd, node, 512, cat) == 512);
	CHECK_EQ(be16(node + 14), 2);                           /* depth: an index node over the leaves */
	CHECK_EQ(be32(node + 14 + 6), 14);                      /* leaf records */
	uint32_t leaf = be32(node + 14 + 10), last = be32(node + 14 + 14), root = be32(node + 14 + 2);
	CHECK_EQ(leaf, 1);
	CHECK(last > 1);
	CHECK_EQ(root, last + 1);

	/* walk the leaves: records in key order, and each file's data where its extent says */
	char prev[32] = "";
	unsigned records = 0, found = 0;
	while (leaf) {
		CHECK(pread(fd, node, 512, cat + (off_t)leaf * 512) == 512);
		CHECK_EQ(node[8], 0xFF);
		for (unsigned r = 0; r < be16(node + 10); r++, records++) {
			const uint8_t *rec = node + be16(node + 510 - 2 * r);
			if (be32(rec + 2) != 2 || !rec[6])
				continue;
			char name[32] = { 0 };
			memcpy(name, rec + 7, rec[6]);
			CHECK(strcasecmp(prev, name) < 0);
			strcpy(prev, name);
			const uint8_t *f = rec + ((7 + rec[6] + 1) & ~1);
			CHECK_EQ(f[0], 2);
			unsigned k = 0;
			while (k < 12 && strcmp(names[k], name))
				k++;
			CHECK(k < 12);
			if (k == 12)
				continue;
			found++;
			CHECK_EQ(be32(f + 26), 600 + k);               /* data fork length */
			CHECK_EQ(be32(f + 36), k);                      /* resource fork length */
			uint8_t buf[700];
			CHECK(pread(fd, buf, 600 + k, (off_t)al_bl_st * 512 + (off_t)be16(f + 74) * al_siz) ==
			      (ssize_t)(600 + k));
			CHECK(!memcmp(buf, data[k], 600 + k));
		}
		leaf = be32(node);
	}
	CHECK_EQ(records, 14);
	CHECK_EQ(found, 12);
	close(fd);
	unlink(path);
}

static void test_fragments(void)
{
	static const struct ndrv_import imports[] = { { "InterfaceLib", "WaitNextEvent" } };
	for (int kind = FRAG_APPLICATION; kind <= FRAG_LIBRARY; kind++) {
		struct ndrv_spec spec = { .kind = (enum frag_kind)kind, .entries = 3, .hostcall = 9,
					  .imports = imports, .import_count = 1 };
		static uint8_t buf[4096];
		struct ndrv_layout l;
		CHECK(ndrv_build(&spec, buf, sizeof buf, &l) > 0);
		const uint8_t *code = buf + be32(buf + 40 + 20);
		const uint8_t *ld = buf + be32(buf + 40 + 56 + 20);
		CHECK_EQ(be32(code + 16), 0x39600002u);                 /* entry 2: li r11,2 */
		CHECK_EQ(be32(code + 20), 0x48000004u);                 /* ... b common */
		CHECK_EQ(be32(code + 24 + 16), 0x18000009u);            /* the host call */
		CHECK_EQ(be32(ld + (kind == FRAG_APPLICATION ? 0 : 8)), 1);     /* main or init: data section */
		CHECK_EQ(be32(ld + (kind == FRAG_APPLICATION ? 4 : 12)), l.entry[0]);
		CHECK_EQ(be32(ld + (kind == FRAG_APPLICATION ? 8 : 0)), 0xFFFFFFFFu);
		CHECK_EQ(be32(ld + 52), 0);                             /* no exports */
		CHECK_EQ(l.extra, l.entry[2] + 8);                      /* no driver description */
	}
}

/* A library's named exports: TVectors of their entries, found through the hash chain */
static void test_exports(void)
{
	static const struct ndrv_export exports[] = { { .name = "First", .entry = 1 }, { .name = "SecondOne", .entry = 0 } };
	struct ndrv_spec spec = { .kind = FRAG_LIBRARY, .entries = 2, .init_entry = -1, .hostcall = 3,
				  .exports = exports, .export_count = 2 };
	static uint8_t buf[4096];
	struct ndrv_layout l;
	CHECK(ndrv_build(&spec, buf, sizeof buf, &l) > 0);
	const uint8_t *ld = buf + be32(buf + 40 + 56 + 20);
	CHECK_EQ(be32(ld + 8), 0xFFFFFFFFu);                    /* no init routine */
	CHECK_EQ(be32(ld + 24), 0);                             /* no imports */
	CHECK_EQ(be32(ld + 52), 2);
	const uint8_t *strings = ld + be32(ld + 40), *hash = ld + be32(ld + 44);
	CHECK_EQ(be32(hash), 2u << 18);                         /* one chain, both exports */
	const uint8_t *keys = hash + 4, *syms = keys + 8;
	for (unsigned k = 0; k < 2; k++) {
		size_t n = strlen(exports[k].name);
		CHECK_EQ(be32(keys + 4 * k), pef_hash_word(exports[k].name, n));
		CHECK_EQ(syms[10 * k], 2);                      /* TVector */
		CHECK(!memcmp(strings + (be32(syms + 10 * k) & 0xFFFFFF), exports[k].name, n));
		CHECK_EQ(be32(syms + 10 * k + 4), l.entry[exports[k].entry]);
		CHECK_EQ(be16(syms + 10 * k + 8), 1);           /* in the data section */
	}
	const uint8_t *relocs = ld + be32(ld + 36);
	CHECK_EQ(be16(relocs), 0x4601);                         /* just the two TVectors */
}

/*
 * Many exports, found as the Code Fragment Manager finds them: by the hash
 * table's chain for each (PEFBinaryFormat.h's PEFHashTableIndex, checked
 * against Apple's OpenGLLibrary). And code of the fragment's own for some
 * entries, data exports, zero-filled data, termination, versions.
 */
static void test_many_exports(void)
{
	enum { ENTRIES = 600 };
	static char names[ENTRIES][16];
	static struct ndrv_export exports[ENTRIES + 1];
	static uint32_t entry_code[ENTRIES];
	for (unsigned k = 0; k < ENTRIES; k++) {
		snprintf(names[k], sizeof names[k], "glFunction%u", k);
		exports[k] = (struct ndrv_export){ .name = names[k], .entry = k };
		entry_code[k] = NDRV_STUB;
	}
	exports[ENTRIES] = (struct ndrv_export){ .name = "glc_cc", .data = true, .offset = 8 };
	const uint32_t code[3] = { 0x60000000u, 0x4E800020u, 0x4E800020u };    /* nop ; blr ; blr */
	entry_code[7] = ndrv_code_offset(ENTRIES);
	entry_code[9] = ndrv_code_offset(ENTRIES) + 8;
	static const uint8_t extra[8] = { 's', 'y', 'G', 'L' };
	struct ndrv_spec spec = { .kind = FRAG_LIBRARY, .entries = ENTRIES, .init_entry = 0, .term_entry = 1,
				  .hostcall = 5, .exports = exports, .export_count = ENTRIES + 1, .code = code,
				  .code_words = 3, .entry_code = entry_code, .current_version = 1, .extra = extra,
				  .extra_len = sizeof extra, .zero_len = 0x10000 };
	static uint8_t buf[128 << 10];
	struct ndrv_layout l;
	size_t n = ndrv_build(&spec, buf, sizeof buf, &l);
	CHECK(n > 0);
	if (!n)
		return;
	CHECK_EQ(be32(buf + 20), 0);                            /* oldest compatible definition */
	CHECK_EQ(be32(buf + 28), 1);                            /* current version */
	const uint8_t *data_hdr = buf + 40 + 28;
	CHECK_EQ(be32(data_hdr + 8), be32(data_hdr + 12) + 0x10000);   /* zero-filled after the initialized */
	CHECK_EQ(be32(data_hdr + 12), l.extra + sizeof extra);
	const uint8_t *code_sec = buf + be32(buf + 40 + 20), *data = buf + be32(data_hdr + 20);
	CHECK_EQ(be32(code_sec + ndrv_code_offset(ENTRIES) + 4), 0x4E800020u);
	CHECK_EQ(be32(data + l.entry[7]), ndrv_code_offset(ENTRIES));   /* its own code */
	CHECK_EQ(be32(data + l.entry[9]), ndrv_code_offset(ENTRIES) + 8);
	CHECK_EQ(be32(data + l.entry[8]), 8 * 8);                       /* its stub */
	CHECK_EQ(be32(code_sec + 8 * 8), 0x39600008u);
	CHECK_EQ(be32(code_sec + 8 * 8 + 4) & 0xFC000003u, 0x48000000u); /* ... b common */
	CHECK_EQ(8 * 8 + 4 + (be32(code_sec + 8 * 8 + 4) & 0x03FFFFFCu), 8 * ENTRIES);

	const uint8_t *ld = buf + be32(buf + 40 + 56 + 20);
	CHECK_EQ(be32(ld + 16), 1);                             /* term: entry 1's TVector */
	CHECK_EQ(be32(ld + 20), l.entry[1]);
	unsigned power = be32(ld + 48), nexports = be32(ld + 52);
	CHECK_EQ(nexports, ENTRIES + 1);
	CHECK_EQ(power, 5);                                     /* (chains of about 10) */
	const uint8_t *relocs = ld + be32(ld + 36);
	CHECK_EQ(be32(ld + 56 + 4), 2);                         /* TVectors in runs of at most 512 */
	CHECK_EQ(be16(relocs), 0x4600 + 511);
	CHECK_EQ(be16(relocs + 2), 0x4600 + ENTRIES - 512 - 1);
	const uint8_t *strings = ld + be32(ld + 40), *hash = ld + be32(ld + 44);
	const uint8_t *keys = hash + 4 * (1u << power), *syms = keys + 4 * nexports;
	unsigned found = 0;
	for (unsigned k = 0; k <= ENTRIES; k++) {
		const char *name = exports[k].name;
		uint32_t key = pef_hash_word(name, strlen(name));
		uint32_t chain = be32(hash + 4 * ((key ^ key >> power) & ((1u << power) - 1)));
		for (uint32_t j = chain & 0x3FFFF; j < (chain & 0x3FFFF) + (chain >> 18); j++) {
			const uint8_t *sym = syms + 10 * j;
			if (be32(keys + 4 * j) != key || memcmp(strings + (be32(sym) & 0xFFFFFF), name, strlen(name)))
				continue;
			found++;
			CHECK_EQ(sym[0], k == ENTRIES ? 1 : 2);         /* data, or a TVector */
			CHECK_EQ(be32(sym + 4), k == ENTRIES ? l.extra + 8 : l.entry[k]);
		}
	}
	CHECK_EQ(found, ENTRIES + 1);

	entry_code[9] = ndrv_code_offset(ENTRIES) + 12;         /* (past its code) */
	CHECK_EQ(ndrv_build(&spec, buf, sizeof buf, &l), 0);
}

#define HAS_CUSTOM_ICON 0x0400u
#define IS_INVISIBLE 0x4000u
#define CUSTOM_ICON_ID (-16455)

/* A custom icon's resources in a fork: the 32 x 32 ones and the 16 x 16 ones, of their sizes */
static bool has_icon(const uint8_t *fork)
{
	static const struct { uint32_t type, len; } icon[] = {
		{ FOURCC('I', 'C', 'N', '#'), 256 }, { FOURCC('i', 'c', 'l', '8'), 1024 }, { FOURCC('i', 'c', 'l', '4'), 512 },
		{ FOURCC('i', 'c', 's', '#'), 64 }, { FOURCC('i', 'c', 's', '8'), 256 }, { FOURCC('i', 'c', 's', '4'), 128 },
	};
	for (unsigned k = 0; k < sizeof icon / sizeof icon[0]; k++) {
		uint32_t len = 0;
		if (!find_resource(fork, icon[k].type, CUSTOM_ICON_ID, &len) || len != icon[k].len)
			return false;
	}
	return true;
}

/* Each tool has its own icon in the Finder */
static void test_icons(void)
{
	struct hfs_file files[TOOLS_FILES];
	CHECK_EQ(tools_files(files), 0);
	for (unsigned k = 0; k < TOOLS_FILES; k++) {
		CHECK(files[k].finder_flags & HAS_CUSTOM_ICON);
		CHECK(has_icon(files[k].rsrc));
	}
}

struct volume_icon {
	const struct hfsread_volume *v;
	bool root, file;
};

static int look_for_icon(void *ctx, const struct hfsread_file *f)
{
	struct volume_icon *vi = ctx;
	uint8_t fork[4096];
	if (f->folder && f->id == 2)
		vi->root = (be16(f->finder + 8) & HAS_CUSTOM_ICON) != 0;
	if (!f->folder && f->parent == 2 && !strcmp(f->name, "Icon\r") && f->type == FOURCC('i', 'c', 'o', 'n') &&
	    (be16(f->finder + 8) & IS_INVISIBLE) && f->rsrc.size <= sizeof fork &&
	    !hfsread_read(vi->v, &f->rsrc, 0, fork, (size_t)f->rsrc.size))
		vi->file = has_icon(fork);
	return 0;
}

/* The volume's own icon: the root folder has one, in an invisible file "Icon\r" */
static void test_volume_icon(int fd)
{
	struct hfsread_volume v;
	struct volume_icon vi = { &v, false, false };
	CHECK_EQ(hfsread_open(&v, fd, 0, TOOLS_VOLUME_SIZE), 0);
	CHECK_EQ(hfsread_walk(&v, look_for_icon, &vi), 0);
	CHECK(vi.root);
	CHECK(vi.file);
}

static void test_volume(void)
{
	char path[256];
	int fd = temp_file(path, sizeof path);
	CHECK(fd >= 0);
	if (fd < 0)
		return;
	close(fd);
	CHECK_EQ(tools_create(path), 0);
	fd = open(path, O_RDONLY);
	uint8_t mdb[512], node[512];
	CHECK(pread(fd, mdb, 512, 1024) == 512);
	CHECK(!memcmp(mdb + 37, "Blue Tools", 10));
	uint32_t al_bl_st = be16(mdb + 28), al_siz = be32(mdb + 20);
	off_t cat = (off_t)al_bl_st * 512 + (off_t)be16(mdb + 150) * al_siz;
	CHECK(pread(fd, node, 512, cat + 512) == 512);
	const uint8_t *rec = NULL;                              /* Blue Enhancements' catalog record */
	for (unsigned k = 0; k < be16(node + 10) && !rec; k++) {
		const uint8_t *r = node + be16(node + 510 - 2 * k);
		if (r[6] == 17 && !memcmp(r + 7, "Blue Enhancements", 17))
			rec = r;
	}
	CHECK(rec != NULL);
	if (!rec) {
		close(fd);
		return;
	}
	const uint8_t *f = rec + ((7 + 17 + 1) & ~1);
	CHECK_EQ(be32(f + 4), FOURCC('a', 'p', 'p', 'e'));
	uint8_t pef[16], fork[4096];
	CHECK(pread(fd, pef, 16, (off_t)al_bl_st * 512 + (off_t)be16(f + 74) * al_siz) == 16);
	CHECK(!memcmp(pef, "Joy!peffpwpc", 12));
	CHECK_EQ(be16(mdb + 12), TOOLS_FILES + 1);              /* and the 3D engine, the OpenGL libraries, the icon */
	uint32_t rlen = be32(f + 36), len = 0;
	CHECK(rlen <= sizeof fork);
	CHECK(pread(fd, fork, rlen, (off_t)al_bl_st * 512 + (off_t)be16(f + 86) * al_siz) == (ssize_t)rlen);
	const uint8_t *cfrg = find_resource(fork, FOURCC('c', 'f', 'r', 'g'), 0, &len);
	CHECK(cfrg && !memcmp(cfrg + 32, "pwpc", 4) && cfrg[32 + 22] == 1 && cfrg[32 + 23] == 1);
	CHECK(cfrg && !memcmp(cfrg + 32 + 43, "Blue Enhancements", 17));
	const uint8_t *size = find_resource(fork, FOURCC('S', 'I', 'Z', 'E'), -1, &len);
	CHECK(size && (be16(size) & 0x0400));                  /* background only */
	test_volume_icon(fd);
	close(fd);
	unlink(path);
}

/* Guest memory for driver and helper calls */
#define TOC 0x10000u
#define FRAME 0x20000u
#define PB 0x30000u
#define PARAM 0x30100u
#define TVECTORS 0x40000u
#define FB 0x1000000u
#define FB_SIZE (8u << 20)

static struct mem mem;
static struct video video;

static void driver(struct video *v, unsigned code, unsigned cs, uint32_t param, int32_t want)
{
	struct ndrv_call c = { .mem = &mem, .entry = 0, .toc = TOC, .frame = FRAME };
	c.arg[2] = PB;
	c.arg[3] = code;
	c.arg[4] = NDRV_KIND_IMMEDIATE;
	mem_w16(&mem, PB + 26, (uint16_t)cs);
	mem_w32(&mem, PB + 28, param);
	video_driver_call(v, &c);
	CHECK(c.done);
	CHECK_EQ(c.result, (uint32_t)want);
}

static uint32_t timing_flags(struct video *v, uint32_t mode_id)
{
	mem_w32(&mem, PARAM, mode_id);
	driver(v, NDRV_STATUS, 13, PARAM, 0);
	return mem_r32(&mem, PARAM + 16);
}

static void test_custom_modes(void)
{
	struct video *v = &video;
	video_init(v, &mem, FB, FB_SIZE, 16600000);
	unsigned fixed = video_mode_count;
	uint32_t id, depth;

	CHECK(!video_take_request(v, &id, &depth));
	CHECK(!video_request_size(v, 800, 600));                /* the screen's size already */
	CHECK(video_request_size(v, 1003, 701));
	CHECK_EQ(v->custom[0].width, 1000);                     /* whole bytes even at 1 bit per pixel */
	CHECK_EQ(v->custom[0].height, 701);
	CHECK(timing_flags(v, fixed + 1) & 1);                  /* valid while requested ... */
	CHECK_EQ(timing_flags(v, fixed + 2), 0);                /* ... the other one isn't */
	CHECK(video_take_request(v, &id, &depth));
	CHECK_EQ(id, fixed + 1);
	CHECK_EQ(depth, 0x83);                                  /* 8 bits per pixel */
	CHECK(!video_take_request(v, &id, &depth));
	CHECK(timing_flags(v, fixed + 1) & 1);                  /* ... and while switching */
	CHECK(!video_request_size(v, 900, 600));                /* (one switch at a time) */

	/* the Display Manager switches (VDSwitchInfoRec: depth, mode ID, page, base) */
	mem_w16(&mem, PARAM, (uint16_t)depth);
	mem_w32(&mem, PARAM + 2, id);
	mem_w16(&mem, PARAM + 6, 0);
	driver(v, NDRV_CONTROL, 10, PARAM, 0);
	video_request_done(v);
	CHECK_EQ(video_width(v), 1000);
	CHECK_EQ(video_height(v), 701);

	/* GetVideoParameters for it: row bytes and bounds */
	mem_w32(&mem, PARAM, id);
	mem_w16(&mem, PARAM + 4, 0x85);                         /* 32 bits per pixel */
	mem_w32(&mem, PARAM + 6, PARAM + 64);
	driver(v, NDRV_STATUS, 18, PARAM, 0);
	CHECK_EQ(mem_r16(&mem, PARAM + 64 + 4), 4000);
	CHECK_EQ(mem_r16(&mem, PARAM + 64 + 10), 701);
	CHECK_EQ(mem_r16(&mem, PARAM + 64 + 12), 1000);

	/* the next request takes the other custom mode; sizes are kept sensible */
	CHECK(video_request_size(v, 100, 100));
	CHECK(video_take_request(v, &id, &depth));
	CHECK_EQ(id, fixed + 2);
	CHECK_EQ(v->custom[1].width, 512);
	CHECK_EQ(v->custom[1].height, 384);
	video_request_done(v);
	CHECK(video_request_size(v, 8000, 6000));
	CHECK((uint64_t)v->custom[1].width * v->custom[1].height * 4 <= FB_SIZE);
	CHECK_EQ(v->custom[1].width % 8, 0);
	CHECK_EQ(timing_flags(v, fixed + 1), 1 | 2);            /* the current one */

	/* GetNextResolution lists every mode, custom ones included */
	unsigned listed = 0;
	mem_w32(&mem, PARAM, 0xFFFFFFFEu);
	for (;;) {
		driver(v, NDRV_STATUS, 17, PARAM, 0);
		if (mem_r32(&mem, PARAM + 4) == 0xFFFFFFFDu)
			break;
		listed++;
		mem_w32(&mem, PARAM, mem_r32(&mem, PARAM + 4));
	}
	CHECK_EQ(listed, fixed + VIDEO_CUSTOM_MODES);
}

/*
 * The helper as the guest drives it: main, then resumptions after each
 * callout; and its patches, called meanwhile by applications (on other stacks)
 */
static struct wheel wheel;

static void helper_step(struct helper *h, struct clip *clip, struct ndrv_call *c, uint32_t entry, uint32_t result)
{
	*c = (struct ndrv_call){ .mem = &mem, .entry = entry, .toc = TOC, .frame = FRAME };
	c->arg[0] = result;
	helper_call(h, c, &video, clip, &wheel);
}

static void patch_step(struct helper *h, struct clip *clip, struct ndrv_call *c, uint32_t entry, uint32_t arg0)
{
	*c = (struct ndrv_call){ .mem = &mem, .entry = entry, .toc = TOC, .frame = FRAME + 0x100 };
	c->arg[0] = arg0;
	helper_call(h, c, &video, clip, &wheel);
}

/* Its imports' TVectors (TVECTORS + 8 * k), and its data: this version's copy, or an older one */
enum { IMP_WNE, IMP_GET_MAIN_DEVICE, IMP_DM_SET_DISPLAY_MODE, IMP_CALL_UNIVERSAL_PROC, IMP_TEMP_NEW_HANDLE, IMP_HLOCK,
       IMP_DISPOSE_HANDLE, IMP_GET_CURRENT_PROCESS, IMP_GET_FRONT_PROCESS, IMP_SAME_PROCESS, IMP_POST_EVENT,
       IMP_FIND_WINDOW, IMP_TEST_CONTROL, IMP_NEW_MENU, IMP_DISPOSE_MENU, IMP_INSERT_MENU, IMP_DELETE_MENU,
       IMP_DRAW_MENU_BAR, IMP_COUNT_M_ITEMS, IMP_DELETE_MENU_ITEM, IMP_APPEND_MENU, IMP_SET_MENU_ITEM_TEXT,
       IMP_HILITE_MENU, IMP_FIND_FOLDER, IMP_FS_MAKE_FSSPEC, IMP_AE_CREATE_DESC, IMP_AE_CREATE_APPLE_EVENT,
       IMP_AE_PUT_PARAM_DESC, IMP_AE_SEND, IMP_AE_DISPOSE_DESC };
#define IMPORT(k) (TVECTORS + 8u * (k))

/* Version 5 had 31 imports, padding to 128 bytes, then six TVectors. */
static void helper_load(struct helper *h, unsigned version)
{
	helper_init(h);
	memset(&wheel, 0, sizeof wheel);
	memset(mem_ptr(&mem, TOC), 0, 0x1000);
	for (unsigned k = 0; k < NDRV_MAX_IMPORTS && (k == 0 || h->layout.import[k]); k++)
		mem_w32(&mem, TOC + h->layout.import[k], IMPORT(k));
	uint32_t data = TOC + (version == 5 ? 176 : version >= 4 ? h->layout.extra : version == 3 ? h->v3_extra : h->v2_extra);
	if (version > 1) {                                      /* 'syHp', its version */
		mem_w32(&mem, data, FOURCC('s', 'y', 'H', 'p'));
		mem_w32(&mem, data + 4, version);
	}
}

static void quit(struct helper *h, struct clip *clip, uint32_t event)
{
	struct ndrv_call c;
	mem_w16(&mem, event, 23);
	mem_w32(&mem, event + 2, FOURCC('a', 'e', 'v', 't'));
	mem_w32(&mem, event + 10, FOURCC('q', 'u', 'i', 't'));
	helper_step(h, clip, &c, NDRV_ENTRY_RESUME, 1);
	CHECK(c.done && !h->running);
}

static void test_helper(void)
{
	struct helper h;
	struct clip clip = { 0 };
	helper_load(&h, 6);
	video_init(&video, &mem, FB, FB_SIZE, 16600000);
	const uint32_t event = TOC + h.layout.extra + 8;
	struct ndrv_call c;

	helper_step(&h, &clip, &c, 0, 0);
	CHECK(h.running && !h.old && !h.patched && !c.done);
	CHECK_EQ(c.tvector, IMPORT(IMP_WNE));                   /* WaitNextEvent(everyEvent, &event, sleep, NULL) */
	CHECK_EQ(c.out[0], 0xFFFF);
	CHECK_EQ(c.out[1], event);
	memset(mem_ptr(&mem, event), 0, 16);
	helper_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(IMP_WNE));                   /* nothing to do: wait again */

	video_request_size(&video, 1024, 640);
	helper_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(IMP_GET_MAIN_DEVICE));
	helper_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0x5000);
	CHECK_EQ(c.tvector, IMPORT(IMP_DM_SET_DISPLAY_MODE));   /* DMSetDisplayMode(gd, mode, &depth, 0, NULL) */
	CHECK_EQ(c.out[0], 0x5000);
	CHECK_EQ(c.out[1], video_mode_count + 1);
	CHECK_EQ(mem_r32(&mem, c.out[2]), 0x83);
	CHECK_EQ(c.out[3], 0);
	CHECK_EQ(c.out[4], 0);
	helper_step(&h, &clip, &c, NDRV_ENTRY_RESUME, (uint32_t)-50);  /* paramErr */
	CHECK_EQ(c.tvector, IMPORT(IMP_WNE));
	CHECK_EQ(h.failures, 1);
	CHECK_EQ(h.last_error, -50);
	CHECK_EQ(video.switching, -1);

	quit(&h, &clip, event);
}

/* One installed by an older version: it switches modes as it did, at its data's addresses */
static void test_helper_v1(void)
{
	struct helper h;
	struct clip clip = { .enabled = true };
	helper_load(&h, 1);
	video_init(&video, &mem, FB, FB_SIZE, 16600000);
	const uint32_t event = TOC + h.v1_extra;
	struct ndrv_call c;

	CHECK_EQ(h.v1_extra, 24);                               /* (three imports and main: as version 1 had it) */
	mem_w32(&mem, 0xE00 + 4 * 0x1FC, 0x1111);
	helper_step(&h, &clip, &c, 0, 0);                       /* (says to install it again) */
	CHECK(h.running && h.old && !h.patched && !clip.listening);
	CHECK_EQ(mem_r32(&mem, 0xE00 + 4 * 0x1FC), 0x1111);
	CHECK_EQ(c.tvector, IMPORT(IMP_WNE));
	CHECK_EQ(c.out[1], event);
	memset(mem_ptr(&mem, event), 0, 16);
	video_request_size(&video, 800, 512);
	helper_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(IMP_GET_MAIN_DEVICE));
	helper_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0x5000);
	CHECK_EQ(c.tvector, IMPORT(IMP_DM_SET_DISPLAY_MODE));
	CHECK_EQ(c.out[2], TOC + h.v1_extra + 16);
	helper_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(h.switches, 1);
	quit(&h, &clip, event);
	clip_free(&clip);
}

/* A Mixed Mode routine descriptor for one PowerPC routine */
static void check_descriptor(uint32_t rd, uint32_t proc_info, uint32_t tvector)
{
	CHECK_EQ(mem_r16(&mem, rd), 0xAAFE);
	CHECK_EQ(mem_r8(&mem, rd + 2), 7);
	CHECK_EQ(mem_r16(&mem, rd + 10), 0);                    /* one routine */
	CHECK_EQ(mem_r32(&mem, rd + 12), proc_info);
	CHECK_EQ(mem_r8(&mem, rd + 17), 1);                     /* PowerPC */
	CHECK_EQ(mem_r32(&mem, rd + 20), tvector);
}

#define ZERO_SCRAP_ENTRY (0xE00 + 4 * 0x1FC)
#define PUT_SCRAP_ENTRY (0xE00 + 4 * 0x1FE)
#define JGNE_FILTER 0x29A
#define SCRAP_TEXT 0x50000u
#define TEMP 0x60000u                                           /* a handle's master pointer, then its block */

static void test_helper_clipboard(void)
{
	struct helper h;
	struct clip clip = { .enabled = true };
	helper_load(&h, 6);
	video_init(&video, &mem, FB, FB_SIZE, 16600000);
	const uint32_t event = TOC + h.layout.extra + 8;
	struct ndrv_call c;

	/* main: patches ZeroScrap, PutScrap and the GetNextEvent filter */
	mem_w32(&mem, ZERO_SCRAP_ENTRY, 0x1111);
	mem_w32(&mem, PUT_SCRAP_ENTRY, 0x2222);
	mem_w32(&mem, JGNE_FILTER, 0x3333);
	helper_step(&h, &clip, &c, 0, 0);
	CHECK(h.patched && clip.listening);
	CHECK_EQ(c.tvector, IMPORT(IMP_WNE));
	check_descriptor(mem_r32(&mem, ZERO_SCRAP_ENTRY), 0x30, TOC + h.layout.entry[1]);
	check_descriptor(mem_r32(&mem, PUT_SCRAP_ENTRY), 0xFF0, TOC + h.layout.entry[2]);
	uint32_t filter = mem_r32(&mem, JGNE_FILTER);
	CHECK_EQ(mem_r32(&mem, filter), 0x48E7E0C0);           /* movem.l d0-d2/a0-a1,-(sp) */
	CHECK_EQ(mem_r16(&mem, filter + 6), 0x4EB9);            /* jsr ... */
	check_descriptor(mem_r32(&mem, filter + 8), 0xC0, TOC + h.layout.entry[3]);
	CHECK_EQ(mem_r16(&mem, filter + 16), 0x2F3C);           /* ... then the filter before it */
	CHECK_EQ(mem_r32(&mem, filter + 18), 0x3333);

	/* an application's copy: ZeroScrap, PutScrap, each calling the routine patched over */
	patch_step(&h, &clip, &c, 1, 0);
	CHECK_EQ(c.tvector, IMPORT(IMP_CALL_UNIVERSAL_PROC));
	CHECK(c.out[0] == 0x1111 && c.out[1] == 0x30);
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK(c.done && c.result == 0);
	memcpy(mem_ptr(&mem, SCRAP_TEXT), "caf\x8E\rok", 7);
	c = (struct ndrv_call){ .mem = &mem, .entry = 2, .toc = TOC, .frame = FRAME + 0x100,
				.arg = { 7, FOURCC('T', 'E', 'X', 'T'), SCRAP_TEXT } };
	helper_call(&h, &c, &video, &clip, &wheel);
	CHECK_EQ(c.tvector, IMPORT(IMP_CALL_UNIVERSAL_PROC));
	CHECK(c.out[0] == 0x2222 && c.out[1] == 0xFF0 && c.out[2] == 7 && c.out[4] == SCRAP_TEXT);
	CHECK(!clip.got);
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK(c.done && c.result == 0);
	const char *got = clip_take(&clip);
	CHECK(got && strcmp(got, "caf\xC3\xA9\nok") == 0);
	CHECK_EQ(h.scrap_calls, 2);

	/* the host's text: a resume event for the front application, saying the clipboard has changed */
	clip_host_text(&clip, "na\xC3\xAFve");
	memset(mem_ptr(&mem, event), 0, 16);
	helper_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(IMP_POST_EVENT));
	CHECK(c.out[0] == 15 && c.out[1] == 0x01000003);
	CHECK(!clip_telling(&clip));
	helper_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(IMP_WNE));

	/* the filter in a background application: not for it */
	patch_step(&h, &clip, &c, 3, event);
	CHECK_EQ(c.tvector, IMPORT(IMP_GET_CURRENT_PROCESS));
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(IMP_GET_FRONT_PROCESS));
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(IMP_SAME_PROCESS));
	uint32_t same = c.out[2];
	mem_w8(&mem, same, 0);
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK(c.done && clip.pending);

	/* ... and in the front one: into its scrap, as 'TEXT' and 'utxt' */
	patch_step(&h, &clip, &c, 3, event);
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	mem_w8(&mem, same, 1);
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(IMP_TEMP_NEW_HANDLE));
	CHECK_EQ(c.out[0], 10);                                 /* (room for either) */
	mem_w32(&mem, TEMP, TEMP + 16);
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, TEMP);
	CHECK(c.tvector == IMPORT(IMP_HLOCK) && c.out[0] == TEMP);
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK(c.tvector == IMPORT(IMP_CALL_UNIVERSAL_PROC) && c.out[0] == 0x1111);      /* ZeroScrap */
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK(c.out[0] == 0x2222 && c.out[2] == 5 && c.out[3] == FOURCC('T', 'E', 'X', 'T') && c.out[4] == TEMP + 16);
	CHECK(!memcmp(mem_ptr(&mem, TEMP + 16), "na\x95ve", 5));
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK(!clip.pending && clip.to_mac == 1);
	CHECK(c.out[0] == 0x2222 && c.out[2] == 10 && c.out[3] == FOURCC('u', 't', 'x', 't'));
	CHECK(!memcmp(mem_ptr(&mem, TEMP + 16), "\0n\0a\0\xEF\0v\0e", 10));
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK(c.tvector == IMPORT(IMP_DISPOSE_HANDLE) && c.out[0] == TEMP);
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK(c.done && !h.delivering);
	patch_step(&h, &clip, &c, 3, event);                   /* (nothing more to put there) */
	CHECK(c.done);

	/* quitting (asked by Blue, to be replaced): the patches go */
	memset(mem_ptr(&mem, event), 0, 16);
	h.quit = true;
	helper_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK(c.done && !h.running && !h.quit && !h.patched);
	CHECK_EQ(mem_r32(&mem, ZERO_SCRAP_ENTRY), 0x1111);
	CHECK_EQ(mem_r32(&mem, PUT_SCRAP_ENTRY), 0x2222);
	CHECK_EQ(mem_r32(&mem, JGNE_FILTER), 0x3333);
	CHECK(!clip.listening);
	clip_free(&clip);
}

/* One installed by the version before (version 2: the clipboard, no scrolling): it switches modes, at its data's addresses */
static void test_helper_v2(void)
{
	struct helper h;
	struct clip clip = { .enabled = true };
	helper_load(&h, 2);
	video_init(&video, &mem, FB, FB_SIZE, 16600000);
	const uint32_t event = TOC + h.v2_extra + 8;
	struct ndrv_call c;

	CHECK(h.v2_extra != h.layout.extra && h.v2_extra != h.v1_extra);
	mem_w32(&mem, ZERO_SCRAP_ENTRY, 0x1111);
	helper_step(&h, &clip, &c, 0, 0);                       /* (says to install it again) */
	CHECK(h.running && h.old && !h.patched && !clip.listening);
	CHECK_EQ(mem_r32(&mem, ZERO_SCRAP_ENTRY), 0x1111);
	CHECK(c.tvector == IMPORT(IMP_WNE) && c.out[1] == event);
	memset(mem_ptr(&mem, event), 0, 16);
	video_request_size(&video, 800, 512);
	helper_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(IMP_GET_MAIN_DEVICE));
	helper_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0x5000);
	CHECK(c.tvector == IMPORT(IMP_DM_SET_DISPLAY_MODE) && c.out[2] == TOC + h.v2_extra + 24);
	helper_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(h.switches, 1);
	patch_step(&h, &clip, &c, 3, event);                    /* (its patches, were they in: left alone) */
	CHECK(c.done);
	quit(&h, &clip, event);
	clip_free(&clip);
}

/*
 * The wheel: in the program in front, the window under the pointer (a
 * test's: a window, its port, two scroll bars), the scroll bar's arrow
 * found and clicked; TrackControl's patch, given the click, holds it down
 * for the lines with the program's action procedure
 */
#define LM_MOUSE 0x830u
#define LM_WINDOW_LIST 0x9D6u
#define WINDOW 0x70000u
#define BAR 0x71000u                    /* the vertical scroll bar (a ControlRecord), then the horizontal one */
#define HANDLES 0x72000u                /* their master pointers */
#define EVENT 0x73000u
#define ACTION 0x7400u                  /* the program's action procedure (its address only) */
#define TRACK_CONTROL_ENTRY (0xE00 + 4 * 0x168)

static void bar(unsigned k, int16_t top, int16_t left, int16_t bottom, int16_t right, int16_t max, uint32_t next)
{
	uint32_t c = BAR + 0x100 * k;
	memset(mem_ptr(&mem, c), 0, 0x100);
	mem_w32(&mem, HANDLES + 4 * k, c);
	mem_w32(&mem, c, next);
	mem_w32(&mem, c + 4, WINDOW);
	mem_w16(&mem, c + 8, (uint16_t)top);
	mem_w16(&mem, c + 10, (uint16_t)left);
	mem_w16(&mem, c + 12, (uint16_t)bottom);
	mem_w16(&mem, c + 14, (uint16_t)right);
	mem_w8(&mem, c + 16, 1);                                /* visible */
	mem_w16(&mem, c + 22, (uint16_t)max);
}

/* The test's window: at (40, 10) on the screen, a scroll bar 200 high on its right and one 200 wide below */
static void wheel_window(void)
{
	memset(mem_ptr(&mem, WINDOW), 0, 160);
	mem_w32(&mem, LM_WINDOW_LIST, WINDOW);
	mem_w16(&mem, WINDOW + 8, (uint16_t)-40);               /* portBits.bounds: the window's place */
	mem_w16(&mem, WINDOW + 10, (uint16_t)-10);
	mem_w8(&mem, WINDOW + 110, 1);                          /* visible, */
	mem_w8(&mem, WINDOW + 111, 1);                          /* ... in front */
	mem_w32(&mem, WINDOW + 140, HANDLES);
	bar(0, -1, 200, 200, 216, 10, HANDLES + 4);
	bar(1, 199, -1, 215, 200, 0, 0);                        /* (nowhere to go) */
	mem_w32(&mem, LM_MOUSE, 140u << 16 | 100);              /* (in its contents) */
}

static void null_event(void)
{
	memset(mem_ptr(&mem, EVENT), 0, 16);
	mem_w32(&mem, EVENT + 6, 1234);                         /* (when) */
}

/* The event filter's front process check, shared by scrolling and redraw. */
static void wheel_front(struct helper *h, struct clip *clip, struct ndrv_call *c, bool front)
{
	patch_step(h, clip, c, 3, EVENT);
	CHECK_EQ(c->tvector, IMPORT(IMP_GET_CURRENT_PROCESS));
	uint32_t psn = c->out[0];
	mem_w32(&mem, psn, 0);
	mem_w32(&mem, psn + 4, 0x2B);
	patch_step(h, clip, c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c->tvector, IMPORT(IMP_GET_FRONT_PROCESS));
	patch_step(h, clip, c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c->tvector, IMPORT(IMP_SAME_PROCESS));
	mem_w8(&mem, c->out[2], front);
	patch_step(h, clip, c, NDRV_ENTRY_RESUME, 0);
}

/* System 7 needs its own QuickDraw globals before calling the Display Manager. */
static void test_system7_resize(void)
{
	struct helper h;
	struct clip clip = { 0 };
	struct ndrv_call c;
	const uint32_t graf = TEMP + 16, a5 = TEMP + 512;
	CHECK(helper_supports_resize(0x712) && helper_supports_resize(0x753));
	CHECK(!helper_supports_resize(0x760) && !helper_supports_resize(0x800));
	const uint32_t load_resource = 0xE00 + 4 * 0x1A2;
	for (unsigned pass = 0; pass < 5; pass++) {
		helper_load(&h, 6);
		h.early_version = pass == 2 ? 0x753 : 0x712;
		video_init(&video, &mem, FB, FB_SIZE, 16600000);
		mem_w32(&mem, 0x904, a5);
		mem_w32(&mem, a5, 0);
		mem_w32(&mem, 0xE00 + 4 * 0x6E, 0x4242);
		mem_w32(&mem, load_resource, 0x4343);
		mem_w32(&mem, TEMP, graf);
		helper_step(&h, &clip, &c, 0, 0);
		CHECK(h.patched && !helper_can_resize(&h));
		CHECK(c.tvector == IMPORT(IMP_TEMP_NEW_HANDLE) && c.out[0] == 272);
		helper_step(&h, &clip, &c, NDRV_ENTRY_RESUME, pass ? TEMP : 0);
		if (pass) {
			CHECK(c.tvector == IMPORT(IMP_HLOCK) && c.out[0] == TEMP);
			helper_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
			CHECK_EQ(c.tvector, IMPORT(IMP_CALL_UNIVERSAL_PROC));
			CHECK(c.out[0] == 0x4242 && c.out[1] == 0xC0 && c.out[2] == graf + 202);
			if (pass >= 2)
				mem_w32(&mem, a5, c.out[2]);  /* InitGraf installed thePort */
			helper_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
		}
		CHECK_EQ(c.tvector, IMPORT(IMP_WNE));
		if (pass >= 3) {
			CHECK_EQ(h.load_resource, 0x4343);
			CHECK_EQ(mem_r32(&mem, load_resource), graf + 224);
			CHECK_EQ(mem_r32(&mem, graf + 224), 0x2F2F0004);
			CHECK_EQ(mem_r32(&mem, graf + 230), 0x4343);
			CHECK_EQ(mem_r32(&mem, graf + 244), FOURCC('p', 'r', 'o', 'c'));
			CHECK_EQ(mem_r32(&mem, graf + 254), 0x3F3C8101);
			CHECK_EQ(mem_r16(&mem, graf + 262), 0xA0BD);
			CHECK_EQ(mem_r32(&mem, graf + 268), 0x4E740004);
		} else {
			CHECK(!h.load_resource && mem_r32(&mem, load_resource) == 0x4343);
		}
		CHECK(video_request_size(&video, 1000, 702));
		helper_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
		if (pass < 2) {
			CHECK(!helper_can_resize(&h) && c.tvector == IMPORT(IMP_WNE));
		} else {
			CHECK(helper_can_resize(&h) && c.tvector == IMPORT(IMP_GET_MAIN_DEVICE));
			helper_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0x5000);
			CHECK_EQ(c.tvector, IMPORT(IMP_DM_SET_DISPLAY_MODE));
			CHECK(c.out[3] == graf + 208 && !c.out[4]);
			CHECK_EQ(mem_r16(&mem, c.out[3]), 0x83);
			CHECK_EQ(mem_r32(&mem, c.out[3] + 2), video_mode_count + 1);
			CHECK_EQ(mem_r16(&mem, c.out[3] + 6), 0);
			driver(&video, NDRV_CONTROL, 10, c.out[3], 0);
			CHECK(video_width(&video) == 1000 && video_height(&video) == 702);
			helper_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
			CHECK(h.redraw_pending && h.switches == 1);
		}
		if (pass == 4)
			mem_w32(&mem, load_resource, 0x4545);  /* another extension patched over us */
		quit(&h, &clip, TOC + h.layout.extra + 8);
		CHECK_EQ(mem_r32(&mem, load_resource), pass == 4 ? 0x4545 : 0x4343);
		CHECK(!h.load_resource);
		CHECK(!h.graf && !helper_can_resize(&h));
	}
}

/* Mac OS 8.1: a resize with no clipboard or wheel still needs the event filter. */
static void test_helper_redraw(void)
{
	struct helper h;
	struct clip clip = { 0 };
	struct ndrv_call c;
	helper_load(&h, 6);
	h.early_version = 0x810;
	video_init(&video, &mem, FB, FB_SIZE, 16600000);
	helper_step(&h, &clip, &c, 0, 0);
	CHECK(h.patched && !h.redraw_pending);
	video_request_size(&video, 1024, 768);
	helper_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	helper_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0x5000);
	CHECK_EQ(c.tvector, IMPORT(IMP_DM_SET_DISPLAY_MODE));
	video.mode = c.out[1] - 1;
	helper_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK(h.redraw_pending && h.switches == 1);
	mem_w32(&mem, LM_WINDOW_LIST, WINDOW);
	mem_w32(&mem, 0x9EE, HANDLES);
	mem_w16(&mem, 0xBAA, 20);
	mem_w32(&mem, 0xE00 + 4 * 0xE4, 0x1111);
	mem_w32(&mem, 0xE00 + 4 * 0x10D, 0x2222);
	null_event();
	wheel_front(&h, &clip, &c, false);
	CHECK(c.done && h.redraw_pending);
	wheel_front(&h, &clip, &c, true);
	CHECK_EQ(c.tvector, IMPORT(IMP_CALL_UNIVERSAL_PROC));
	CHECK(c.out[0] == 0x1111 && c.out[1] == 0xFC0 && c.out[2] == HANDLES && c.out[4] == HANDLES);
	uint32_t rect = mem_r32(&mem, c.out[3]);
	CHECK_EQ(mem_r16(&mem, rect), 10);
	CHECK_EQ(mem_r32(&mem, rect + 2), 20u << 16);
	CHECK_EQ(mem_r32(&mem, rect + 6), (768u << 16) | 1024);
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(IMP_CALL_UNIVERSAL_PROC));
	CHECK(c.out[0] == 0x2222 && c.out[1] == 0x3C0 && c.out[2] == WINDOW && c.out[3] == HANDLES);
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(IMP_DRAW_MENU_BAR));
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK(c.done && !h.redraw_pending && !h.delivering);
	quit(&h, &clip, TOC + h.layout.extra + 8);
}

/* ... FindWindow: the window (inContent) */
static void found_window(struct helper *h, struct clip *clip, struct ndrv_call *c, int16_t part)
{
	CHECK_EQ(c->tvector, IMPORT(IMP_FIND_WINDOW));
	CHECK_EQ(c->out[0], mem_r32(&mem, LM_MOUSE));
	mem_w32(&mem, c->out[1], WINDOW);
	patch_step(h, clip, c, NDRV_ENTRY_RESUME, (uint32_t)(uint16_t)part);
}

/* ... TestControl, at (v, h) on the bar: its answer */
static void tested(struct helper *h, struct clip *clip, struct ndrv_call *c, unsigned k, int16_t v, int16_t x,
		   int16_t part)
{
	CHECK_EQ(c->tvector, IMPORT(IMP_TEST_CONTROL));
	CHECK_EQ(c->out[0], HANDLES + 4 * k);
	CHECK_EQ(c->out[1], (uint32_t)(uint16_t)v << 16 | (uint16_t)x);
	patch_step(h, clip, c, NDRV_ENTRY_RESUME, (uint32_t)(uint16_t)part);
}

/* The event made a click at (v, h) on the screen, and on to the program */
static void clicked(struct ndrv_call *c, int16_t v, int16_t x)
{
	CHECK(c->done);
	CHECK_EQ(mem_r16(&mem, EVENT), 1);                      /* mouseDown */
	CHECK_EQ(mem_r32(&mem, EVENT + 2), 0);
	CHECK_EQ(mem_r32(&mem, EVENT + 6), 1234);
	CHECK_EQ(mem_r16(&mem, EVENT + 10), (uint16_t)v);
	CHECK_EQ(mem_r16(&mem, EVENT + 12), (uint16_t)x);
	CHECK_EQ(mem_r16(&mem, EVENT + 14), 0);                 /* (the button down) */
}

/* The program's TrackControl, with its action procedure: the process it's called in, then the procedure's calls */
static void track(struct helper *h, struct clip *clip, struct ndrv_call *c, unsigned k, uint32_t proc, int16_t part,
		  unsigned lines)
{
	*c = (struct ndrv_call){ .mem = &mem, .entry = 4, .toc = TOC, .frame = FRAME + 0x100,
				 .arg = { HANDLES + 4 * k, 0x00500060, proc } };
	helper_call(h, c, &video, clip, &wheel);
	CHECK_EQ(c->tvector, IMPORT(IMP_GET_CURRENT_PROCESS));
	mem_w32(&mem, c->out[0], 0);
	mem_w32(&mem, c->out[0] + 4, 0x2B);
	patch_step(h, clip, c, NDRV_ENTRY_RESUME, 0);
	for (unsigned n = 0; n < lines; n++) {
		CHECK_EQ(c->tvector, IMPORT(IMP_CALL_UNIVERSAL_PROC));
		CHECK(c->out[0] == (proc == 0xFFFFFFFFu ? ACTION + 0x10 : proc) && c->out[1] == 0x2C0 &&
		      c->out[2] == HANDLES + 4 * k && c->out[3] == (uint32_t)part);
		patch_step(h, clip, c, NDRV_ENTRY_RESUME, 0);
	}
	CHECK(c->done && c->result == (uint32_t)part);
}

static void test_helper_wheel(void)
{
	struct helper h;
	struct clip clip = { 0 };
	helper_load(&h, 6);
	wheel.enabled = true;
	video_init(&video, &mem, FB, FB_SIZE, 16600000);
	struct ndrv_call c;

	/* main: patches TrackControl too, and filters events, for the wheel alone */
	mem_w32(&mem, TRACK_CONTROL_ENTRY, 0x4444);
	mem_w32(&mem, JGNE_FILTER, 0);
	helper_step(&h, &clip, &c, 0, 0);
	CHECK(h.patched && !clip.listening);
	check_descriptor(mem_r32(&mem, TRACK_CONTROL_ENTRY), 0xFE0, TOC + h.layout.entry[4]);
	uint32_t filter = mem_r32(&mem, JGNE_FILTER);
	CHECK_EQ(mem_r16(&mem, filter + 16), 0x4E75);           /* (no filter before it) */

	/* TrackControl, but for the wheel's click: the routine patched over */
	*(&c) = (struct ndrv_call){ .mem = &mem, .entry = 4, .toc = TOC, .frame = FRAME + 0x100,
				    .arg = { HANDLES, 0x00500060, ACTION } };
	helper_call(&h, &c, &video, &clip, &wheel);
	CHECK(c.tvector == IMPORT(IMP_CALL_UNIVERSAL_PROC) && c.out[0] == 0x4444 && c.out[1] == 0xFE0 &&
	      c.out[2] == HANDLES && c.out[3] == 0x00500060 && c.out[4] == ACTION);
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 21);
	CHECK(c.done && c.result == 21);

	/* three lines down: the bar's down arrow at its end, clicked, held for three lines */
	wheel_window();
	null_event();
	wheel_turn(&wheel, 0, -3 * WHEEL_LINE, 0, true);
	CHECK(wheel_wake(&wheel) && !wheel_wake(&wheel));
	wheel_front(&h, &clip, &c, true);
	found_window(&h, &clip, &c, 3);
	tested(&h, &clip, &c, 0, 192, 208, 21);
	clicked(&c, 232, 218);
	CHECK(!wheel.lines[0] && !wheel.lines[1]);
	track(&h, &clip, &c, 0, ACTION, 21, 3);
	CHECK_EQ(wheel.scrolled, 3);
	patch_step(&h, &clip, &c, 3, EVENT);                    /* (taken: nothing more) */
	CHECK(c.done);

	/* the key that woke the program: a null event to it; two lines up, Mac OS 9's arrows together at the end:
	 * the up arrow found second from it; the control's own action procedure (TrackControl given -1) */
	memset(mem_ptr(&mem, EVENT), 0, 16);
	mem_w16(&mem, EVENT, 3);
	mem_w32(&mem, EVENT + 2, WHEEL_WAKE_KEY << 8 | 0x10);
	mem_w32(&mem, EVENT + 6, 1234);
	wheel_turn(&wheel, 0, 2 * WHEEL_LINE, 0, true);
	CHECK(wheel.woke);                                      /* (the first's key, yet to come) */
	mem_w32(&mem, BAR + 32, ACTION + 0x10);
	wheel_front(&h, &clip, &c, true);
	CHECK(!wheel.woke);
	found_window(&h, &clip, &c, 3);
	tested(&h, &clip, &c, 0, 7, 208, 22);                   /* (the page up part, there) */
	tested(&h, &clip, &c, 0, 176, 208, 20);
	clicked(&c, 216, 218);
	track(&h, &clip, &c, 0, 0xFFFFFFFFu, 20, 2);
	CHECK_EQ(wheel.scrolled, 5);

	/* a program without an action procedure: a line a click (the rest wait for the next) */
	null_event();
	wheel_turn(&wheel, 0, -2 * WHEEL_LINE, 0, true);
	wheel_front(&h, &clip, &c, true);
	found_window(&h, &clip, &c, 3);
	tested(&h, &clip, &c, 0, 192, 208, 21);
	clicked(&c, 232, 218);
	mem_w32(&mem, BAR + 32, 0);
	track(&h, &clip, &c, 0, 0xFFFFFFFFu, 21, 0);
	CHECK(wheel.scrolled == 6 && wheel.lines[1] == -1);
	wheel.lines[1] = 0;

	/* sideways, where the bar has nowhere to go: taken, nothing done */
	null_event();
	wheel_turn(&wheel, 2 * WHEEL_LINE, 0, 0, true);
	wheel_front(&h, &clip, &c, true);
	found_window(&h, &clip, &c, 3);
	CHECK(c.done && mem_r16(&mem, EVENT) == 0);
	int32_t dx, dy;
	CHECK(!wheel_keys(&wheel, &dx, &dy) && !wheel.lines[0]);

	/* the desktop, and a window without scroll bars: the arrow keys */
	null_event();
	wheel_turn(&wheel, 0, -WHEEL_LINE, 0, true);
	wheel_front(&h, &clip, &c, true);
	found_window(&h, &clip, &c, 0);
	CHECK(c.done && mem_r16(&mem, EVENT) == 0);
	CHECK(wheel_keys(&wheel, &dx, &dy) && dx == 0 && dy == -1);
	mem_w32(&mem, WINDOW + 140, 0);
	wheel_turn(&wheel, 0, -WHEEL_LINE, 0, true);
	wheel_front(&h, &clip, &c, true);
	found_window(&h, &clip, &c, 3);
	CHECK(c.done && wheel_keys(&wheel, &dx, &dy) && dy == -1);
	mem_w32(&mem, WINDOW + 140, HANDLES);

	/* a window in back (not highlighted): nowhere */
	mem_w8(&mem, WINDOW + 111, 0);
	wheel_turn(&wheel, 0, -WHEEL_LINE, 0, true);
	wheel_front(&h, &clip, &c, true);
	found_window(&h, &clip, &c, 3);
	CHECK(c.done && !wheel_keys(&wheel, &dx, &dy) && !wheel.lines[1]);
	mem_w8(&mem, WINDOW + 111, 1);

	/* a program in back: the lines wait (for the one in front) */
	wheel_turn(&wheel, 0, -WHEEL_LINE, 0, true);
	wheel_front(&h, &clip, &c, false);
	CHECK(c.done && wheel.lines[1] == -1);

	/* a real event: left alone, the lines wait */
	memset(mem_ptr(&mem, EVENT), 0, 16);
	mem_w16(&mem, EVENT, 1);
	patch_step(&h, &clip, &c, 3, EVENT);
	CHECK(c.done && wheel.lines[1] == -1);

	/* a click the program doesn't take to TrackControl: its lines tried once more, then let go */
	null_event();
	wheel_front(&h, &clip, &c, true);
	found_window(&h, &clip, &c, 3);
	tested(&h, &clip, &c, 0, 192, 208, 21);
	clicked(&c, 232, 218);
	null_event();
	wheel_front(&h, &clip, &c, true);                       /* (again) */
	found_window(&h, &clip, &c, 3);
	tested(&h, &clip, &c, 0, 192, 208, 21);
	clicked(&c, 232, 218);
	null_event();
	patch_step(&h, &clip, &c, 3, EVENT);
	CHECK(c.done && mem_r16(&mem, EVENT) == 0 && !wheel.lines[1]);
	/* ... and TrackControl afterwards: the routine patched over */
	*(&c) = (struct ndrv_call){ .mem = &mem, .entry = 4, .toc = TOC, .frame = FRAME + 0x100,
				    .arg = { HANDLES, 0x00500060, ACTION } };
	helper_call(&h, &c, &video, &clip, &wheel);
	CHECK(c.tvector == IMPORT(IMP_CALL_UNIVERSAL_PROC) && c.out[0] == 0x4444);
	CHECK_EQ(wheel.scrolled, 6);
}

/* Version 3 (before seamless Go menu) continues switching modes at its own data offset */
static void test_helper_v3(void)
{
	struct helper h;
	struct clip clip = { .enabled = true };
	helper_load(&h, 3);
	video_init(&video, &mem, FB, FB_SIZE, 16600000);
	const uint32_t event = TOC + h.v3_extra + 8;
	struct ndrv_call c;

	CHECK(h.v3_extra != h.layout.extra && h.v3_extra != h.v2_extra);
	helper_step(&h, &clip, &c, 0, 0);
	CHECK(h.running && h.old && !h.patched);
	CHECK(c.tvector == IMPORT(IMP_WNE) && c.out[1] == event);
	memset(mem_ptr(&mem, event), 0, 16);
	video_request_size(&video, 800, 512);
	helper_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(IMP_GET_MAIN_DEVICE));
	helper_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0x5000);
	CHECK(c.tvector == IMPORT(IMP_DM_SET_DISPLAY_MODE) && c.out[2] == TOC + h.v3_extra + 24);
	helper_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(h.switches, 1);
	quit(&h, &clip, event);
}

/* Seamless mode: Finder's Go menu (volumes + Trash) and opening disks via 'aevt' 'odoc' */
static void test_helper_seamless(unsigned version)
{
	struct helper h;
	struct clip clip = { 0 };
	helper_load(&h, version);
	h.seamless_enabled = true;
	h.seamless = true;
	video_init(&video, &mem, FB, FB_SIZE, 16600000);
	const uint32_t event = TOC + (version == 5 ? 176 : h.layout.extra) + 8;
	struct ndrv_call c;

	/* Finder is current; one online volume "Macintosh HD" (-1) in VCB queue */
	memcpy(mem_ptr(&mem, 0x02E0), "\x06" "Finder", 7);
	memcpy(mem_ptr(&mem, 0x0910), "\x06" "Finder", 7);
	mem_w32(&mem, 0x0356 + 2, 0x80000);
	memset(mem_ptr(&mem, 0x80000), 0, 96);
	memcpy(mem_ptr(&mem, 0x80000 + 44), "\x0C" "Macintosh HD", 13);
	mem_w16(&mem, 0x80000 + 72, 8);                         /* vcbDrvNum */
	mem_w16(&mem, 0x80000 + 78, (uint16_t)-1);              /* vcbVRefNum */

	/* Empty MenuList at 0x0A1C -> handle 0x81000 -> block 0x81100 */
	mem_w32(&mem, 0x0A1C, 0x81000);
	mem_w32(&mem, 0x81000, 0x81100);
	mem_w16(&mem, 0x81100, 0);                              /* lastMenu = 0 */

	#define MENU_SELECT_ENTRY (0xE00 + 4 * 0x13D)
	mem_w32(&mem, MENU_SELECT_ENTRY, 0x5555);
	mem_w32(&mem, JGNE_FILTER, 0);
	helper_step(&h, &clip, &c, 0, 0);
	CHECK(h.patched);
	CHECK_EQ(c.out[1], event);
	check_descriptor(mem_r32(&mem, MENU_SELECT_ENTRY), 0xF0, TOC + (version == 5 ? 168 : h.layout.entry[5]));

	/* Filter in Finder while in background: records Finder's PSN, leaves front app's menu bar untouched */
	null_event();
	patch_step(&h, &clip, &c, 3, EVENT);
	CHECK_EQ(c.tvector, IMPORT(IMP_GET_CURRENT_PROCESS));
	mem_w32(&mem, c.out[0], 0);
	mem_w32(&mem, c.out[0] + 4, 0x2001);
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(IMP_GET_FRONT_PROCESS));
	mem_w32(&mem, c.out[0], 0);
	mem_w32(&mem, c.out[0] + 4, 0x2002);
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(IMP_SAME_PROCESS));
	mem_w8(&mem, c.out[2], 0);
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK(c.done && h.finder_known && !helper_finder_front(&h));

	/* Filter in Finder while in front: creates and inserts Go menu (ID 23917) */
	patch_step(&h, &clip, &c, 3, EVENT);
	CHECK_EQ(c.tvector, IMPORT(IMP_GET_CURRENT_PROCESS));
	mem_w32(&mem, c.out[0], 0);
	mem_w32(&mem, c.out[0] + 4, 0x2001);
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(IMP_GET_FRONT_PROCESS));
	mem_w32(&mem, c.out[0], 0);
	mem_w32(&mem, c.out[0] + 4, 0x2001);
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(IMP_SAME_PROCESS));
	mem_w8(&mem, c.out[2], 1);
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK(helper_finder_front(&h));
	CHECK_EQ(c.tvector, IMPORT(IMP_NEW_MENU));
	CHECK_EQ(c.out[0], 23917);
	mem_w32(&mem, 0x82000, 0x82100);                        /* MenuHandle -> MenuRecord */
	mem_w16(&mem, 0x82100, 23917);                          /* menuID */
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0x82000);
	CHECK(c.tvector == IMPORT(IMP_INSERT_MENU) && c.out[0] == 0x82000 && c.out[1] == 0);
	/* Simulate InsertMenu adding it to MenuList */
	mem_w16(&mem, 0x81100, 6);
	mem_w32(&mem, 0x81100 + 6, 0x82000);
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(IMP_DRAW_MENU_BAR));
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK(c.done);

	/* MenuSelect in Finder: populates Go ("Macintosh HD", "(-", "Trash") and chooses item 1 */
	patch_step(&h, &clip, &c, 5, 0x000A0090);
	CHECK_EQ(c.tvector, IMPORT(IMP_COUNT_M_ITEMS));
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(IMP_APPEND_MENU));           /* blank slot for vol 1 */
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(IMP_SET_MENU_ITEM_TEXT));    /* "Macintosh HD" */
	CHECK(!memcmp(mem_ptr(&mem, c.out[2]), "\x0C" "Macintosh HD", 13));
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(IMP_APPEND_MENU));           /* separator "(-" */
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(IMP_APPEND_MENU));           /* "Trash" */
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK(c.tvector == IMPORT(IMP_CALL_UNIVERSAL_PROC) && c.out[0] == 0x5555);
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, (23917u << 16) | 1u);
	CHECK_EQ(c.tvector, IMPORT(IMP_HILITE_MENU));
	CHECK(h.open_kind == HELPER_OPEN_VOLUME && h.open_vref == -1);
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK(c.done && c.result == 0);

	/* Next look() step sends the open event to 'MACS' for (-1, fsRtDirID). */
	h.early_version = version == 6 ? 0x712 : 0;
	memset(mem_ptr(&mem, event), 0, 16);
	helper_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(IMP_FS_MAKE_FSSPEC));
	CHECK_EQ(c.out[0], (uint32_t)-1);
	CHECK_EQ(c.out[1], 2);
	uint32_t spec = c.out[3];
	helper_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(IMP_AE_CREATE_DESC));        /* 'sign' 'MACS' */
	helper_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(IMP_AE_CREATE_APPLE_EVENT));
	CHECK_EQ(c.out[1], h.early_version ? FOURCC('o', 'p', 'e', 'n') : FOURCC('o', 'd', 'o', 'c'));
	helper_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	if (h.early_version) {
		CHECK_EQ(c.tvector, IMPORT(IMP_CALL_UNIVERSAL_PROC));
		CHECK_EQ(mem_r32(&mem, c.out[0] + 6), 0x7002A823);
		CHECK(c.out[1] == 0xFE0 && c.out[2] == 0 && c.out[3] == spec);
		CHECK_EQ(mem_r32(&mem, c.out[4] - 4), FOURCC('a', 'l', 'i', 's'));
	} else {
		CHECK_EQ(c.tvector, IMPORT(IMP_AE_CREATE_DESC));
		CHECK_EQ(c.out[0], FOURCC('f', 's', 's', ' '));
	}
	helper_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(IMP_AE_PUT_PARAM_DESC));     /* '----' */
	helper_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(IMP_AE_SEND));
	helper_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(IMP_AE_DISPOSE_DESC));
	helper_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(IMP_AE_DISPOSE_DESC));
	helper_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(IMP_AE_DISPOSE_DESC));
	helper_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(IMP_WNE));
	CHECK_EQ(h.opens, 1);

	/* Seamless off: removes Go menu from Finder's menu bar */
	h.seamless = false;
	patch_step(&h, &clip, &c, 3, EVENT);
	CHECK_EQ(c.tvector, IMPORT(IMP_GET_CURRENT_PROCESS));
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(IMP_GET_FRONT_PROCESS));
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(IMP_SAME_PROCESS));
	mem_w8(&mem, c.out[2], 1);
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(IMP_DELETE_MENU));
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(IMP_DISPOSE_MENU));
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK_EQ(c.tvector, IMPORT(IMP_DRAW_MENU_BAR));
	patch_step(&h, &clip, &c, NDRV_ENTRY_RESUME, 0);
	CHECK(c.done);

	quit(&h, &clip, event);
}

/* Blue Printer: what Desktop Printing reads in the files (the structure Desktop Printer Utility's LPR printers have) */
static void test_desktop_printer(void)
{
	static struct tools_printer p;
	CHECK_EQ(tools_printer(&p, "Blue Printer", "10.0.2.5", "blue"), 0);
	const struct hfs_file *conf = &p.files[0], *icon = &p.files[1];
	CHECK(!strcmp(conf->name, "Configuration") && conf->type == FOURCC('d', 't', 'p', 'c') &&
	      conf->creator == FOURCC('d', 'c', 'd', 'c') && conf->finder_flags == 0x4000 && conf->data_len == 0);
	CHECK(!strcmp(icon->name, "Icon\r") && icon->type == FOURCC('i', 'c', 'o', 'n') &&
	      icon->creator == FOURCC('M', 'A', 'C', 'S') && icon->finder_flags == 0x4000 && icon->data_len == 0);
	CHECK(p.folder_info[8] == 0x07 && p.folder_info[9] == 0xE0);            /* a custom icon, inited, ... */
	CHECK(p.folder_info[10] == 0 && p.folder_info[11] == 0 && p.folder_info[12] == 0 && p.folder_info[13] == 0);  /* not placed */
	uint32_t len;
	const uint8_t *r = find_resource(conf->rsrc, FOURCC('c', 'n', 'f', 'g'), 1, &len);
	CHECK(r && len == 40 && !memcmp(r, "nlprNLPR\x0d" "LaserWriter 8", 22) && r[22] == 0);
	r = find_resource(conf->rsrc, FOURCC('P', 'A', 'P', 'A'), (int16_t)0xE000, &len);
	CHECK(r && len == 1024);
	if (r && len == 1024) {
		CHECK(!memcmp(r, "\x0c" "Blue Printer" "\x0b" "LaserWriter" "\x04" "=LPR", 1 + 12 + 1 + 11 + 1 + 4));
		static const char tags[] = "TAGS\0\2\0\4Q   \0\4blueTCP \0\x08" "10.0.2.5TYPE\0\4=LPR";
		CHECK(!memcmp(r + 104, tags, sizeof tags - 1));
		CHECK(r[104 + sizeof tags - 1] == 0 && r[len - 1] == 0);          /* (zeros after the tags) */
	}
	r = find_resource(conf->rsrc, FOURCC('S', 'T', 'R', '#'), 128, &len);
	CHECK(r && len == 2 + 5 + 13 + 12 && !memcmp(r, "\0\3\x04=LPR\x0c" "Blue Printer\x0b" "LaserWriter", len));
	r = find_resource(conf->rsrc, FOURCC('P', 'O', 'R', 'T'), 128, &len);
	CHECK(r && len == 1 && r[0] == 0xFF);
	r = find_resource(conf->rsrc, FOURCC('s', 't', 'o', 'p'), 0, &len);
	CHECK(r && len == 2);
	r = find_resource(conf->rsrc, FOURCC('S', 'I', 'Z', 'E'), -1, &len);
	CHECK(r && len == 10);
	static const struct { char type[5]; uint32_t len; } art[] = { { "ICN#", 256 }, { "icl4", 512 }, { "icl8", 1024 },
								       { "ics#", 64 }, { "ics4", 128 }, { "ics8", 256 } };
	for (unsigned k = 0; k < 6; k++) {
		uint32_t type = FOURCC(art[k].type[0], art[k].type[1], art[k].type[2], art[k].type[3]), l2;
		const uint8_t *a = find_resource(conf->rsrc, type, 8192, &len), *b = find_resource(conf->rsrc, type, (int16_t)36864, &l2);
		CHECK(a && b && len == art[k].len && l2 == art[k].len);
		const uint8_t *c = find_resource(icon->rsrc, type, -16455, &l2);   /* the folder's own icon, the same art */
		CHECK(c && l2 == art[k].len && a && !memcmp(a, c, art[k].len));
	}
	/* a name, address or queue that doesn't fit isn't made */
	CHECK_EQ(tools_printer(&p, "", "10.0.2.5", "blue"), -1);
	CHECK_EQ(tools_printer(&p, "x", "10.0.2.5", "0123456789012345678901234567890123456789012345678901234567890123456789"), -1);
	CHECK_EQ(tools_printer(&p, "Blue Printer", "10.0.2.5", "blue"), 0);
}

void test_tools(void)
{
	test_rsrc();
	test_hfs_files();
	test_fragments();
	test_exports();
	test_many_exports();
	test_volume();
	test_icons();
	test_desktop_printer();
	if (mem_init(&mem)) {
		CHECK(!"mem_init");
		return;
	}
	mem_map(&mem, 0, 0x100000, MEM_RW);
	mem_map(&mem, FB, FB_SIZE, MEM_RW);
	test_custom_modes();
	test_helper();
	test_helper_v1();
	test_helper_v2();
	test_helper_v3();
	test_helper_clipboard();
	test_system7_resize();
	test_helper_redraw();
	test_helper_wheel();
	test_helper_seamless(4);
	test_helper_seamless(5);
	test_helper_seamless(6);
	mem_free(&mem);
}
