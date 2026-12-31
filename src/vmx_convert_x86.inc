/* X0 holds the source and result in native word order. Scaling by a power
 * of two is exact unless the result already exceeds the saturation range. */
static void vcvt_scale(struct tx *t, int exponent)
{
	if (exponent) {
		vps_splat(t, X5, (127u + exponent) << 23);
		x86_vex_rr(B, 1, 0, 0, 0x59, X0, X0, X5); /* vmulps */
	}
}

static void vcvt_from_fixed(struct tx *t, bool sign, unsigned scale)
{
	if (!sign) {
		/* Both 16-bit halves convert exactly. Round just once when
		 * recombining them, including ties near UINT32_MAX. */
		x86_vpsrd(B, false, X1, X0, 16);
		vps_splat(t, X2, 0xFFFF);
		x86_vpi(B, X86_VPAND, X0, X0, X2);
		x86_vex_rr(B, 1, 0, 0, 0x5B, X1, 0, X1); /* vcvtdq2ps */
	}
	x86_vex_rr(B, 1, 0, 0, 0x5B, X0, 0, X0); /* vcvtdq2ps */
	if (!sign) {
		vps_splat(t, X2, 0x47800000); /* 2^16 */
		x86_vfma231ps(B, false, X0, X1, X2);
	}
	vcvt_scale(t, -(int)scale);
}

static void vcvt_to_fixed(struct tx *t, bool sign, unsigned scale)
{
	/* Even at scale 31 subnormals truncate to zero, regardless of NJ.
	 * Ordered comparisons exclude NaNs. Negative unsigned fractions
	 * greater than -1 truncate to zero without setting SAT. */
	vcvt_scale(t, scale);
	vps_splat(t, X1, sign ? 0xCF000000 : 0xBF800000); /* -2^31 or -1 */
	vps_splat(t, X2, sign ? 0x4F000000 : 0x4F800000); /* 2^31 or 2^32 */
	x86_vcmpps(B, X3, X0, X1, sign ? 17 : 18); /* LT_OQ or LE_OQ */
	x86_vcmpps(B, X4, X0, X2, 29); /* GE_OQ */
	x86_vpi(B, X86_VPOR, X3, X3, X4);
	vector_sat(t, X3);
	if (sign) {
		/* CVTT returns INT_MIN for either overflow. Flip all bits
		 * for positive overflow, and clear NaN lanes. */
		x86_vcmpps(B, X1, X0, X0, 3);
		x86_vex_rr(B, 1, 2, 0, 0x5B, X0, 0, X0); /* vcvttps2dq */
		x86_vpi(B, X86_VPXOR, X0, X0, X4);
		x86_vpi(B, X86_VPANDN, X0, X1, X0);
	} else {
		/* MAXPS selects its second operand for NaN. Move the upper
		 * half into signed range, then restore bit 31 after CVTT. */
		x86_vpi(B, X86_VPXOR, X1, X1, X1);
		x86_vex_rr(B, 1, 0, 0, 0x5F, X0, X0, X1); /* vmaxps */
		vps_splat(t, X2, 0x4F000000);
		x86_vcmpps(B, X3, X0, X2, 29);
		x86_vpi(B, X86_VPAND, X2, X2, X3);
		x86_vaddsubps(B, true, X0, X0, X2);
		x86_vex_rr(B, 1, 2, 0, 0x5B, X0, 0, X0); /* vcvttps2dq */
		x86_vpd_m(B, X86_VANDPD, X3, X3, x86_rip(t->j->code + K_NEG));
		x86_vpi(B, X86_VPOR, X0, X0, X3);
		x86_vpi(B, X86_VPOR, X0, X0, X4);
	}
}

static void vcvt_round(struct tx *t, unsigned mode)
{
	if (mode == 1 || mode == 2) /* only floor and ceil distinguish tiny values from signed zero */
		vector_flush(t, X0);
	/* ROUNDPS quiets signaling NaNs while retaining sign and payload. */
	x86_vex_rr(B, 3, 1, 0, 0x08, X0, 0, X0);
	x86_byte(B, mode | 8);
}

static bool vector_convert(struct tx *t, uint32_t i)
{
	unsigned xo = i & 2047, a = (i >> 16) & 31;
	if ((xo & ~0x1C0u) != 522 || (xo < 778 && a))
		return false;
	x86_vmovdqu(B, false, X0, vr((i >> 11) & 31));
	vector_reverse(t, X0, K_REV32);
	if (xo < 778) {
		static const unsigned modes[] = { 0, 3, 2, 1 }; /* vrfin, vrfiz, vrfip, vrfim */
		vcvt_round(t, modes[(xo >> 6) & 3]);
	} else if (xo < 906) {
		vcvt_from_fixed(t, xo & 64, a); /* vcfux, vcfsx */
	} else {
		vcvt_to_fixed(t, xo & 64, a); /* vctuxs, vctsxs */
	}
	vector_reverse(t, X0, K_REV32);
	x86_vmovdqu(B, true, X0, vr((i >> 21) & 31));
	return true;
}
