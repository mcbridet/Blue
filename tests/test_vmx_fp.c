#include "test.h"
#include "../src/vmx.h"

#include <errno.h>
#include <fenv.h>
#include <string.h>

#define NEG 0x80000000u
#define ONE 0x3f800000u
#define TWO 0x40000000u
#define INF 0x7f800000u
#define QNAN 0x7fc00000u
#define NJ 0x10000u

static void words(struct ppc_cpu *c, unsigned v, uint32_t a, uint32_t b, uint32_t d, uint32_t e)
{
	uint8_t *p = c->vmx.vr[v];
	put_be32(p, a);
	put_be32(p + 4, b);
	put_be32(p + 8, d);
	put_be32(p + 12, e);
}

/* All encodings use vB=2; default destination v0. */
static void run(struct ppc_cpu *c, unsigned a, unsigned xo, uint32_t w, uint32_t x, uint32_t y, uint32_t z)
{
	CHECK(vmx_fp(c, 0x10001000u | (a << 16) | xo));
	uint8_t *p = c->vmx.vr[0];
	CHECK_EQ(be32(p), w);
	CHECK_EQ(be32(p + 4), x);
	CHECK_EQ(be32(p + 8), y);
	CHECK_EQ(be32(p + 12), z);
}

static void math_ops(void)
{
	struct ppc_cpu c = {0};
	words(&c, 1, ONE, NEG, INF, 0xff812345);
	words(&c, 2, TWO, 0, INF | NEG, QNAN + 7);
	run(&c, 1, 0x00a, 0x40400000, 0, QNAN, 0xffc12345); /* add */
	run(&c, 1, 0x04a, NEG | ONE, NEG, INF, 0xffc12345); /* subtract */
	run(&c, 1, 0x40a, TWO, 0, INF, 0xffc12345);
	run(&c, 1, 0x44a, ONE, NEG, INF | NEG, 0xffc12345);

	/* (1+2^-23)(1-2^-23)-1 = -2^-46, lost if the product is rounded. */
	words(&c, 1, ONE + 1, TWO, ONE, 0);
	words(&c, 2, NEG | ONE, ONE, 0xff800123, ONE);
	words(&c, 31, ONE - 2, 0x40400000, QNAN + 1, INF);
	run(&c, 1, 0x7ee, 0xa8800000, 0x40e00000, 0xffc00123, QNAN);
	words(&c, 2, ONE, ONE, NEG | ONE, ONE);
	run(&c, 1, 0x7ef, 0x28800000, 0xc0a00000, QNAN + 1, QNAN);
	CHECK(vmx_fp(&c, 0x13e117ef)); /* destination aliases vC */
	CHECK_EQ(memcmp(c.vmx.vr[31], c.vmx.vr[0], 16), 0);
	words(&c, 1, ONE, 0, NEG, NEG);
	words(&c, 2, ONE, 0, 0, NEG);
	words(&c, 31, ONE, 0, 0, 0);
	run(&c, 1, 0x7ef, NEG, NEG, 0, NEG);
}

static void unary_ops(void)
{
	struct ppc_cpu c = {0};
	words(&c, 0, QNAN, QNAN, QNAN, QNAN); /* reserved vA is not a source */
	words(&c, 2, 0x40800000, NEG, INF, NEG | TWO);
	run(&c, 0, 0x10a, 0x3e800000, NEG | INF, 0, 0xbf000000);
	run(&c, 0, 0x14a, 0x3f000000, NEG | INF, 0, QNAN);
	run(&c, 0, 0x18a, 0x41800000, ONE, INF, 0x3e800000);
	run(&c, 0, 0x1ca, TWO, NEG | INF, INF, QNAN);
	words(&c, 2, 0x40200000, 0xbfc00000, 0xbe800000, 0x7f812345);
	run(&c, 0, 0x20a, TWO, NEG | TWO, NEG, QNAN + 0x12345);
	run(&c, 0, 0x24a, TWO, NEG | ONE, NEG, QNAN + 0x12345);
	run(&c, 0, 0x28a, 0x40400000, NEG | ONE, NEG, QNAN + 0x12345);
	run(&c, 0, 0x2ca, TWO, NEG | TWO, NEG | ONE, QNAN + 0x12345);
}

