#include "ppc.h"
#include "vmx.h"

#include <errno.h>
#include <fenv.h>
#include <math.h>
#include <string.h>
#ifdef __x86_64__
#include <xmmintrin.h>
#endif

#ifdef __clang__
#pragma STDC FENV_ACCESS ON
#endif

/* VX extended opcodes; VA uses only six bits, VXR has a separate Rc. */
enum {
	VADDFP = 10, VSUBFP = 74, VMAXFP = 1034, VMINFP = 1098,
	VMADDFP = 46, VNMSUBFP = 47,
	VREFP = 266, VRSQRTEFP = 330, VEXPTEFP = 394, VLOGEFP = 458,
	VRFIN = 522, VRFIZ = 586, VRFIP = 650, VRFIM = 714,
	VCFUX = 778, VCFSX = 842, VCTUXS = 906, VCTSXS = 970,
	VCMPEQFP = 198, VCMPGEFP = 454, VCMPGTFP = 710, VCMPBFP = 966
};

#define SIGN 0x80000000u
#define INF_BITS 0x7f800000u
#define QUIET 0x00400000u
#define DEFAULT_NAN (INF_BITS | QUIET)

/* exp2: ln(2)^k/k!, |x| <= 1/2. log2: 2/((2k+1)ln(2)), |z| <= 1/5.
 * Evaluate the same polynomials with fused operations in both JITs so
 * estimates have reproducible last bits across host math libraries. */
const double vmx_coeff[VMX_CONSTANTS] = {
	[VMX_EXP] = 1.0, 0.6931471805599453, 0.2402265069591007, 0.055504108664821576,
	0.009618129107628477, 0.0013333558146428441, 0.00015403530393381606,
	1.5252733804059838e-05, 1.3215486790144305e-06, 1.0178086009239696e-07,
	7.054911620801121e-09, 4.44553827187081e-10, 2.5678435993488196e-11,
	[VMX_LOG] = 2.8853900817779268, 0.9617966939259756, 0.5770780163555853,
	0.4121985831111324, 0.3205988979753252, 0.2623081892525388, 0.22195308321368667,
	0.19235933878519512, 0.16972882833987804, 0.15186263588304877, 0.1373995277037108,
	[VMX_ROUND] = 0x1.8p52, [VMX_HALF_BIT] = 0x1p-1023,
	[VMX_BIAS] = 0x1p52, [VMX_BIAS_PLUS_1023] = 0x1p52 + 1023
};

static double polynomial(unsigned first, unsigned last, double x)
{
	double p = vmx_coeff[last];
	while (last > first)
		p = fma(p, x, vmx_coeff[--last]);
	return p;
}

static float exp_estimate(double y)
{
	if (y >= 128) return INFINITY;
	if (y <= -150) return 0;
	double n = nearbyint(y);
	return (float)ldexp(polynomial(VMX_EXP, VMX_EXP_LAST, y - n), (int)n);
}

static float log_estimate(double y)
{
	if (isinf(y)) return INFINITY;
	int n;
	double m = frexp(y, &n);
	if (m < 0.75) {
		m *= 2;
		n--;
	}
	double z = (m - 1) / (m + 1);
	return (float)fma(z, polynomial(VMX_LOG, VMX_LOG_LAST, z * z), n);
}

static float f32(uint32_t bits)
{
	float f;
	memcpy(&f, &bits, sizeof f);
	return f;
}

static uint32_t bits32(float f)
{
	uint32_t bits;
	memcpy(&bits, &f, sizeof bits);
	return bits;
}

static bool nan_bits(uint32_t x)
{
	return (x & ~SIGN) > INF_BITS;
}

static uint32_t flush(uint32_t x, bool nj)
{
	return nj && (x & ~SIGN) < 0x00800000u ? x & SIGN : x;
}

static uint32_t compare(unsigned op, uint32_t a, uint32_t b)
{
	if (nan_bits(a) || nan_bits(b))
		return op == VCMPBFP ? 0xc0000000u : 0;
	float x = f32(a), y = f32(b);
	switch (op) {
	case VCMPEQFP: return x == y ? UINT32_MAX : 0;
	case VCMPGEFP: return x >= y ? UINT32_MAX : 0;
	case VCMPGTFP: return x > y ? UINT32_MAX : 0;
	default:       return (x > y ? SIGN : 0) | (x < -y ? 0x40000000u : 0);
	}
}

static uint32_t to_fixed(uint32_t b, unsigned scale, bool is_signed, uint32_t *vscr)
{
	if (nan_bits(b))
		return 0; /* no saturation */
	/* Exact scaling in double, then truncate before testing for saturation. */
	double x = trunc(ldexp(f32(b), (int)scale));
	double lo = is_signed ? INT32_MIN : 0;
	double hi = is_signed ? (double)INT32_MAX : (double)UINT32_MAX;
	if (x < lo || x > hi) {
		*vscr |= 1;
		x = x < lo ? lo : hi;
	}
	return (uint32_t)(int64_t)x;
}

