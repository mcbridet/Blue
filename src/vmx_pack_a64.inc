/* Classic VMX packs and shifts. Inputs v0/v1 and result v2 use guest byte
 * order at the memory boundary. Lane sizes are log2(bytes), as in a64_vec. */
enum {
	vps_ushl = 0x6E204400, vps_sshl = 0x4E204400, vps_tbl = 0x4E000000,
	vps_uzp1 = 0x4E001800, vps_uzp2 = 0x4E005800,
	vps_shl = 0x4F005400, vps_sli = 0x6F005400, vps_sri = 0x6F004400,
	vps_ushr = 0x6F000400, vps_sshr = 0x4F000400,
};

static uint32_t vps_imm(unsigned op, unsigned bits, unsigned d, unsigned n, unsigned shift)
{
	unsigned imm = op == vps_shl || op == vps_sli ? bits + shift : 2 * bits - shift;
	return op | imm << 16 | n << 5 | d;
}

static void vps_pack(struct tx *t, unsigned size, unsigned mode)
{
	if (!mode) {
		/* In guest order the low halves are already the odd lanes. */
		emit(t, a64_vec(vps_uzp2, size, 2, 0, 1));
		return;
	}
	emit(t, a64_vrev(size + 1, 0, 0));
	emit(t, a64_vrev(size + 1, 1, 1));
	/* Isolate QC across both narrows, preserving the caller's FPSR. */
	vector_sat_begin(t);
	static const uint32_t narrow[] = { 0, 0x2E214800, 0x2E212800, 0x0E214800 }; /* UQXTN, SQXTUN, SQXTN */
	uint32_t op = narrow[mode] | size << 22;
	emit(t, op | 2);
	emit(t, op | 1u << 30 | 1u << 5 | 2);
	vector_sat_end(t);
	if (size)
		emit(t, a64_vrev(size, 2, 2));
}

static void vps_pack_pixel(struct tx *t)
{
	/* Split ARGB into R:A and B:G halfwords, then insert five bits per color. */
	emit(t, a64_vec(vps_uzp1, 1, 3, 0, 1));
	emit(t, a64_vec(vps_uzp2, 1, 4, 0, 1));
	emit(t, a64_vrev(1, 5, 4));
	emit(t, vps_imm(vps_shl, 16, 2, 3, 15));
	emit(t, vps_imm(vps_sri, 16, 2, 3, 1));
	emit(t, vps_imm(vps_sri, 16, 2, 5, 6));
	emit(t, vps_imm(vps_sri, 16, 2, 4, 11));
	emit(t, a64_vrev(1, 2, 2));
}

static void vps_unpack(struct tx *t, unsigned xo)
{
	bool pixel = xo == 846 || xo == 974;
	unsigned size = (xo >> 6) & 1;
	if (size)
		emit(t, a64_vrev(1, 1, 1));
	/* SXTL/SXTL2: the low half of a Q register is the guest high half. */
	emit(t, 0x0F00A400u | (xo & 128) << 23 | (8u << size) << 16 | 1u << 5 | 2);
	if (pixel) {
		/* Keep B in place, expand G/R into successive bytes and sign-fill A. */
		emit(t, vps_imm(vps_sshr, 32, 3, 2, 15));
		emit(t, vps_imm(vps_ushr, 32, 4, 2, 10));
		emit(t, vps_imm(vps_ushr, 32, 5, 2, 5));
		emit(t, vps_imm(vps_sli, 32, 2, 5, 8));
		emit(t, vps_imm(vps_sli, 32, 2, 4, 16));
		emit(t, vps_imm(vps_sli, 32, 2, 3, 24));
		emit(t, a64_movi_16b(3, 31));
		emit(t, a64_imm_4s(true, 3, 255, 3));
		emit(t, a64_vec(A64_VAND, 0, 2, 2, 3));
	}
	emit(t, a64_vrev(size + 1, 2, 2));
}

