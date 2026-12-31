#include <string.h>

#include "../src/vmx.h"
#include "test.h"

static uint32_t vx(unsigned d, unsigned a, unsigned b, unsigned xo)
{
	return 4u << 26 | d << 21 | a << 16 | b << 11 | xo;
}

/* Try a separate destination and each source register (including VC). */
static void check_result(const struct ppc_cpu *src, unsigned a, unsigned b, unsigned xo,
                         const uint8_t expected[16], bool sat)
{
	const unsigned dest[] = {0, 1, 2, 31};
	for (unsigned k = 0; k < 4; k++) {
		struct ppc_cpu c = *src;
		struct vmx_state want = src->vmx;
		memcpy(want.vr[dest[k]], expected, 16);
		want.vscr |= sat;
		uint32_t i = vx(dest[k], a, b, xo);
		CHECK(vmx_perm(&c, i));
		if (memcmp(&c.vmx, &want, sizeof want)) {
			fprintf(stderr, "VMX instruction %08x\n", (unsigned)i);
			CHECK_EQ(c.vmx.vscr, want.vscr);
			CHECK(!memcmp(c.vmx.vr, want.vr, sizeof want.vr));
		}
	}
}

static void logical(void)
{
	struct ppc_cpu c = {0};
	uint8_t result[16];
	c.vmx.vscr = 0x10001;
	memset(c.vmx.vr[1], 0xac, 16);
	memset(c.vmx.vr[2], 0x69, 16);
	memset(c.vmx.vr[31], 0x55, 16);
	const unsigned op[] = {1028, 1092, 1156, 1220, 1284, 31 * 64 + 42};
	const uint8_t value[] = {0x28, 0x84, 0xed, 0xc5, 0x12, 0xe9};
	for (unsigned k = 0; k < 6; k++) {
		memset(result, value[k], 16);
		check_result(&c, 1, 2, op[k], result, false);
	}
}

static void rearrange(void)
{
	struct ppc_cpu c = {0};
	uint8_t result[16];
	for (unsigned j = 0; j < 16; j++) {
		c.vmx.vr[1][j] = j;
		c.vmx.vr[2][j] = j + 16;
		result[j] = j % 2 ? 15 - j : 31 - j;
		c.vmx.vr[31][j] = 0xe0 | result[j];
	}
	check_result(&c, 1, 2, 31 * 64 + 43, result, false);
	for (unsigned n = 0; n < 16; n++) {
		for (unsigned j = 0; j < 16; j++)
			result[j] = j + n;
		check_result(&c, 1, 2, n * 64 + 44, result, false);
	}
	for (unsigned k = 0; k < 3; k++) {
		unsigned size = 1u << k;
		for (unsigned low = 0; low < 2; low++) {
			for (unsigned j = 0; j < 16; j++) {
				unsigned lane = j / size;
				result[j] = low * 8 + lane % 2 * 16 + lane / 2 * size + j % size;
			}
			check_result(&c, 1, 2, 12 + k * 64 + low * 256, result, false);
		}
		for (unsigned n = 0; n < 16 / size; n++) {
			for (unsigned j = 0; j < 16; j++)
				result[j] = 16 + n * size + j % size;
			check_result(&c, n, 2, 524 + k * 64, result, false);
		}
		for (int n = -16; n <= 15; n++) {
			memset(result, n < 0 ? 255 : 0, 16);
			for (unsigned j = size - 1; j < 16; j += size)
				result[j] = (uint8_t)n;
			check_result(&c, (unsigned)n & 31, 0, 780 + k * 64, result, false);
		}
	}
}

static void packing(void)
{
	struct ppc_cpu c = {0};
	c.vmx.vscr = 0x10000;
	const uint16_t halves[] = {0, 127, 128, 255, 256, 0x8000, 0xff7f, 0xff80,
	                           0xffff, 1, 2, 3, 4, 5, 6, 7};
	const uint8_t bytes[][16] = {
		{0,127,128,255,0,0,127,128,255,1,2,3,4,5,6,7},
		{0,127,128,255,255,255,255,255,255,1,2,3,4,5,6,7},
		{0,127,128,255,255,0,0,0,0,1,2,3,4,5,6,7},
		{0,127,127,127,127,128,128,128,255,1,2,3,4,5,6,7},
	};
	for (unsigned j = 0; j < 16; j++)
		put_be16(c.vmx.vr[1 + j / 8] + 2 * (j % 8), halves[j]);
	for (unsigned k = 0; k < 4; k++)
		check_result(&c, 1, 2, 14 + k * 128, bytes[k], k != 0);

	const uint32_t words[] = {32767, 32768, 65535, 65536, 0x80000000, 0xffff7fff, 0xffff8000, 0xffffffff};
	const uint16_t out[][8] = {
		{32767,32768,65535,0,0,32767,32768,65535},
		{32767,32768,65535,65535,65535,65535,65535,65535},
		{32767,32768,65535,65535,0,0,0,0},
		{32767,32767,32767,32767,32768,32768,32768,65535},
	};
	for (unsigned j = 0; j < 8; j++)
		put_be32(c.vmx.vr[1 + j / 4] + 4 * (j % 4), words[j]);
	for (unsigned k = 0; k < 4; k++) {
		uint8_t result[16];
		for (unsigned j = 0; j < 8; j++)
			put_be16(result + 2 * j, out[k][j]);
		check_result(&c, 1, 2, 78 + k * 128, result, k != 0);
	}
	/* Exact signed endpoints leave SAT alone, even if already set. */
	memset(c.vmx.vr, 0, sizeof c.vmx.vr);
	put_be16(c.vmx.vr[1], 0xff80);
	put_be16(c.vmx.vr[1] + 2, 127);
	const uint8_t endpoints[16] = {128, 127};
	check_result(&c, 1, 2, 398, endpoints, false);
	c.vmx.vscr |= 1;
	check_result(&c, 1, 2, 398, endpoints, false);
}

