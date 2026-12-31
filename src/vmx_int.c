/* PowerPC 7400 AltiVec integer arithmetic. Offsets count guest bytes from the left. */
#include "ppc.h"
#include "vmx.h"
#include "be.h"

static int64_t lane(const uint8_t *p, unsigned n, bool sign)
{
	int64_t x = n == 1 ? *p : n == 2 ? be16(p) : be32(p);
	int64_t modulus = INT64_C(1) << (8 * n);
	return sign && x >= modulus / 2 ? x - modulus : x;
}

static void store(uint8_t *p, unsigned n, int64_t x)
{
	if (n == 1)
		*p = (uint8_t)x;
	else if (n == 2)
		put_be16(p, (uint16_t)x);
	else
		put_be32(p, (uint32_t)x);
}

static int64_t saturate(struct ppc_cpu *c, int64_t x, unsigned n, bool sign)
{
	int64_t limit = INT64_C(1) << (8 * n - sign);
	int64_t min = sign ? -limit : 0;
	if (x >= min && x < limit)
		return x;
	c->vmx.vscr |= 1u; /* sticky SAT */
	return x < min ? min : limit - 1;
}

static bool arithmetic(struct ppc_cpu *c, unsigned xo, uint8_t *d,
		       const uint8_t *a, const uint8_t *b)
{
	unsigned n = 1u << ((xo >> 6) & 3);
	unsigned op = xo & ~0xc0u;
	bool sign = (op & 0x100) != 0;
	bool any = false, all = true;
	if (n > 4)
		return false;
	if (op == 0x100 || op == 0x500) { /* vaddcuw, vsubcuw (carry = no borrow) */
		if (n != 4)
			return false;
		sign = false;
	}
	for (unsigned j = 0; j < 16; j += n) {
		int64_t x = lane(a + j, n, sign), y = lane(b + j, n, sign), z;
		switch (op) {
		case 0x000: z = x + y; break; /* vaddu*m */
		case 0x400: z = x - y; break; /* vsubu*m */
		case 0x100: z = x + y > UINT32_MAX; break;
		case 0x500: z = x >= y; break;
		case 0x200: case 0x300: z = saturate(c, x + y, n, sign); break;
		case 0x600: case 0x700: z = saturate(c, x - y, n, sign); break;
		case 0x002: case 0x102: z = x > y ? x : y; break;
		case 0x202: case 0x302: z = x < y ? x : y; break;
		case 0x402: case 0x502: /* vavg rounds toward positive infinity */
			z = (x + y + (x + y > 0)) / 2;
			break;
		case 0x006: case 0x406: /* vcmpequ* */
		case 0x206: case 0x606: /* vcmpgtu* */
		case 0x306: case 0x706: /* vcmpgts* */
			z = -((op & 0x200) ? x > y : x == y);
			any |= z != 0;
			all &= z != 0;
			break;
		default: return false;
		}
		store(d + j, n, z);
	}
	if ((op & 0x40f) == 0x406) {
		unsigned cr6 = all ? CR_LT : !any ? CR_EQ : 0;
		c->cr = (c->cr & ~0xf0u) | (cr6 << 4);
	}
	return true;
}

static void multiply_add(struct ppc_cpu *c, unsigned op, uint8_t *d,
			 const uint8_t *a, const uint8_t *b, const uint8_t *acc)
{
	for (unsigned j = 0; j < 16; j += 2) {
		int64_t p = lane(a + j, 2, true) * lane(b + j, 2, true);
		int64_t z = lane(acc + j, 2, true);
		if (op == 0x22) { /* vmladduhm: signedness doesn't affect low bits */
			z += p;
		} else { /* vmhaddshs, vmhraddshs */
			if (op == 0x21)
				p += 0x4000;
			/* Arithmetic shift right 15, including for negative fractions. */
			z += (p - (p < 0 ? 0x7fff : 0)) / 0x8000;
			z = saturate(c, z, 2, true);
		}
		put_be16(d + j, (uint16_t)z);
	}
}

static void multiply_sum(struct ppc_cpu *c, unsigned op, uint8_t *d,
			 const uint8_t *a, const uint8_t *b, const uint8_t *acc)
{
	unsigned n = op <= 0x25 ? 1 : 2;
	bool sign = op >= 0x28;
	bool mixed = op == 0x25; /* vmsummbm: signed A, unsigned B */
	for (unsigned j = 0; j < 16; j += 4) {
		int64_t z = lane(acc + j, 4, sign);
		for (unsigned k = j; k < j + 4; k += n)
			z += lane(a + k, n, sign || mixed) * lane(b + k, n, sign);
		if (op == 0x27 || op == 0x29)
			z = saturate(c, z, 4, sign);
		put_be32(d + j, (uint32_t)z);
	}
}

static void sum(struct ppc_cpu *c, unsigned xo, uint8_t *d, const uint8_t *a, const uint8_t *b)
{
	unsigned n = 1u << ((xo >> 6) & 3);
	unsigned group = xo == 0x788 ? 16 : xo == 0x688 ? 8 : 4;
	bool sign = xo != 0x608;
	/* vsum2sws and vsumsws use only the last word of each group in B and D. */
	memset(d, 0, 16);
	for (unsigned j = 0; j < 16; j += group) {
		unsigned last = j + group - 4;
		int64_t z = lane(b + last, 4, sign);
		for (unsigned k = j; k < j + group; k += n)
			z += lane(a + k, n, sign);
		put_be32(d + last, (uint32_t)saturate(c, z, 4, sign));
	}
}

bool vmx_int(struct ppc_cpu *c, uint32_t i)
{
	if (i >> 26 != 4)
		return false;
	const uint8_t *a = c->vmx.vr[(i >> 16) & 31], *b = c->vmx.vr[(i >> 11) & 31];
	const uint8_t *acc = c->vmx.vr[(i >> 6) & 31];
	uint8_t d[16]; /* vD may alias any input */
	unsigned xo = i & 0x7ff, va = i & 63;
	if (va >= 0x20 && va <= 0x22) {
		multiply_add(c, va, d, a, b, acc);
	} else if (va >= 0x24 && va <= 0x29) {
		multiply_sum(c, va, d, a, b, acc);
	} else {
		switch (xo) {
		case 0x008: case 0x048: case 0x108: case 0x148: /* vmulo */
		case 0x208: case 0x248: case 0x308: case 0x348: { /* vmule */
			unsigned n = (xo & 0x40) ? 2 : 1;
			bool sign = (xo & 0x100) != 0;
			for (unsigned j = 0; j < 16; j += 2 * n) {
				unsigned k = j + ((xo & 0x200) ? 0 : n);
				store(d + j, 2 * n, lane(a + k, n, sign) * lane(b + k, n, sign));
			}
			break;
		}
		case 0x608: case 0x648: case 0x688: case 0x708: case 0x788:
			sum(c, xo, d, a, b);
			break;
		default:
			if (!arithmetic(c, xo, d, a, b))
				return false;
		}
	}
	memcpy(c->vmx.vr[(i >> 21) & 31], d, sizeof d);
	return true;
}