static void vps_shift(struct tx *t, unsigned size, unsigned mode)
{
	unsigned bits = 8u << size;
	if (size) {
		emit(t, a64_vrev(size, 0, 0));
		emit(t, a64_vrev(size, 1, 1));
	}
	/* USHL/SSHL use just the signed low byte of each count. */
	emit(t, a64_movi_16b(3, bits - 1));
	emit(t, a64_vec(A64_VAND, 0, 1, 1, 3));
	if (mode >= 2) {
		emit(t, a64_movi_16b(3, 0));
		emit(t, a64_vec(A64_VSUB, 0, 1, 3, 1));
	}
	emit(t, a64_vec(mode == 3 ? vps_sshl : vps_ushl, size, 2, 0, 1));
	if (!mode) { /* rotate: combine shifts by n and n - bits */
		emit(t, a64_movi_16b(3, bits));
		emit(t, a64_vec(A64_VSUB, 0, 1, 1, 3));
		emit(t, a64_vec(vps_ushl, size, 3, 0, 1));
		emit(t, a64_vec(A64_VORR, 0, 2, 2, 3));
	}
	if (size)
		emit(t, a64_vrev(size, 2, 2));
}

static void vps_whole(struct tx *t, bool left, bool octets)
{
	emit(t, a64_dup(0, 1, 1, false, 15));
	if (octets) {
		/* Build byte indices 0..15. TBL zero-fills both ends on overflow. */
		emit(t, vps_imm(vps_ushr, 8, 1, 1, 3));
		emit(t, a64_movi_16b(3, 15));
		emit(t, a64_vec(A64_VAND, 0, 1, 1, 3));
		mov32(t, 10, 0x03020100);
		emit(t, a64_dup(2, 3, 10, true, 0));
		for (unsigned s = 2; s <= 3; s++) {
			emit(t, a64_movi_16b(4, 1u << s));
			emit(t, a64_vec(A64_VADD, 0, 4, 3, 4));
			emit(t, a64_vec(A64_ZIP1, s, 3, 3, 4));
		}
		emit(t, a64_vec(left ? A64_VADD : A64_VSUB, 0, 3, 3, 1));
		emit(t, a64_vec(vps_tbl, 0, 2, 0, 3));
		return;
	}
	/* Each byte receives the carry from its zero-padded neighbor. */
	emit(t, a64_movi_16b(3, 7));
	emit(t, a64_vec(A64_VAND, 0, 1, 1, 3));
	emit(t, a64_movi_16b(3, 0));
	emit(t, left ? a64_vext(4, 0, 3, 1) : a64_vext(4, 3, 0, 15));
	if (!left)
		emit(t, a64_vec(A64_VSUB, 0, 1, 3, 1));
	emit(t, a64_vec(vps_ushl, 0, 2, 0, 1));
	emit(t, a64_movi_16b(3, 8));
	emit(t, a64_vec(left ? A64_VSUB : A64_VADD, 0, 1, 1, 3));
	emit(t, a64_vec(vps_ushl, 0, 4, 4, 1));
	emit(t, a64_vec(A64_VORR, 0, 2, 2, 4));
}

static bool vector_pack_shift(struct tx *t, uint32_t i, unsigned base, unsigned off)
{
	unsigned d = (i >> 21) & 31, a = (i >> 16) & 31, b = (i >> 11) & 31;
	unsigned xo = i & 2047, size = (xo >> 6) & 3;
	bool unpack = false;
	switch (xo) {
	case 526: case 590: case 654: case 718: case 846: case 974:
		if (a)
			return false;
		unpack = true;
		break;
	case 14: case 78: case 142: case 206: case 270: case 334: case 398: case 462: case 782:
	case 4: case 68: case 132: case 260: case 324: case 388:
	case 516: case 580: case 644: case 772: case 836: case 900:
	case 452: case 708: case 1036: case 1100:
		break;
	default:
		return false;
	}
	if (!unpack)
		emit(t, a64_q_ldst(true, 0, base, off + 16 * a));
	emit(t, a64_q_ldst(true, 1, base, off + 16 * b));
	if (unpack)
		vps_unpack(t, xo);
	else if (xo == 782)
		vps_pack_pixel(t);
	else if ((xo & 63) == 14)
		vps_pack(t, size & 1, xo >> 7);
	else if (size == 3 || xo >= 1024)
		vps_whole(t, xo == 452 || xo == 1036, xo >= 1024);
	else
		vps_shift(t, size, xo >> 8);
	emit(t, a64_q_ldst(false, 2, base, off + 16 * d));
	return true;
}