static void conversions(void)
{
	struct ppc_cpu c = {0};
	c.vmx.vscr = NJ;
	words(&c, 2, 1, NEG, UINT32_MAX, 0x01000001);
	run(&c, 31, 0x30a, 0x30000000, ONE, TWO, 0x3c000000);
	run(&c, 1, 0x34a, 0x3f000000, 0xce800000, 0xbf000000, 0x4b000000);
	words(&c, 2, QNAN, 0x7f800001, 0x3fc00000, 0xbe800000);
	run(&c, 1, 0x38a, 0, 0, 3, 0);
	CHECK_EQ(c.vmx.vscr, NJ);
	words(&c, 2, NEG | ONE, 0x3f000000, 0xbe800000, QNAN);
	run(&c, 31, 0x3ca, NEG, 0x40000000, 0xe0000000, 0);
	CHECK_EQ(c.vmx.vscr, NJ);
	words(&c, 2, NEG | ONE, 0x4f800000, INF, NEG | INF);
	run(&c, 0, 0x38a, 0, UINT32_MAX, UINT32_MAX, 0);
	CHECK_EQ(c.vmx.vscr, NJ | 1);
	c.vmx.vscr = 0;
	run(&c, 0, 0x3ca, UINT32_MAX, INT32_MAX, INT32_MAX, NEG);
	CHECK_EQ(c.vmx.vscr, 1);
	words(&c, 2, ONE, NEG | ONE, 0, NEG);
	run(&c, 0, 0x3ca, 1, UINT32_MAX, 0, 0);
	CHECK_EQ(c.vmx.vscr, 1);
}

static void comparisons(void)
{
	struct ppc_cpu c = {0};
	c.cr = 0x12345678;
	words(&c, 1, TWO, NEG | TWO, 0, QNAN);
	words(&c, 2, ONE, ONE, NEG, QNAN);
	run(&c, 1, 0x0c6, 0, 0, UINT32_MAX, 0);
	CHECK_EQ(c.cr, 0x12345678);
	run(&c, 1, 0x5c6, UINT32_MAX, 0, UINT32_MAX, 0);
	CHECK_EQ(c.cr, 0x12345608);
	run(&c, 1, 0x6c6, UINT32_MAX, 0, 0, 0);
	run(&c, 1, 0x7c6, NEG, 0x40000000, 0, 0xc0000000);
	CHECK_EQ(c.cr, 0x12345608);
	words(&c, 1, ONE, NEG | ONE, 0, NEG);
	words(&c, 2, ONE, ONE, TWO, 0);
	run(&c, 1, 0x7c6, 0, 0, 0, 0);
	CHECK_EQ(c.cr, 0x12345628);
	run(&c, 2, 0x4c6, UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX);
	CHECK_EQ(c.cr, 0x12345688);
	run(&c, 2, 0x6c6, 0, 0, 0, 0);
	CHECK_EQ(c.cr, 0x12345628);
}

static void denormals(void)
{
	struct ppc_cpu c = {0};
	words(&c, 1, 1, NEG | 1, 0x00800000, 0x80800000);
	words(&c, 2, NEG, NEG, NEG, NEG);
	words(&c, 3, ONE, ONE, 0x3f000000, 0x3f000000);
	run(&c, 1, 0xee, 1, NEG | 1, 0x00400000, 0x80400000);
	run(&c, 1, 0xc6, 0, 0, 0, 0);
	c.vmx.vscr = NJ;
	run(&c, 1, 0xee, 0, NEG, 0, NEG);
	run(&c, 1, 0xc6, UINT32_MAX, UINT32_MAX, 0, 0);
	words(&c, 2, 1, NEG | 1, 0x7f7fffff, 0xff7fffff);
	run(&c, 0, 0x10a, INF, NEG | INF, 0, NEG);
}

void test_vmx_fp(void)
{
	struct ppc_cpu c = {0};
	c.fpscr = 0xabcdef03;
	words(&c, 2, 0x3fc00000, 0xbfc00000, INF, NEG | INF);
	struct ppc_cpu before;
	memcpy(&before, &c, sizeof c);
	CHECK(!vmx_fp(&c, 0x10000000)); /* integer vector op */
	CHECK(!vmx_fp(&c, 0x1001110a)); /* reserved vA */
	CHECK(!vmx_fp(&c, 0x0000000a));
	CHECK_EQ(memcmp(&before, &c, sizeof c), 0);

	fenv_t saved;
	feholdexcept(&saved);
	fesetround(FE_DOWNWARD);
	feraiseexcept(FE_DIVBYZERO);
	int flags = fetestexcept(FE_ALL_EXCEPT);
	int saved_errno = errno;
	errno = EDOM;
	run(&c, 0, 0x20a, TWO, NEG | TWO, INF, NEG | INF);
	words(&c, 2, 0x43000000, 0xc3800000, INF, NEG | INF);
	run(&c, 0, 0x18a, INF, 0, INF, 0);
	CHECK_EQ(errno, EDOM);
	errno = saved_errno;
	CHECK_EQ(fegetround(), FE_DOWNWARD);
	CHECK_EQ(fetestexcept(FE_ALL_EXCEPT), flags);
	CHECK_EQ(c.fpscr, before.fpscr);
	fesetenv(&saved);

	math_ops();
	unary_ops();
	conversions();
	comparisons();
	denormals();
}
