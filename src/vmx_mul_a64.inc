/* Classic VMX integer products and reductions. Lane sizes are log2(bytes).
 * For widening instructions Q selects the upper half and U unsigned data. */
static unsigned vmul_flags(bool sign, unsigned high)
{
	return high << 30 | (unsigned)!sign << 29;
}

static void vmul_long(struct tx *t, unsigned size, bool sign, unsigned high, unsigned d)
{
	/* SMULL/UMULL from v0 and v1. */
	emit(t, a64_vec(0x0E20C000u | vmul_flags(sign, high), size, d, 0, 1));
}

static void vmul_addwide(struct tx *t, unsigned size, bool sign, unsigned high, unsigned acc)
{
	/* SADDW/UADDW: add the selected half of acc to v3 or v4. */
	emit(t, a64_vec(0x0E201000u | vmul_flags(sign, high), size, 3 + high, 3 + high, acc));
}

static void vmul_pairs(struct tx *t, unsigned size, bool sign, unsigned d, unsigned n)
{
	/* SADDLP/UADDLP: pairwise widening sum. */
	emit(t, a64_vec(0x0E202800u | vmul_flags(sign, 1), size, d, n, 0));
}

static void vmul_narrow(struct tx *t, unsigned size, bool sign, unsigned high)
{
	/* SQXTN/UQXTN from v3/v4 to v2. */
	emit(t, a64_vec(0x0E214800u | vmul_flags(sign, high), size, 2, 3 + high, 0));
}

static void vmul_sum(struct tx *t, unsigned va)
{
	bool sign = va >= 0x28, bytes = va <= 0x25;
	for (unsigned h = 0; h < 2; h++) {
		unsigned p = 3 + h;
		if (va == 0x25) {
			/* vmsummbm: SXTL A, UXTL B. Each product fits signed H. */
			emit(t, 0x0F08A400u | vmul_flags(true, h) | p);
			emit(t, 0x0F08A400u | vmul_flags(false, h) | 1 << 5 | 5);
			emit(t, a64_vec(0x4E209C00, 1, p, p, 5)); /* MUL */
		} else {
			vmul_long(t, !bytes, sign, h, p);
		}
		if (bytes)
			vmul_pairs(t, 1, va == 0x25, p, p);
		if (va == 0x27 || va == 0x29) {
			/* Even the sum of two signed products can exceed INT32_MAX. */
			vmul_pairs(t, 2, sign, p, p);
			vmul_addwide(t, 2, sign, h, 2);
		}
	}
	if (va == 0x27 || va == 0x29) {
		vmul_narrow(t, 2, sign, 0);
		vmul_narrow(t, 2, sign, 1);
	} else {
		emit(t, a64_vec(0x4E20BC00, 2, 3, 3, 4)); /* ADDP */
		emit(t, a64_vec(A64_VADD, 2, 2, 2, 3));
	}
}

static void vmul_horizontal(struct tx *t, unsigned xo, unsigned size)
{
	bool sign = xo != 0x608;
	if (size < 2) {
		if (!size)
			vmul_pairs(t, 0, sign, 0, 0);
		vmul_pairs(t, 1, sign, 0, 0);
		emit(t, a64_vec(sign ? A64_SQADD : A64_UQADD, 2, 2, 0, 1));
		return;
	}
	/* vsum2sws uses B[1,3]; vsumsws uses B[3] only. Duplicate the
	 * latter sum so neither lane can cause a spurious saturation. */
	vmul_pairs(t, 2, true, 3, 0);
	if (xo == 0x788) {
		emit(t, a64_vec(0x4E20BC00, 3, 3, 3, 3)); /* ADDP */
		emit(t, a64_dup(2, 1, 1, false, 3));
	} else {
		emit(t, a64_vec(0x4E005800, 2, 1, 1, 1)); /* UZP2 */
	}
	vmul_addwide(t, 2, true, 0, 1);
	vmul_narrow(t, 2, true, 0);
	emit(t, a64_movi_16b(0, 0));
	emit(t, a64_vec(A64_ZIP1, 2, 2, 0, 2));
	if (xo == 0x788)
		emit(t, a64_vext(2, 0, 2, 8));
}

static bool vector_multiply(struct tx *t, uint32_t i, unsigned base, unsigned off)
{
	unsigned xo = i & 2047, va = i & 63;
	bool madd = va >= 0x20 && va <= 0x22, msum = va >= 0x24 && va <= 0x29;
	bool parity = (xo & ~0x340u) == 8;
	bool sum = xo == 0x608 || xo == 0x648 || xo == 0x688 || xo == 0x708 || xo == 0x788;
	if (!madd && !msum && !parity && !sum)
		return false;

	unsigned d = (i >> 21) & 31, a = (i >> 16) & 31, b = (i >> 11) & 31, c = (i >> 6) & 31;
	unsigned size = madd ? 1 : msum ? (va >= 0x26) : c & 3;
	unsigned result = parity ? size + 1 : madd ? 1 : 2;
	bool sat = sum || (madd && va != 0x22) || va == 0x27 || va == 0x29;
	emit(t, a64_q_ldst(true, 0, base, off + 16 * a));
	emit(t, a64_q_ldst(true, 1, base, off + 16 * b));
	if (madd || msum) {
		emit(t, a64_q_ldst(true, 2, base, off + 16 * c));
		emit(t, a64_vrev(result, 2, 2));
	}
	if (size)
		emit(t, a64_vrev(size, 0, 0));
	if (size || sum)
		emit(t, a64_vrev(sum ? 2 : size, 1, 1));
	if (sat)
		vector_sat_begin(t);
	if (parity) {
		unsigned uzp = (xo & 0x200) ? 0x4E001800 : 0x4E005800; /* UZP1/2 */
		emit(t, a64_vec(uzp, size, 0, 0, 0));
		emit(t, a64_vec(uzp, size, 1, 1, 1));
		vmul_long(t, size, xo & 0x100, 0, 2);
	} else if (sum) {
		vmul_horizontal(t, xo, size);
	} else if (msum) {
		vmul_sum(t, va);
	} else if (va == 0x22) {
		emit(t, a64_vec(0x4E209400, 1, 2, 0, 1)); /* MLA */
	} else {
		/* Keep +32768 from (-32768 * -32768) until after adding C. */
		for (unsigned h = 0; h < 2; h++) {
			vmul_long(t, 1, true, h, 3 + h);
			unsigned shift = va == 0x21 ? 0x4F312400 : 0x4F310400; /* SRSHR/SSHR #15 */
			emit(t, shift | (3 + h) << 5 | (3 + h));
			vmul_addwide(t, 1, true, h, 2);
		}
		vmul_narrow(t, 1, true, 0);
		vmul_narrow(t, 1, true, 1);
	}
	emit(t, a64_vrev(result, 2, 2));
	emit(t, a64_q_ldst(false, 2, base, off + 16 * d));
	if (sat)
		vector_sat_end(t);
	return true;
}
