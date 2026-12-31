#include "test.h"
#include "../src/vmx.h"
#include "../src/be.h"

enum { A = 17, B = 29, C = 31, CR = 0x123456fd, NJ = 0x10000 };

static uint32_t insn(unsigned d, unsigned xo)
{
	return (4u << 26) | (d << 21) | (A << 16) | (B << 11) | xo;
}

static void check(const struct ppc_cpu *src, unsigned xo, const uint8_t *expected,
		  unsigned sat, uint32_t cr)
{
	const unsigned dst[] = {0, A, B, C};
	for (unsigned k = 0; k < 4; k++) {
		struct ppc_cpu c = *src;
		c.cr = CR;
		c.vmx.vscr = NJ | (k == 3); /* SAT stays set even on exact results */
		c.xer = XER_SO | XER_CA;
		uint32_t i = insn(dst[k], xo);
		CHECK(vmx_int(&c, i));
		if (memcmp(c.vmx.vr[dst[k]], expected, 16)) {
			fprintf(stderr, "VMX result for %08x:\n", i);
			for (unsigned j = 0; j < 16; j += 4)
				CHECK_EQ(be32(c.vmx.vr[dst[k]] + j), be32(expected + j));
		}
		CHECK_EQ(c.vmx.vscr, NJ | sat | (k == 3));
		CHECK_EQ(c.cr, cr);
		CHECK_EQ(c.xer, XER_SO | XER_CA);
		for (unsigned r = 0; r < 32; r++)
			if (r != dst[k])
				CHECK(!memcmp(c.vmx.vr[r], src->vmx.vr[r], 16));
	}
}

/* Repeat a four-element pattern at each element width. */
static void pattern(uint8_t *p, unsigned n, const uint32_t v[4])
{
	for (unsigned j = 0; j < 16; j += n) {
		uint8_t tmp[4];
		put_be32(tmp, v[(j / n) % 4]);
		memcpy(p + j, tmp + 4 - n, n);
	}
}

static void lanes(unsigned width)
{
	struct ppc_cpu c = {0};
	unsigned n = 1u << width;
	uint32_t h = 1u << (8 * n - 1), m = h - 1, u = h + m;
	pattern(c.vmx.vr[A], n, (uint32_t[]){h, m, u, 3});
	pattern(c.vmx.vr[B], n, (uint32_t[]){u, 2, 1, 4});
	const struct {
		unsigned op, sat;
		uint32_t result[4];
	} cases[] = {
		{0x000, 0, {m, h+1, 0, 7}},
		{0x400, 0, {h+1, m-2, u-1, u}},
		{0x200, 1, {u, h+1, u, 7}},
		{0x600, 1, {0, m-2, u-1, 0}},
		{0x300, 1, {h, m, 0, 7}},
		{0x700, 0, {h+1, m-2, u-1, u}},
		{0x002, 0, {u, m, u, 4}},
		{0x102, 0, {u, m, 1, 4}},
		{0x202, 0, {h, 2, 1, 3}},
		{0x302, 0, {h, 2, u, 3}},
		{0x402, 0, {h+h/2, h/2+1, h, 4}},
		{0x502, 0, {0u-h/2, h/2+1, 0, 4}},
	};
	uint8_t out[16];
	for (unsigned k = 0; k < sizeof cases / sizeof cases[0]; k++) {
		pattern(out, n, cases[k].result);
		check(&c, cases[k].op | (width << 6), out, cases[k].sat, CR);
	}
	pattern(c.vmx.vr[B], n, (uint32_t[]){1, u, 1, 3});
	pattern(out, n, (uint32_t[]){h, m, u-1, 0});
	check(&c, 0x700 | (width << 6), out, 1, CR);
	if (n == 4) {
		pattern(out, n, (uint32_t[]){0, 1, 1, 0});
		check(&c, 0x180, out, 0, CR);
		pattern(out, n, (uint32_t[]){1, 0, 1, 1});
		check(&c, 0x580, out, 0, CR);
	}
	const unsigned cmp[] = {0x006, 0x206, 0x306};
	const uint32_t masks[][4] = {{0, 0, 0, u}, {u, 0, u, 0}, {0, u, 0, 0}};
	for (unsigned k = 0; k < 3; k++) {
		unsigned xo = cmp[k] | (width << 6);
		pattern(out, n, masks[k]);
		check(&c, xo, out, 0, CR);
		check(&c, xo | 0x400, out, 0, 0x1234560d);
		struct ppc_cpu equal = c;
		memcpy(equal.vmx.vr[B], c.vmx.vr[A], 16);
		memset(out, k == 0 ? 255 : 0, 16);
		check(&equal, xo | 0x400, out, 0, k == 0 ? 0x1234568d : 0x1234562d);
	}
	/* Exact limits must not raise SAT. */
	memset(c.vmx.vr[B], 0, 16);
	for (unsigned op = 0x200; op <= 0x700; op += 0x100)
		if (op & 0x200)
			check(&c, op | (width << 6), c.vmx.vr[A], 0, CR);
}

