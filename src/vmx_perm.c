#include <string.h>

#include "be.h"
#include "vmx.h"

static uint32_t element(const uint8_t *p, unsigned size)
{
	return size == 1 ? *p : size == 2 ? be16(p) : be32(p);
}

static void store(uint8_t *p, unsigned size, uint32_t x)
{
	if (size == 1)
		*p = (uint8_t)x;
	else if (size == 2)
		put_be16(p, (uint16_t)x);
	else
		put_be32(p, x);
}

static int64_t sign_extend(uint32_t x, unsigned bits)
{
	uint32_t sign = 1u << (bits - 1);
	return (int64_t)(x ^ sign) - sign;
}

static void pack(uint8_t *r, const uint8_t *a, const uint8_t *b, unsigned xo, uint32_t *vscr)
{
	/* Bit 6 selects word -> halfword, otherwise halfword -> byte. */
	unsigned size = xo & 64 ? 2 : 1;
	unsigned mode = xo >> 7; /* modulo, unsigned, signed to unsigned, signed */
	int64_t min = mode == 3 ? -(1 << (8 * size - 1)) : 0;
	int64_t max = (1 << (8 * size)) - 1 + min;
	for (unsigned j = 0; j < 16; j += size) {
		const uint8_t *p = (j < 8 ? a : b) + 2 * (j % 8);
		uint32_t x = element(p, 2 * size);
		int64_t v = mode >= 2 ? sign_extend(x, 16 * size) : x;
		if (mode && (v < min || v > max)) {
			v = v < min ? min : max;
			*vscr |= 1; /* sticky SAT */
		}
		store(r + j, size, (uint32_t)v);
	}
}

static void shift(uint8_t *r, const uint8_t *a, const uint8_t *b, unsigned xo)
{
	unsigned size = 1u << ((xo >> 6) & 3);
	unsigned bits = 8 * size;
	for (unsigned j = 0; j < 16; j += size) {
		uint32_t x = element(a + j, size);
		unsigned n = b[j + size - 1] & (bits - 1);
		if (n) {
			switch (xo >> 8) {
			case 0: x = (x << n) | (x >> (bits - n)); break; /* vrl */
			case 1: x <<= n; break; /* vsl */
			case 2: x >>= n; break; /* vsr */
			case 3: /* vsra: fill from the sign bit without signed shifts */
				x = (uint32_t)sign_extend(x >> n, bits - n);
				break;
			}
		}
		store(r + j, size, x);
	}
}