static void unpacking(void)
{
	struct ppc_cpu c = {0};
	const uint8_t data[16] = {0x80,0,0x7f,0xff,0,1,0xff,0xfe, 1,2,3,4,0xfe,0xdc,0xba,0x98};
	memcpy(c.vmx.vr[2], data, 16);
	for (unsigned low = 0; low < 2; low++) {
		for (unsigned size = 1; size <= 2; size++) {
			uint8_t result[16];
			for (unsigned j = 0; j < 8; j += size) {
				const uint8_t *p = data + 8 * low + j;
				memset(result + 2 * j, *p >= 128 ? 255 : 0, size);
				memcpy(result + 2 * j + size, p, size);
			}
			check_result(&c, 0, 2, (size == 1 ? 526 : 590) + 128 * low, result, false);
		}
	}
	const uint8_t high[16] = {255,0,0,0, 0,31,31,31, 0,0,0,1, 255,31,31,30};
	const uint8_t low[16] = {0,0,8,2, 0,0,24,4, 255,31,22,28, 255,14,20,24};
	check_result(&c, 0, 2, 846, high, false);
	check_result(&c, 0, 2, 974, low, false);
	/* Packing drops three low bits per color; unpacking zero-extends. */
	const uint8_t a[16] = {1,7,0,3, 0,255,254,253, 0,0,0,8, 255,248,248,240};
	const uint8_t b[16] = {254,0,64,16, 0,0,192,32, 255,248,176,224, 255,112,160,192};
	memcpy(c.vmx.vr[1], a, 16);
	memcpy(c.vmx.vr[2], b, 16);
	check_result(&c, 1, 2, 782, data, false);
}

/* Independent bit-at-a-time reference, numbering from the left. */
static void shifted(uint8_t *result, const uint8_t *input, int bits, int n, int op)
{
	memset(result, 0, bits / 8);
	for (int j = 0; j < bits; j++) {
		int pos = op < 2 ? j + n : j - n;
		if (op == 0)
			pos %= bits;
		if (op == 3 && pos < 0)
			pos = 0;
		if (pos >= 0 && pos < bits && (input[pos / 8] & (128 >> (pos % 8))))
			result[j / 8] |= 128 >> (j % 8);
	}
}

static void shifts(void)
{
	struct ppc_cpu c = {0};
	uint8_t result[16];
	for (unsigned j = 0; j < 16; j++)
		c.vmx.vr[1][j] = (uint8_t)(0x81 + j * 37);
	for (int op = 0; op < 4; op++) {
		for (int k = 0; k < 3; k++) {
			int size = 1 << k;
			for (int n = 0; n < size * 8; n++) {
				memset(c.vmx.vr[2], 0xff, 16);
				for (int j = 0; j < 16; j += size) {
					int count = (n + j / size) % (8 * size);
					c.vmx.vr[2][j + size - 1] = 0xe0 | count;
					shifted(result + j, c.vmx.vr[1] + j, size * 8, count, op);
				}
				check_result(&c, 1, 2, 4 + k * 64 + op * 256, result, false);
			}
		}
	}
	for (int op = 1; op <= 2; op++) {
		for (int n = 0; n < 8; n++) {
			memset(c.vmx.vr[2], 0xf8 | n, 16);
			shifted(result, c.vmx.vr[1], 128, n, op);
			check_result(&c, 1, 2, op == 1 ? 452 : 708, result, false);
		}
		for (int n = 0; n < 16; n++) {
			c.vmx.vr[2][15] = 0x87 | n * 8;
			shifted(result, c.vmx.vr[1], 128, n * 8, op);
			check_result(&c, 1, 2, op == 1 ? 1036 : 1100, result, false);
		}
	}
}

void test_vmx_perm(void)
{
	logical();
	rearrange();
	packing();
	unpacking();
	shifts();

	struct ppc_cpu c = {0};
	memset(c.vmx.vr, 255, sizeof c.vmx.vr);
	CHECK(vmx_perm(&c, vx(0, 0, 2, 1604)));
	CHECK_EQ(c.vmx.vscr, 0x10001);
	const uint8_t vscr[16] = {[13] = 1, [15] = 1};
	check_result(&c, 0, 0, 1540, vscr, false);
	put_be32(c.vmx.vr[2] + 12, 0);
	CHECK(vmx_perm(&c, vx(0, 0, 2, 1604)));
	CHECK_EQ(c.vmx.vscr, 0);
	const uint32_t unknown[] = {
		vx(1, 2, 3, 0), vx(1, 2, 3, 10), vx(1, 2, 3, 2047), vx(0, 0, 0, 196),
		vx(1, 2, 3, 16 * 64 + 44), vx(1, 2, 3, 526), vx(1, 2, 3, 780),
		vx(1, 4, 3, 652), vx(1, 0, 2, 1540), vx(1, 0, 2, 1604), 1028,
	};
	struct ppc_cpu before;
	memcpy(&before, &c, sizeof c);
	for (unsigned j = 0; j < sizeof unknown / sizeof *unknown; j++) {
		CHECK(!vmx_perm(&c, unknown[j]));
		CHECK(!memcmp(&before, &c, sizeof c));
	}
}