static uint32_t arithmetic(unsigned op, uint32_t a, uint32_t b, uint32_t c)
{
	/* NaN precedence follows the register fields, even for A*C+B. Unused
	 * inputs are zero. Only invalid operations generate a fresh NaN. */
	if (nan_bits(a)) return a | QUIET;
	if (nan_bits(b)) return b | QUIET;
	if (nan_bits(c)) return c | QUIET;
	float x = f32(a), y = f32(b), result;
	switch (op) {
	case VADDFP:   result = x + y; break;
	case VSUBFP:   result = x - y; break;
	case VMADDFP:  result = fmaf(x, f32(c), y); break;
	case VNMSUBFP:
		/* Negate after rounding: folding the sign into the operands
		 * can give +0 for an exact cancellation instead of -0. */
		result = fmaf(x, f32(c), -y);
		return isnan(result) ? DEFAULT_NAN : bits32(result) ^ SIGN;
	case VMAXFP:   return x == y ? a & b : x > y ? a : b; /* +0 > -0 */
	case VMINFP:   return x == y ? a | b : x < y ? a : b;
	case VRFIN:    result = nearbyintf(y); break;
	case VRFIZ:    result = truncf(y); break;
	case VRFIP:    result = ceilf(y); break;
	case VRFIM:    result = floorf(y); break;
	/* Compute reciprocal estimates at full precision. */
	case VREFP:
	case VRSQRTEFP:
		if (y == 0) return (b & SIGN) | INF_BITS;
		if (op == VRSQRTEFP && y < 0) return DEFAULT_NAN;
		result = op == VREFP ? 1.0f / y : (float)(1.0 / sqrt(y));
		break;
	case VEXPTEFP: result = exp_estimate(y); break;
	case VLOGEFP:
		if (y == 0) return SIGN | INF_BITS;
		if (y < 0) return DEFAULT_NAN;
		result = log_estimate(y);
		break;
	default: return DEFAULT_NAN; /* unreachable after decode */
	}
	return isnan(result) ? DEFAULT_NAN : bits32(result);
}

bool vmx_fp(struct ppc_cpu *cpu, uint32_t i)
{
	if (i >> 26 != 4)
		return false;
	unsigned d = i >> 21 & 31, a = i >> 16 & 31, b = i >> 11 & 31, c = i >> 6 & 31;
	unsigned op = i & 2047;
	bool ternary = (i & 63) == VMADDFP || (i & 63) == VNMSUBFP;
	bool cmp = (op & 255) == VCMPEQFP;
	bool binary = cmp || ternary;
	if (ternary)
		op &= 63;
	else if (cmp)
		op &= 1023;
	else switch (op) {
	case VADDFP: case VSUBFP: case VMAXFP: case VMINFP:
		binary = true;
		break;
	case VREFP: case VRSQRTEFP: case VEXPTEFP: case VLOGEFP:
	case VRFIN: case VRFIZ: case VRFIP: case VRFIM:
		if (a != 0) return false;
		break;
	case VCFUX: case VCFSX: case VCTUXS: case VCTSXS:
		break;
	default:
		return false;
	}

	/* Neither inherit scalar FPSCR rounding / host flush modes nor leak
	 * exceptions into ppc_fp or generated code. libm can also set errno. */
	int saved_errno = errno;
	fenv_t env;
#ifdef __x86_64__
	/* Set both x87 and SSE rounding. Clear DAZ/FTZ explicitly, without
	 * relying on a dynamically linked default environment object. */
	feholdexcept(&env);
	fesetround(FE_TONEAREST);
	_mm_setcsr(0x1f80);
#else
	fegetenv(&env);
	fesetenv(FE_DFL_ENV);
#endif
	bool nj = (cpu->vmx.vscr & 0x10000) != 0;
	uint8_t (*vr)[16] = cpu->vmx.vr;
	bool all = true, none = true;
	for (unsigned k = 0; k < 16; k += 4) {
		uint32_t x = binary ? flush(be32(vr[a] + k), nj) : 0;
		uint32_t y = be32(vr[b] + k), r;
		if (op == VCFUX || op == VCFSX) {
			double n = y;
			if (op == VCFSX && (y & SIGN)) n -= 0x1p32;
			r = bits32((float)ldexp(n, -(int)a));
		} else if (cmp) {
			r = compare(op, x, flush(y, nj));
			all &= r == UINT32_MAX;
			none &= r == 0;
		} else if (op == VCTUXS || op == VCTSXS) {
			r = to_fixed(flush(y, nj), a, op == VCTSXS, &cpu->vmx.vscr);
		} else {
			uint32_t z = ternary ? flush(be32(vr[c] + k), nj) : 0;
			r = flush(arithmetic(op, x, flush(y, nj), z), nj);
		}
		put_be32(vr[d] + k, r);
	}
	if (cmp && (i & 1024)) {
		/* Bounds returns only two high bits, so only 'none' (all in
		 * bounds) can ever be set for vcmpbfp. */
		unsigned cr6 = all ? CR_LT : none ? CR_EQ : 0;
		cpu->cr = (cpu->cr & ~0xf0u) | (cr6 << 4);
	}
	fesetenv(&env);
	errno = saved_errno;
	return true;
}
