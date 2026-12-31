/* Estimate instructions. Split into pairs of doubles for the same
 * range reduction, fused polynomial and final rounding as vmx_fp.c. */
static void estimate_constant(struct tx *t, unsigned reg, unsigned k)
{
	emit(t, a64_q_ldst(true, reg, R_STATE, offsetof(struct jit_state, vmx_k) + 16 * k));
}

/* v2 holds the two inputs. For log2, find y = m*2^n, 0.75 <= m < 1.5,
 * using the high mantissa bit to choose the nearer exponent. For exp2,
 * adding 1.5*2^52 rounds to an integer and leaves n in the low bits. */
static void estimate_pair(struct tx *t, bool log)
{
	if (log) {
		estimate_constant(t, 4, VMX_HALF_BIT);
		emit(t, a64_vec(A64_VADD, 3, 3, 2, 4));
		emit(t, 0x6F4C0463u); /* USHR v3.2d, v3.2d, #52 */
		emit(t, 0x4F745464u); /* SHL v4.2d, v3.2d, #52 */
		emit(t, a64_vec(A64_VSUB, 3, 2, 2, 4));
		estimate_constant(t, 4, VMX_BIAS);
		emit(t, a64_vec(A64_VORR, 0, 3, 3, 4));
		estimate_constant(t, 4, VMX_BIAS_PLUS_1023);
		emit(t, a64_vec(A64_VFSUB, 1, 3, 3, 4)); /* n */
		estimate_constant(t, 4, VMX_EXP); /* 1.0 */
		emit(t, a64_vec(A64_VADD, 3, 2, 2, 4)); /* m */
		emit(t, a64_vec(A64_VFADD, 1, 5, 2, 4));
		emit(t, a64_vec(A64_VFSUB, 1, 2, 2, 4));
		emit(t, a64_vec(A64_VFDIV, 1, 6, 2, 5)); /* z = (m-1)/(m+1) */
		emit(t, a64_vec(A64_VFMUL, 1, 2, 6, 6));
	} else {
		estimate_constant(t, 4, VMX_ROUND);
		emit(t, a64_vec(A64_VFADD, 1, 3, 2, 4));
		emit(t, a64_vec(A64_VFSUB, 1, 5, 3, 4));
		emit(t, a64_vec(A64_VFSUB, 1, 2, 2, 5)); /* y - n */
		emit(t, 0x4F745463u); /* SHL v3.2d, v3.2d, #52 */
		estimate_constant(t, 4, VMX_EXP);
		emit(t, a64_vec(A64_VADD, 3, 3, 3, 4)); /* 2^n */
	}
	unsigned k = log ? VMX_LOG_LAST : VMX_EXP_LAST, acc = 4;
	estimate_constant(t, acc, k);
	while (k > (log ? VMX_LOG : VMX_EXP)) {
		estimate_constant(t, acc ^ 1, --k);
		emit(t, a64_vec(A64_VFMLA, 1, acc ^ 1, acc, 2));
		acc ^= 1;
	}
	if (log)
		emit(t, a64_vec(A64_VFMLA, 1, 3, acc, 6)); /* n + z*P(z^2) */
	else
		emit(t, a64_vec(A64_VFMUL, 1, 3, 3, acc));
}

static void vector_estimate(struct tx *t, unsigned xo, unsigned b, unsigned d, unsigned base, unsigned off)
{
	emit(t, a64_q_ldst(true, 0, base, off + 16 * b));
	emit(t, a64_vrev(2, 0, 0));
	vector_flush(t, 0);
	if (xo == 266) { /* vrefp */
		emit(t, 0x4F03F601u); /* FMOV v1.4s, #1.0 */
		emit(t, a64_vec(A64_VFDIV, 0, 1, 1, 0));
	} else {
		if (xo == 394) { /* vexptefp: clamp to the limits of binary32 */
			mov32(t, 10, 0xC3160000u); /* -150 */
			emit(t, a64_dup(2, 6, 10, true, 0));
			emit(t, a64_vec(0x4E20C400, 0, 6, 0, 6)); /* FMAXNM */
			emit(t, a64_imm_4s(false, 7, 0x43, 3)); /* 128 */
			emit(t, a64_vec(0x4EA0C400, 0, 6, 6, 7)); /* FMINNM */
		}
		for (unsigned h = 0; h < 2; h++) {
			unsigned src = xo == 394 ? 6 : 0;
			emit(t, 0x0E617802u | h << 30 | src << 5); /* FCVTL/FCVTL2 */
			if (xo == 330) { /* vrsqrtefp */
				emit(t, 0x6EE1F842u); /* FSQRT v2.2d, v2.2d */
				emit(t, 0x6F03F603u); /* FMOV v3.2d, #1.0 */
				emit(t, a64_vec(A64_VFDIV, 1, 3, 3, 2));
			} else {
				estimate_pair(t, xo == 458);
			}
			emit(t, 0x0E616861u | h << 30); /* FCVTN/FCVTN2 v1, v3.2d */
		}
	}
	if (xo == 458) {
		/* log2(+inf) = +inf; log2(+/-0) = -inf. */
		emit(t, a64_imm_4s(false, 2, 0x7F, 3));
		emit(t, a64_imm_4s(true, 2, 0x80, 2));
		emit(t, a64_vec(A64_CMEQ, 2, 4, 0, 2));
		emit(t, a64_vec(A64_VBIT, 0, 1, 2, 4));
		emit(t, a64_vfneg(2, 2));
		emit(t, 0x4EA0D804u); /* FCMEQ v4.4s, v0.4s, #0 */
		emit(t, a64_vec(A64_VBIT, 0, 1, 2, 4));
	}
	if (xo == 458 || xo == 330) {
		emit(t, 0x4EA0E804u); /* FCMLT v4.4s, v0.4s, #0 */
		emit(t, a64_imm_4s(false, 2, 0x7F, 3));
		emit(t, a64_imm_4s(true, 2, 0xC0, 2));
		emit(t, a64_vec(A64_VBIT, 0, 1, 2, 4));
	}
	emit(t, a64_vec(A64_VFCMEQ, 0, 4, 0, 0));
	emit(t, a64_imm_4s(true, 0, 0x40, 2)); /* propagate and quiet an input NaN */
	emit(t, a64_vec(A64_VBIF, 0, 1, 0, 4));
	if (xo == 266 || xo == 394)
		vector_flush(t, 1);
	emit(t, a64_vrev(2, 1, 1));
	emit(t, a64_q_ldst(false, 1, base, off + 16 * d));
}
