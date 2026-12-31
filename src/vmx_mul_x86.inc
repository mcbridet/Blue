/* Classic VMX integer products and reductions. X0/X1 are the inputs,
 * X2 the accumulator, and X0 the result. Keep lane order throughout. */
static void vmul_shift(struct tx *t, unsigned size, unsigned ext, unsigned d, unsigned s, unsigned n)
{
	/* Immediate packed shifts: /2 logical right, /4 arithmetic right, /6 left. */
	x86_vex_rr(B, 1, 1, 0, 0x70 + size, ext, d, s);
	x86_byte(B, n);
}

/* Select one element of each pair and extend it to the product width.
 * Bytes are still in guest order; halfwords have been swapped individually. */
static void vmul_select(struct tx *t, unsigned d, unsigned s, bool half, bool even, bool sign)
{
	unsigned size = half ? 2 : 1, n = half ? 16 : 8;
	if (even) {
		vmul_shift(t, size, 6, d, s, n);
		s = d;
	}
	vmul_shift(t, size, sign ? 4 : 2, d, s, n);
}

static void vmul_product(struct tx *t, unsigned d, unsigned a, unsigned b, bool half)
{
	if (half)
		x86_vex_rr(B, 2, 1, 0, 0x40, d, a, b); /* vpmulld */
	else
		x86_vex_rr(B, 1, 1, 0, 0xd5, d, a, b); /* vpmullw */
}

static void vmul_maddwd(struct tx *t, unsigned d, unsigned a, unsigned b)
{
	x86_vex_rr(B, 1, 1, 0, 0xf5, d, a, b);
}

static void vmul_add(struct tx *t, unsigned va)
{
	vmul_product(t, X3, X0, X1, false);
	if (va == 0x22) {
		x86_vpi(B, X86_VPADDW, X0, X3, X2);
		return;
	}

	/* Preserve +32768 from (-32768)^2 until after adding the addend. */
	x86_vex_rr(B, 1, 1, 0, 0xe5, X4, X0, X1); /* vpmulhw */
	x86_vpi(B, X86_VPUNPCKLWD, X0, X3, X4);
	x86_vpi(B, X86_VPUNPCKHWD, X1, X3, X4);
	if (va == 0x21) {
		x86_mov_ri(B, T0, 0x4000);
		x86_vmovd_from(B, X5, T0);
		x86_vpbroadcast(B, X86_VPBROADCASTD, X5, X5);
		x86_vpi(B, X86_VPADDD, X0, X0, X5);
		x86_vpi(B, X86_VPADDD, X1, X1, X5);
	}
	vmul_shift(t, 2, 4, X0, X0, 15);
	vmul_shift(t, 2, 4, X1, X1, 15);
	vmul_shift(t, 1, 4, X5, X2, 15);
	x86_vpi(B, X86_VPUNPCKLWD, X3, X2, X5);
	x86_vpi(B, X86_VPUNPCKHWD, X4, X2, X5);
	x86_vpi(B, X86_VPADDD, X0, X0, X3);
	x86_vpi(B, X86_VPADDD, X1, X1, X4);
	/* A dword fits iff its top 17 bits are all equal. */
	vmul_shift(t, 2, 4, X3, X0, 15);
	vmul_shift(t, 2, 4, X4, X1, 15);
	vmul_shift(t, 2, 4, X5, X3, 31);
	x86_vpi(B, X86_VPXOR, X3, X3, X5);
	vmul_shift(t, 2, 4, X5, X4, 31);
	x86_vpi(B, X86_VPXOR, X4, X4, X5);
	x86_vpi(B, X86_VPOR, X3, X3, X4);
	x86_vex_rr(B, 1, 1, 0, 0x6b, X0, X0, X1); /* vpackssdw */
	vector_sat(t, X3);
}

/* Accumulate up to three vectors of dwords in two vectors of qwords.
 * In particular, even a signed pair of products may sum to +2^31. */
static void vmul_sum_wide(struct tx *t, bool sign, bool pair, bool all)
{
	if (!sign)
		x86_vpi(B, X86_VPXOR, X5, X5, X5);
	for (unsigned x = X0; x <= X2; x++) {
		if (x == X1 && !pair)
			continue;
		if (sign)
			vmul_shift(t, 2, 4, X5, x, 31);
		if (x == X0) {
			x86_vpi(B, X86_VPUNPCKLDQ, X3, x, X5);
			x86_vpi(B, X86_VPUNPCKHDQ, X4, x, X5);
		} else {
			x86_vpi(B, X86_VPUNPCKLDQ, X0, x, X5);
			x86_vpi(B, X86_VPUNPCKHDQ, x, x, X5);
			x86_vex_rr(B, 1, 1, 0, 0xd4, X3, X3, X0); /* vpaddq */
			x86_vex_rr(B, 1, 1, 0, 0xd4, X4, X4, x);
		}
	}
	if (all) { /* vsumsws: combine the two group sums in the last lane */
		x86_vex_rr(B, 1, 1, 0, 0xd4, X4, X4, X3);
		x86_vpi(B, X86_VPXOR, X3, X3, X3);
	}
	/* Gather low and high dwords separately with vshufps. */
	x86_vex_rr(B, 1, 0, 0, 0xc6, X0, X3, X4);
	x86_byte(B, 0x88);
	x86_vex_rr(B, 1, 0, 0, 0xc6, X1, X3, X4);
	x86_byte(B, 0xdd);
	if (sign)
		vmul_shift(t, 2, 4, X5, X0, 31);
	/* Keep the low dword iff extending it reproduces the high dword. */
	x86_vex_rr(B, 1, 1, 0, 0x76, X2, X1, X5); /* vpcmpeqd */
	x86_vpi(B, X86_VPCMPEQB, X3, X3, X3);
	x86_vpi(B, X86_VPXOR, X2, X2, X3);
	if (sign) {
		vmul_shift(t, 2, 2, X3, X3, 1); /* INT_MAX */
		vmul_shift(t, 2, 4, X1, X1, 31);
		x86_vpi(B, X86_VPXOR, X3, X3, X1);
	}
	x86_vpblendvb(B, X0, X0, X3, X2);
	vector_sat(t, X2);
}

