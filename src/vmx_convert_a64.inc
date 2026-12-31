/* FCVTZS/U clamps and maps NaNs to zero, but doesn't set FPSR.QC.
 * Compare the original input against exact, unscaled powers of two.
 * Signed -2^31 is valid; unsigned negatives only saturate once truncation
 * reaches -1. Both comparisons are false for NaNs. */
static void vcvt_sat(struct tx *t, unsigned scale, bool sign)
{
	unsigned hi = (127 + (sign ? 31 : 32) - scale) << 23;
	unsigned lo = 0x80000000u | (sign ? hi : (127 - scale) << 23);
	mov32(t, 10, hi);
	emit(t, a64_dup(2, 2, 10, true, 0));
	mov32(t, 10, lo);
	emit(t, a64_dup(2, 3, 10, true, 0));
	emit(t, a64_vec(A64_VFCMGE, 0, 2, 0, 2));
	emit(t, a64_vec(sign ? A64_VFCMGT : A64_VFCMGE, 0, 3, 3, 0));
	emit(t, a64_vec(A64_VORR, 0, 2, 2, 3));
	emit(t, 0x6EB0A842u); /* UMAXV s2, v2.4s */
	emit(t, a64_fmov_gp(false, false, 11, 2));
	ubfx(t, 11, 11, 0, 1);
	ld32(t, 10, OFF(vmx.vscr));
	emit(t, a64_logic(0, A64_ORR, 0, 10, 10, 11, A64_LSL, 0));
	st32(t, 10, OFF(vmx.vscr));
}

static bool vector_convert(struct tx *t, uint32_t i, unsigned base, unsigned off)
{
	unsigned xo = i & 2047, scale = (i >> 16) & 31;
	unsigned d = (i >> 21) & 31, b = (i >> 11) & 31;
	if ((xo & ~0x1C0u) != 522 || (xo < 778 && scale))
		return false;

	emit(t, a64_q_ldst(true, 0, base, off + 16 * b));
	emit(t, a64_vrev(2, 0, 0));
	if (xo < 778) {
		/* FRINTN/Z/P/M v1.4s, v0.4s preserve signed zero and quiet
		 * NaNs in place under the JIT's default FP environment. */
		static const uint32_t round_op[] = {
			0x4E218801u, 0x4EA19801u, 0x4EA18801u, 0x4E219801u
		};
		if (xo >= 650) /* only ceil and floor distinguish tiny values from signed zero */
			vector_flush(t, 0);
		emit(t, round_op[(xo - 522) >> 6]);
	} else {
		bool sign = xo & 64, to_fixed = xo >= 906;
		/* SCVTF/UCVTF or FCVTZS/FCVTZU v1.4s, v0.4s[, #scale].
		 * The immediate form encodes 64 - fbits; zero needs its own op. */
		uint32_t op = to_fixed ? 0x4EA1B801u : 0x4E21D801u;
		if (scale)
			op = (to_fixed ? 0x4F00FC01u : 0x4F00E401u) | (64 - scale) << 16;
		emit(t, op | (unsigned)!sign << 29);
		if (to_fixed)
			vcvt_sat(t, scale, sign);
	}
	emit(t, a64_vrev(2, 1, 1));
	emit(t, a64_q_ldst(false, 1, base, off + 16 * d));
	return true;
}