static void words(uint8_t *p, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
	pattern(p, 4, (uint32_t[]){a, b, c, d});
}

static void result(const struct ppc_cpu *src, unsigned xo, unsigned sat,
		   uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
	uint8_t out[16];
	words(out, a, b, c, d);
	check(src, xo, out, sat, CR);
}

static void products(void)
{
	struct ppc_cpu c = {0};
	words(c.vmx.vr[A], 0x80ff7f01, 0xffff8000, 0, 0x00010002);
	words(c.vmx.vr[B], 0xff020180, 0xffff8000, 0, 0x00030004);
	result(&c, 0x008, 0, 0x01fe0080, 0xfe010000, 0, 0x00030008);
	result(&c, 0x108, 0, 0xfffeff80, 0x00010000, 0, 0x00030008);
	result(&c, 0x208, 0, 0x7f80007f, 0xfe014000, 0, 0);
	result(&c, 0x308, 0, 0x0080007f, 0x00014000, 0, 0);
	result(&c, 0x048, 0, 0xbe8180, 0x40000000, 0, 8);
	result(&c, 0x148, 0, 0xbe8180, 0x40000000, 0, 8);
	result(&c, 0x248, 0, 0x807f02fe, 0xfffe0001, 0, 3);
	result(&c, 0x348, 0, 0x007e02fe, 1, 0, 3);
	put_be16(c.vmx.vr[B] + 6, 1);
	result(&c, 0x048, 0, 0xbe8180, 0x00008000, 0, 8);
	result(&c, 0x148, 0, 0xbe8180, 0xffff8000, 0, 8);

	unsigned vc = C << 6;
	words(c.vmx.vr[A], 0x80008000, 0xffffffff, 0x80008000, 0x00010002);
	words(c.vmx.vr[B], 0x80008000, 0xffffffff, 0x7fff7fff, 0x00030004);
	words(c.vmx.vr[C], 0, 1, 0x80000000, 0xfffffff8);
	result(&c, vc | 0x24, 0, 0x8000, 0x3f805, 0x80007f00, 3);
	result(&c, vc | 0x25, 0, 0xffff8000, 0xfffffc05, 0x7fff8100, 3);
	result(&c, vc | 0x26, 0, 0x80000000, 0xfffc0003, 0xffff0000, 3);
	result(&c, vc | 0x27, 1, 0x80000000, 0xffffffff, 0xffff0000, 0xffffffff);
	result(&c, vc | 0x28, 0, 0x80000000, 3, 0x10000, 3);
	result(&c, vc | 0x29, 1, 0x7fffffff, 3, 0x80000000, 3);
	/* The accumulator can rescue an intermediate overflow. */
	words(c.vmx.vr[C], 0xffffffff, 1, 0, 0xfffffff8);
	result(&c, vc | 0x29, 0, 0x7fffffff, 3, 0x80010000, 3);

	words(c.vmx.vr[A], 0x80008000, 0xffff0001, 0xffff0001, 0x80007fff);
	words(c.vmx.vr[B], 0x80008000, 0x40004000, 0x00010001, 0x7fff7fff);
	words(c.vmx.vr[C], 0x0000ffff, 0x00010002, 0x0000ffff, 0x80007fff);
	result(&c, vc | 0x20, 1, 0x7fff7fff, 0x00000002, 0xffffffff, 0x80007fff);
	result(&c, vc | 0x21, 1, 0x7fff7fff, 0x00010003, 0x0000ffff, 0x80007fff);
	result(&c, vc | 0x22, 0, 0x0000ffff, 0xc0014002, 0xffff0000, 0x00008000);
	/* All four operands name the same register. */
	words(c.vmx.vr[C], 0x00010002, 0x00030004, 0xffff0001, 0x80008000);
	CHECK(vmx_int(&c, (4u << 26) | (C << 21) | (C << 16) | (C << 11) | vc | 0x22));
	CHECK_EQ(be64(c.vmx.vr[C]), UINT64_C(0x00020006000c0014));
	CHECK_EQ(be64(c.vmx.vr[C] + 8), UINT64_C(0x0000000280008000));
}