static void vmul_sum(struct tx *t, unsigned va)
{
	if (va == 0x28) {
		vmul_maddwd(t, X0, X0, X1);
	} else {
		/* Separate even and odd products. A byte pair can overflow the
		 * signed halfword result of vpmaddubsw, so extend first. */
		bool half = va >= 0x26, sign = va == 0x29;
		vmul_select(t, X3, X0, half, true, sign || va == 0x25);
		vmul_select(t, X4, X1, half, true, sign);
		vmul_select(t, X0, X0, half, false, sign || va == 0x25);
		vmul_select(t, X1, X1, half, false, sign);
		if (!half) {
			vmul_maddwd(t, X3, X3, X4);
			vmul_maddwd(t, X0, X0, X1);
		} else {
			vmul_product(t, X3, X3, X4, true);
			vmul_product(t, X0, X0, X1, true);
			if (va & 1) {
				x86_vmovapd(B, X1, X3);
				vmul_sum_wide(t, sign, true, false);
				return;
			}
		}
		x86_vpi(B, X86_VPADDD, X0, X0, X3);
	}
	x86_vpi(B, X86_VPADDD, X0, X0, X2);
}

static void vmul_horizontal(struct tx *t, unsigned xo)
{
	bool words = (xo & 0x80) != 0, all = xo == 0x788;
	if (words) {
		/* Place both sources in the odd slots, zeroing unused lanes. */
		vmul_shift(t, 3, 2, X1, X0, 32);
		vmul_shift(t, 3, 6, X1, X1, 32);
		vmul_shift(t, 3, 6, X0, X0, 32);
		vmul_shift(t, 3, 2, X2, X2, 32);
		vmul_shift(t, 3, 6, X2, X2, 32);
		if (all) {
			x86_vpi(B, X86_VPXOR, X3, X3, X3);
			x86_vex_rr(B, 3, 1, 0, 0x02, X2, X3, X2); /* vpblendd */
			x86_byte(B, 8);
		}
	} else {
		x86_vpi(B, X86_VPCMPEQB, X1, X1, X1);
		vmul_shift(t, 1, 2, X1, X1, 15); /* halfword ones */
		if (xo != 0x648) {
			x86_vpbroadcast(B, X86_VPBROADCASTB, X3, X1);
			bool u = xo == 0x608;
			x86_vex_rr(B, 2, 1, 0, 0x04, X0, u ? X0 : X3, u ? X3 : X0); /* vpmaddubsw */
		}
		vmul_maddwd(t, X0, X0, X1);
	}
	vmul_sum_wide(t, xo != 0x608, words, all);
}

static bool vector_multiply(struct tx *t, uint32_t i)
{
	unsigned xo = i & 0x7ff, va = i & 63;
	bool add = va >= 0x20 && va <= 0x22, sum = va >= 0x24 && va <= 0x29;
	bool product = (xo & ~0x340u) == 8;
	if (!add && !sum && !product && xo != 0x608 && xo != 0x648 && xo != 0x688 && xo != 0x708 && xo != 0x788)
		return false;

	bool half = add || (sum ? va >= 0x26 : (xo & 0x40) != 0);
	x86_vmovdqu(B, false, X0, vr((i >> 16) & 31));
	if (half || (!sum && (xo & 0x80)))
		vector_reverse(t, X0, half ? K_REV16 : K_REV32);
	if (add || sum || product) {
		x86_vmovdqu(B, false, X1, vr((i >> 11) & 31));
		if (half)
			vector_reverse(t, X1, K_REV16);
	}
	if (product) {
		bool even = (xo & 0x200) != 0, sign = (xo & 0x100) != 0;
		vmul_select(t, X0, X0, half, even, sign);
		vmul_select(t, X1, X1, half, even, sign);
		vmul_product(t, X0, X0, X1, half);
	} else {
		x86_vmovdqu(B, false, X2, vr((i >> (add || sum ? 6 : 11)) & 31));
		vector_reverse(t, X2, add ? K_REV16 : K_REV32);
		if (add)
			vmul_add(t, va);
		else if (sum)
			vmul_sum(t, va);
		else
			vmul_horizontal(t, xo);
	}
	vector_reverse(t, X0, add || (product && !half) ? K_REV16 : K_REV32);
	x86_vmovdqu(B, true, X0, vr((i >> 21) & 31));
	return true;
}
