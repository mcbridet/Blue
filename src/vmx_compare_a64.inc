/* NJ replaces subnormals with signed zero. Clear the magnitude only in
 * lanes below the smallest normal, leaving NaN payloads untouched. */
static void vcmp_flush(struct tx *t)
{
	ld32(t, 10, OFF(vmx.vscr));
	uint32_t *skip = fwd(t, a64_tbz(false, 10, 16, 0));
	vector_flush_nj(t, 0);
	vector_flush_nj(t, 1);
	if (!t->overflow)
		patch(t, skip, FIX_IMM14, t->p);
}

static void vcmp_bounds(struct tx *t)
{
	/* Complement the ordered in-bounds tests: unordered fails both. */
	emit(t, a64_vfneg(3, 1));
	emit(t, a64_vec(A64_VFCMGE, 0, 4, 1, 0));
	emit(t, a64_vec(A64_VFCMGE, 0, 5, 0, 3));
	emit(t, a64_imm_4s(false, 2, 0x80, 3));
	emit(t, a64_imm_4s(false, 3, 0x40, 3));
	emit(t, a64_vec(A64_VBIC, 0, 2, 2, 4));
	emit(t, a64_vec(A64_VBIC, 0, 3, 3, 5));
	emit(t, a64_vec(A64_VORR, 0, 2, 2, 3));
}

/* No bounds lane can be all ones. Set only EQ if every lane is zero. */
static void vcmp_bounds_cr6(struct tx *t)
{
	emit(t, 0x6EB0A843u); /* umaxv s3, v2.4s */
	emit(t, a64_fmov_gp(false, false, 10, 3));
	emit(t, a64_addsub_imm(0, 1, 1, A64_ZR, 10, 0));
	mov32(t, 11, CR_EQ);
	emit(t, a64_csel(0, 0, 0, 11, 11, A64_ZR, A64_EQ));
	bfi(t, rw(t, G_CR), 11, 4, 4);
}

static bool vector_compare_fp(struct tx *t, uint32_t i, unsigned base, unsigned off)
{
	unsigned xo = i & 2047;
	bool minmax = xo == 1034 || xo == 1098;
	bool bounds = (xo & 1023) == 966;
	if (!minmax && !bounds && xo != (1024 | 198) && xo != (1024 | 454) && xo != (1024 | 710))
		return false;

	unsigned d = (i >> 21) & 31, a = (i >> 16) & 31, b = (i >> 11) & 31;
	emit(t, a64_q_ldst(true, 0, base, off + a * 16));
	emit(t, a64_q_ldst(true, 1, base, off + b * 16));
	emit(t, a64_vrev(2, 0, 0));
	emit(t, a64_vrev(2, 1, 1));
	vcmp_flush(t);
	emit(t, a64_mrs_fpsr(11));
	if (minmax) {
		/* FMAX/FMIN order signed zeros correctly. Repair NaNs in A,B order. */
		const unsigned src[3] = { 0, 1, 0 };
		emit(t, a64_vec(xo == 1034 ? 0x4E20F400u : 0x4EA0F400u, 0, 2, 0, 1));
		vector_nans(t, 2, src, false);
	} else if (bounds) {
		vcmp_bounds(t);
	} else {
		enum a64_vec op = (xo & 1023) == 198 ? A64_VFCMEQ : (xo & 1023) == 454 ? A64_VFCMGE : A64_VFCMGT;
		emit(t, a64_vec(op, 0, 2, 0, 1));
	}
	emit(t, a64_msr_fpsr(11));
	if (bounds && (xo & 1024))
		vcmp_bounds_cr6(t);
	if (minmax || bounds)
		emit(t, a64_vrev(2, 2, 2));
	else
		vector_cr6(t); /* Boolean masks are byte-order independent. */
	emit(t, a64_q_ldst(false, 2, base, off + d * 16));
	return true;
}