static void sums(void)
{
	struct ppc_cpu c = {0};
	words(c.vmx.vr[A], 0xff010203, 0x80008000, 0x00010002, 0xffffffff);
	words(c.vmx.vr[B], 10, 0x80000000, 0x7ffffffe, 0xfffffff0);
	result(&c, 0x608, 1, 271, 0x80000100, 0x80000001, 0xffffffff);
	result(&c, 0x708, 1, 15, 0x80000000, 0x7fffffff, 0xffffffec);
	result(&c, 0x648, 1, 270, 0x80000000, 0x7fffffff, 0xffffffee);
	words(c.vmx.vr[A], 0x7fffffff, 0x7fffffff, 0x80000000, 0x80000000);
	words(c.vmx.vr[B], 11, 0x80000000, 33, 7);
	result(&c, 0x688, 1, 0, 0x7ffffffe, 0, 0x80000000);
	result(&c, 0x788, 0, 0, 0, 0, 5);
	words(c.vmx.vr[A], 0x7fffffff, 0, 0, 0);
	result(&c, 0x788, 1, 0, 0, 0, 0x7fffffff);
}

static void decode(void)
{
	/* Enumerate the entire secondary opcode space, including all vC choices. */
	bool valid[2048] = {false};
	const unsigned sized[] = {0, 0x400, 0x200, 0x600, 0x300, 0x700, 2, 0x102,
		0x202, 0x302, 0x402, 0x502, 6, 0x406, 0x206, 0x606, 0x306, 0x706};
	const unsigned fixed[] = {0x180, 0x580, 8, 0x48, 0x108, 0x148, 0x208, 0x248,
		0x308, 0x348, 0x608, 0x648, 0x688, 0x708, 0x788};
	const unsigned va[] = {32, 33, 34, 36, 37, 38, 39, 40, 41};
	for (unsigned k = 0; k < sizeof sized / sizeof sized[0]; k++)
		for (unsigned w = 0; w < 3; w++)
			valid[sized[k] + 64 * w] = true;
	for (unsigned k = 0; k < sizeof fixed / sizeof fixed[0]; k++)
		valid[fixed[k]] = true;
	for (unsigned k = 0; k < sizeof va / sizeof va[0]; k++)
		for (unsigned r = 0; r < 32; r++)
			valid[va[k] + 64 * r] = true;
	struct ppc_cpu c = {0}, before;
	memset(c.vmx.vr, 0x55, sizeof c.vmx.vr);
	c.cr = CR;
	memcpy(&before, &c, sizeof c);
	for (unsigned xo = 0; xo < 2048; xo++) {
		CHECK_EQ(vmx_int(&c, insn(0, xo)), valid[xo]);
		if (valid[xo])
			memcpy(&c, &before, sizeof c);
		CHECK(!vmx_int(&c, insn(0, xo) ^ (1u << 26)));
		CHECK(!memcmp(&c, &before, sizeof c));
	}
}

void test_vmx_int(void)
{
	decode();
	for (unsigned width = 0; width < 3; width++)
		lanes(width);
	products();
	sums();
}
