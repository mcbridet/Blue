/* Two lanes at a time in double precision, with the same reductions and
 * fused polynomial as vmx_fp.c. X2 holds y on entry, X3 the result. */
static void estimate_pair(struct tx *t, bool log)
{
	if (log) {
		/* n = exponent plus the top fraction bit, m = y / 2^n.
		 * OR the biased n into 2^52 for an exact conversion to double. */
		x86_vex_rm(B, 1, 1, 0, 0xD4, X3, X2, ST(vmx_k[VMX_HALF_BIT]), 0); /* vpaddq */
		vmul_shift(t, 3, 2, X3, X3, 52);
		vmul_shift(t, 3, 6, X4, X3, 52);
		x86_vex_rr(B, 1, 1, 0, 0xFB, X2, X2, X4); /* vpsubq */
		x86_vex_rm(B, 1, 1, 0, 0xD4, X2, X2, ST(vmx_k[VMX_EXP]), 0);
		x86_vpd_m(B, X86_VORPD, X3, X3, ST(vmx_k[VMX_BIAS]));
		x86_vex_rm(B, 1, 1, 0, 0x5C, X3, X3, ST(vmx_k[VMX_BIAS_PLUS_1023]), 0);
		/* z = (m-1)/(m+1), |z| <= 1/5. */
		x86_vex_rm(B, 1, 1, 0, 0x58, X5, X2, ST(vmx_k[VMX_EXP]), 0);
		x86_vex_rm(B, 1, 1, 0, 0x5C, X4, X2, ST(vmx_k[VMX_EXP]), 0);
		x86_vex_rr(B, 1, 1, 0, 0x5E, X4, X4, X5);
		x86_vex_rr(B, 1, 1, 0, 0x59, X2, X4, X4);
	} else {
		/* Round y to integer n using 1.5*2^52. The low bits of the
		 * rounded sum, shifted to the exponent field, give the scale. */
		x86_vex_rm(B, 1, 1, 0, 0x58, X3, X2, ST(vmx_k[VMX_ROUND]), 0);
		x86_vex_rm(B, 1, 1, 0, 0x5C, X4, X3, ST(vmx_k[VMX_ROUND]), 0);
		x86_vex_rr(B, 1, 1, 0, 0x5C, X2, X2, X4); /* y - n */
		vmul_shift(t, 3, 6, X3, X3, 52);
		x86_vex_rm(B, 1, 1, 0, 0xD4, X3, X3, ST(vmx_k[VMX_EXP]), 0); /* 2^n */
	}
	unsigned k = log ? VMX_LOG_LAST : VMX_EXP_LAST;
	x86_vmovdqu(B, false, X5, ST(vmx_k[k]));
	while (k > (log ? VMX_LOG : VMX_EXP)) {
		k--;
		x86_vex_rm(B, 2, 1, 1, 0xA8, X5, X2, ST(vmx_k[k]), 0); /* vfmadd213pd */
	}
	if (log)
		x86_vex_rr(B, 2, 1, 1, 0xB8, X3, X4, X5); /* n + z*P(z^2) */
	else
		x86_vex_rr(B, 1, 1, 0, 0x59, X3, X3, X5);
}

static void vector_estimate(struct tx *t, unsigned xo, unsigned b, unsigned d)
{
	x86_vmovdqu(B, false, X0, vr(b));
	vector_reverse(t, X0, K_REV32);
	vector_flush(t, X0);
	if (xo == 266) { /* vrefp */
		vps_splat(t, X1, 0x3F800000);
		x86_vex_rr(B, 1, 0, 0, 0x5E, X1, X1, X0); /* vdivps */
	} else {
		if (xo == 394) { /* vexptefp: clamp to the limits of binary32 */
			vps_splat(t, X3, 0xC3160000); /* -150 */
			x86_vex_rr(B, 1, 0, 0, 0x5F, X0, X0, X3);
			vps_splat(t, X3, 0x43000000); /* 128 */
			x86_vex_rr(B, 1, 0, 0, 0x5D, X0, X0, X3);
		}
		for (unsigned h = 0; h < 2; h++) {
			if (h)
				vps_shift_bytes(t, false, X2, X0, 8);
			x86_vex_rr(B, 1, 0, 0, 0x5A, X2, 0, h ? X2 : X0); /* vcvtps2pd */
			if (xo == 330) { /* vrsqrtefp */
				x86_vex_rr(B, 1, 1, 0, 0x51, X2, 0, X2); /* vsqrtpd */
				x86_vmovdqu(B, false, X3, ST(vmx_k[VMX_EXP]));
				x86_vex_rr(B, 1, 1, 0, 0x5E, X3, X3, X2);
			} else {
				estimate_pair(t, xo == 458);
			}
			x86_vex_rr(B, 1, 1, 0, 0x5A, h ? X3 : X1, 0, X3); /* vcvtpd2ps */
		}
		x86_vex_rr(B, 1, 1, 0, 0x6C, X1, X1, X3); /* vpunpcklqdq */
		if (xo == 394) { /* restore input NaNs after clamping */
			x86_vmovdqu(B, false, X0, vr(b));
			vector_reverse(t, X0, K_REV32);
		}
	}
	if (xo == 458 || xo == 330) {
		x86_vpi(B, X86_VPXOR, X3, X3, X3);
		if (xo == 458) {
			x86_vmovdqu(B, false, X2, x86_rip(t->j->code + K_INF));
			x86_vcmpps(B, X4, X0, X2, 0);
			x86_vpblendvb(B, X1, X1, X2, X4); /* log2(+inf) */
			x86_vpd_m(B, X86_VORPD, X2, X2, x86_rip(t->j->code + K_NEG));
			x86_vcmpps(B, X4, X0, X3, 0);
			x86_vpblendvb(B, X1, X1, X2, X4); /* log2(+/-0) */
		}
		x86_vcmpps(B, X4, X0, X3, 17); /* negative */
		vps_splat(t, X2, 0x7FC00000);
		x86_vpblendvb(B, X1, X1, X2, X4);
	}
	x86_vcmpps(B, X4, X0, X0, 3); /* propagate and quiet input NaNs */
	x86_vpd_m(B, X86_VORPD, X0, X0, x86_rip(t->j->code + K_QUIET));
	x86_vpblendvb(B, X1, X1, X0, X4);
	if (xo == 266 || xo == 394)
		vector_flush(t, X1);
	vector_reverse(t, X1, K_REV32);
	x86_vmovdqu(B, true, X1, vr(d));
}
