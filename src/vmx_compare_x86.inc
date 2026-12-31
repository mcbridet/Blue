/* Use integer ordering throughout, independent of MXCSR (including DAZ
 * and exception masks). X3 holds the sign bit, X4 the exponent mask. */
/* Complement the magnitude of negative numbers. This involution maps
 * -0 and +0 to adjacent signed integers (-1 and 0), in min/max order. */
static void vcmp_key(struct tx *t, unsigned x)
{
	x86_vpsrd(B, true, X5, x, 31);
	x86_vpsrd(B, false, X5, X5, 1);
	x86_vpi(B, X86_VPXOR, x, x, X5);
}

static void vcmp_minmax(struct tx *t, bool min)
{
	x86_vpi(B, X86_VPANDN, X2, X3, X0);
	x86_vpi(B, X86_VPANDN, X3, X3, X1);
	x86_vpi(B, X86_VPCMPGTD, X2, X2, X4);
	x86_vpi(B, X86_VPCMPGTD, X3, X3, X4);
	/* Keep the first NaN's sign and payload and set its quiet bit. */
	x86_vpblendvb(B, X4, X1, X0, X2);
	x86_vpd_m(B, X86_VORPD, X4, X4, x86_rip(t->j->code + K_QUIET));
	x86_vpi(B, X86_VPOR, X2, X2, X3);
	vcmp_key(t, X0);
	vcmp_key(t, X1);
	x86_vpi(B, min ? X86_VPMINSD : X86_VPMAXSD, X0, X0, X1);
	vcmp_key(t, X0);
	x86_vpblendvb(B, X0, X0, X4, X2);
}

static void vcmp_masks(struct tx *t, unsigned op)
{
	/* Signed magnitudes collapse both zeros. X2 marks unordered lanes. */
	x86_vpi(B, X86_VPANDN, X2, X3, X0);
	x86_vpi(B, X86_VPANDN, X5, X3, X1);
	x86_vex_rr(B, 2, 1, 0, 0x0A, X0, X2, X0); /* vpsignd */
	x86_vex_rr(B, 2, 1, 0, 0x0A, X1, X5, X1);
	x86_vpi(B, X86_VPMAXSD, X2, X2, X5);
	x86_vpi(B, X86_VPCMPGTD, X2, X2, X4);
	if (op == 966) {
		/* A > B sets bit 31; -A > B sets bit 30. NaNs set both. */
		x86_vpi(B, X86_VPXOR, X4, X4, X4);
		x86_vpi(B, X86_VPSUBD, X4, X4, X0);
		x86_vpi(B, X86_VPCMPGTD, X0, X0, X1);
		x86_vpi(B, X86_VPCMPGTD, X4, X4, X1);
		x86_vpi(B, X86_VPOR, X0, X0, X2);
		x86_vpi(B, X86_VPOR, X4, X4, X2);
		x86_vpi(B, X86_VPAND, X0, X0, X3);
		x86_vpi(B, X86_VPAND, X4, X4, X3);
		x86_vpsrd(B, false, X4, X4, 1);
		x86_vpi(B, X86_VPOR, X0, X0, X4);
	} else {
		if (op == 454) /* A >= B iff A == max(A, B) */
			x86_vpi(B, X86_VPMAXSD, X1, X0, X1);
		x86_vpi(B, op == 710 ? X86_VPCMPGTD : X86_VPCMPEQD, X0, X0, X1);
		x86_vpi(B, X86_VPANDN, X0, X2, X0);
	}
}

static bool vector_compare_fp(struct tx *t, uint32_t i)
{
	unsigned xo = i & 2047, op = xo & 1023;
	bool minmax = xo == 1034 || xo == 1098;
	bool record = (xo & 1024) && (op == 198 || op == 454 || op == 710);
	if (!minmax && op != 966 && !record)
		return false;

	vector_inputs(t, (i >> 16) & 31, (i >> 11) & 31, 2);
	x86_test_mi(B, 4, x86_m(R_CPU, OFF(vmx.vscr)), 0x10000);
	uint8_t *ieee = fwd(t, X86_E);
	vector_flush_nj(t, X0);
	vector_flush_nj(t, X1);
	land(t, ieee);
	x86_vmovdqu(B, false, X3, x86_rip(t->j->code + K_NEG));
	x86_vmovdqu(B, false, X4, x86_rip(t->j->code + K_INF));

	if (minmax)
		vcmp_minmax(t, xo == 1098);
	else {
		vcmp_masks(t, op);
		if (xo & 1024)
			vector_cr6(t);
	}
	if (minmax || op == 966)
		vector_reverse(t, X0, K_REV32);
	x86_vmovdqu(B, true, X0, vr((i >> 21) & 31));
	return true;
}