bool vmx_perm(struct ppc_cpu *c, uint32_t i)
{
	if (i >> 26 != 4)
		return false;
	unsigned vd = (i >> 21) & 31, va = (i >> 16) & 31, vb = (i >> 11) & 31;
	unsigned vc = (i >> 6) & 31, xo = i & 2047;
	const uint8_t *a = c->vmx.vr[va], *b = c->vmx.vr[vb], *ctrl = c->vmx.vr[vc];
	uint8_t r[16] = {0}; /* Write back only after reading all aliased sources. */

	/* VA-form instructions have a six-bit opcode. */
	if ((i & 63) == 42) { /* vsel */
		for (unsigned j = 0; j < 16; j++)
			r[j] = (a[j] & ~ctrl[j]) | (b[j] & ctrl[j]);
	} else if ((i & 63) == 43) { /* vperm */
		for (unsigned j = 0; j < 16; j++)
			r[j] = (ctrl[j] & 16 ? b : a)[ctrl[j] & 15];
	} else if ((i & 63) == 44 && vc < 16) { /* vsldoi */
		memcpy(r, a + vc, 16 - vc);
		memcpy(r + 16 - vc, b, vc);
	} else {
		switch (xo) {
		case 1028: case 1092: case 1156: case 1220: case 1284:
			for (unsigned j = 0; j < 16; j++) {
				switch (xo) {
				case 1028: r[j] = a[j] & b[j]; break; /* vand */
				case 1092: r[j] = a[j] & ~b[j]; break; /* vandc */
				case 1156: r[j] = a[j] | b[j]; break; /* vor */
				case 1220: r[j] = a[j] ^ b[j]; break; /* vxor */
				case 1284: r[j] = ~(a[j] | b[j]); break; /* vnor */
				}
			}
			break;
		case 12: case 76: case 140: /* vmrghb/h/w */
		case 268: case 332: case 396: { /* vmrglb/h/w */
			unsigned size = 1u << ((xo >> 6) & 3);
			unsigned start = xo & 256 ? 8 : 0;
			for (unsigned j = 0; j < 8; j += size) {
				memcpy(r + 2 * j, a + start + j, size);
				memcpy(r + 2 * j + size, b + start + j, size);
			}
			break;
		}
		case 524: case 588: case 652: /* vspltb/h/w */
		case 780: case 844: case 908: { /* vspltisb/h/w */
			unsigned size = 1u << ((xo >> 6) & 3);
			bool immediate = (xo & 256) != 0;
			if (immediate ? vb != 0 : va >= 16 / size)
				return false;
			uint32_t x = immediate ? (uint32_t)sign_extend(va, 5) : element(b + va * size, size);
			for (unsigned j = 0; j < 16; j += size)
				store(r + j, size, x);
			break;
		}
		case 14: case 78: /* vpkuhum, vpkuwum */
		case 142: case 206: /* vpkuhus, vpkuwus */
		case 270: case 334: /* vpkshus, vpkswus */
		case 398: case 462: /* vpkshss, vpkswss */
			pack(r, a, b, xo, &c->vmx.vscr);
			break;
		case 526: case 590: /* vupkhsb/sh */
		case 654: case 718: { /* vupklsb/sh */
			if (va)
				return false;
			unsigned size = xo & 64 ? 2 : 1;
			unsigned start = xo & 128 ? 8 : 0;
			for (unsigned j = 0; j < 8; j += size) {
				uint32_t x = element(b + start + j, size);
				store(r + 2 * j, 2 * size, (uint32_t)sign_extend(x, size * 8));
			}
			break;
		}
		case 782: /* vpkpx: low alpha bit and high five bits of each color */
			for (unsigned j = 0; j < 16; j += 2) {
				const uint8_t *p = (j < 8 ? a : b) + 2 * (j % 8);
				put_be16(r + j, (p[0] & 1) << 15 | (p[1] >> 3) << 10 |
				                (p[2] >> 3) << 5 | (p[3] >> 3));
			}
			break;
		case 846: case 974: /* vupkhpx, vupklpx */
			if (va)
				return false;
			for (unsigned j = 0; j < 16; j += 4) {
				uint16_t x = be16(b + (xo == 846 ? 0 : 8) + j / 2);
				r[j] = x & 0x8000 ? 255 : 0;
				r[j + 1] = (x >> 10) & 31;
				r[j + 2] = (x >> 5) & 31;
				r[j + 3] = x & 31;
			}
			break;
		case 4: case 68: case 132: /* vrlb/h/w */
		case 260: case 324: case 388: /* vslb/h/w */
		case 516: case 580: case 644: /* vsrb/h/w */
		case 772: case 836: case 900: /* vsrab/h/w */
			shift(r, a, b, xo);
			break;
		case 452: case 708: { /* vsl, vsr: low three bits must agree across VB */
			unsigned n = b[15] & 7;
			for (unsigned j = 0; j < 16; j++) {
				if (xo == 452)
					r[j] = a[j] << n | (j < 15 ? a[j + 1] >> (8 - n) : 0);
				else
					r[j] = a[j] >> n | (j ? a[j - 1] << (8 - n) : 0);
			}
			break;
		}
		case 1036: case 1100: { /* vslo, vsro */
			unsigned n = (b[15] >> 3) & 15;
			if (xo == 1036)
				memcpy(r, a + n, 16 - n);
			else
				memcpy(r + n, a, 16 - n);
			break;
		}
		case 1540: /* mfvscr */
			if (va || vb)
				return false;
			put_be32(r + 12, c->vmx.vscr);
			break;
		case 1604: /* mtvscr */
			if (vd || va)
				return false;
			c->vmx.vscr = be32(b + 12) & 0x10001u; /* NJ and SAT */
			return true;
		default:
			return false;
		}
	}
	memcpy(c->vmx.vr[vd], r, sizeof r);
	return true;
}
