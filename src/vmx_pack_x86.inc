/* Classic VMX narrowing, widening and shifts. All stores follow the last
 * source read, including when a narrow shift processes four lanes at a time. */
static void vps_splat(struct tx *t, unsigned d, uint32_t value)
{
	x86_mov_ri(B, T0, value);
	x86_vmovd_from(B, d, T0);
	x86_vpbroadcast(B, X86_VPBROADCASTD, d, d);
}

static void vps_shift_d(struct tx *t, enum x86_shift op, unsigned d, unsigned s, unsigned n)
{
	x86_vex_rr(B, 1, 1, 0, 0x72, op == X86_SHL ? 6 : op == X86_SHR ? 2 : 4, d, s);
	x86_byte(B, n);
}

static void vps_shift_bytes(struct tx *t, bool left, unsigned d, unsigned s, unsigned n)
{
	x86_vex_rr(B, 1, 1, 0, 0x73, left ? 7 : 3, d, s);
	x86_byte(B, n);
}

static void vps_variable_d(struct tx *t, enum x86_shift op, unsigned d, unsigned s, unsigned counts)
{
	/* vpsllvd, vpsrlvd, vpsravd */
	x86_vex_rr(B, 2, 1, 0, op == X86_SHL ? 0x47 : op == X86_SHR ? 0x45 : 0x46, d, s, counts);
}

static void vps_shift_q(struct tx *t, bool left, unsigned x, unsigned count)
{
	x86_vex_rr(B, 1, 1, 0, left ? 0xF3 : 0xD3, x, x, count); /* vpsllq/vpsrlq */
}

static void vps_narrow(struct tx *t, bool word, bool sign, unsigned d, unsigned a, unsigned b)
{
	/* vpackssdw/wb or vpackusdw/wb */
	unsigned op = sign ? (word ? 0x6B : 0x63) : (word ? 0x2B : 0x67);
	x86_vex_rr(B, word && !sign ? 2 : 1, 1, 0, op, d, a, b);
}

static void vps_widen(struct tx *t, bool word, bool sign, unsigned d, unsigned s)
{
	/* vpmov[s/z]xwd or vpmov[s/z]xbw */
	x86_vex_rr(B, 2, 1, 0, (sign ? 0x20 : 0x30) + (word ? 3 : 0), d, 0, s);
}

static void vps_pack(struct tx *t, unsigned xo)
{
	bool word = xo & 64;
	unsigned mode = xo >> 7;
	vector_reverse(t, X0, word ? K_REV32 : K_REV16);
	vector_reverse(t, X1, word ? K_REV32 : K_REV16);
	if (mode < 2) {
		/* PACKUS takes signed inputs. Mask modulo operands or clamp unsigned
		 * operands first, retaining the originals for the SAT comparison. */
		vps_splat(t, X4, word ? 0xFFFF : 0x00FF00FF);
		for (unsigned k = 0; k < 2; k++) {
			if (mode)
				x86_vex_rr(B, 2, 1, 0, word ? 0x3B : 0x3A, X2 + k, X0 + k, X4); /* vpminud/uw */
			else
				x86_vpi(B, X86_VPAND, X2 + k, X0 + k, X4);
		}
		vps_narrow(t, word, false, X2, X2, X3);
	} else {
		vps_narrow(t, word, mode == 3, X2, X0, X1);
	}
	if (mode) {
		vps_shift_bytes(t, false, X4, X2, 8);
		vps_widen(t, word, mode == 3, X3, X2);
		vps_widen(t, word, mode == 3, X4, X4);
		x86_vpi(B, X86_VPXOR, X3, X3, X0);
		x86_vpi(B, X86_VPXOR, X4, X4, X1);
		x86_vpi(B, X86_VPOR, X3, X3, X4);
		vector_sat(t, X3);
	}
	if (word)
		vector_reverse(t, X2, K_REV16);
	x86_vmovapd(B, X0, X2);
}

static void vps_pack_pixel(struct tx *t)
{
	/* ARGB -> A1R5G5B5. The low alpha bit and red share a shift. */
	vps_splat(t, X4, 0xFC00);
	vps_splat(t, X5, 0x03E0);
	for (unsigned x = X0; x <= X1; x++) {
		vector_reverse(t, x, K_REV32);
		vps_shift_d(t, X86_SHR, X2, x, 9);
		vps_shift_d(t, X86_SHR, X3, x, 6);
		x86_vpi(B, X86_VPAND, X2, X2, X4);
		x86_vpi(B, X86_VPAND, X3, X3, X5);
		vps_shift_d(t, X86_SHL, x, x, 24);
		vps_shift_d(t, X86_SHR, x, x, 27);
		x86_vpi(B, X86_VPOR, x, x, X2);
		x86_vpi(B, X86_VPOR, x, x, X3);
	}
	vps_narrow(t, true, false, X0, X0, X1);
	vector_reverse(t, X0, K_REV16);
}

static void vps_unpack(struct tx *t, unsigned xo)
{
	bool word = xo & 64;
	if (xo & 128)
		vps_shift_bytes(t, false, X0, X0, 8);
	if (word)
		vector_reverse(t, X0, K_REV16);
	vps_widen(t, word, true, X0, X0);
	if (xo & 256) { /* Pixel: retain sign-extended alpha, zero-extend RGB. */
		vps_shift_d(t, X86_SHL, X1, X0, 3);
		vps_shift_d(t, X86_SHL, X2, X0, 6);
		vps_splat(t, X3, 0xFF00001F);
		vps_splat(t, X4, 0x00001F00);
		vps_splat(t, X5, 0x001F0000);
		x86_vpi(B, X86_VPAND, X0, X0, X3);
		x86_vpi(B, X86_VPAND, X1, X1, X4);
		x86_vpi(B, X86_VPAND, X2, X2, X5);
		x86_vpi(B, X86_VPOR, X0, X0, X1);
		x86_vpi(B, X86_VPOR, X0, X0, X2);
	}
	vector_reverse(t, X0, word ? K_REV32 : K_REV16);
}

/* AVX2 has per-lane variable shifts for dwords. Expand four elements per
 * load, sign-extending only the data for arithmetic right shifts. */
static void vps_load_four(struct tx *t, unsigned d, unsigned r, unsigned off, unsigned size, bool sign)
{
	struct x86_mem m = x86_m(R_CPU, vr(r).disp + (int32_t)off);
	if (size == 4) {
		x86_vmovdqu(B, false, d, m);
		vector_reverse(t, d, K_REV32);
	} else if (size == 2) {
		x86_vex_rm(B, 1, 2, 0, 0x7E, d, 0, m, 0); /* vmovq */
		vector_reverse(t, d, K_REV16);
		vps_widen(t, true, sign, d, d);
	} else {
		x86_vex_rm(B, 2, 1, 0, sign ? 0x21 : 0x31, d, 0, m, 0); /* vpmov[s/z]xbd */
	}
}

static void vps_lanes(struct tx *t, unsigned a, unsigned b, unsigned xo)
{
	unsigned size = 1u << ((xo >> 6) & 3), bits = 8 * size, mode = xo >> 8;
	bool arithmetic = mode == 3;
	if (mode)
		vps_splat(t, X5, bits - 1);
	for (unsigned k = 0; k < 4 / size; k++) {
		unsigned x = X0 + k, off = 4 * size * k;
		vps_load_four(t, x, a, off, size, arithmetic);
		vps_load_four(t, X4, b, off, size, false);
		if (!mode)
			vps_splat(t, X5, bits - 1);
		x86_vpi(B, X86_VPAND, X4, X4, X5);
		if (!mode) {
			vps_splat(t, X5, bits);
			x86_vpi(B, X86_VPSUBD, X5, X5, X4);
			vps_variable_d(t, X86_SHR, X5, x, X5);
		}
		vps_variable_d(t, mode < 2 ? X86_SHL : arithmetic ? X86_SAR : X86_SHR, x, x, X4);
		if (!mode)
			x86_vpi(B, X86_VPOR, x, x, X5);
	}
	if (size < 4) {
		if (mode < 2) {
			vps_splat(t, X5, (1u << bits) - 1);
			for (unsigned k = 0; k < 4 / size; k++)
				x86_vpi(B, X86_VPAND, X0 + k, X0 + k, X5);
		}
		vps_narrow(t, true, arithmetic, X0, X0, X1);
		if (size == 1) {
			vps_narrow(t, true, arithmetic, X2, X2, X3);
			vps_narrow(t, false, arithmetic, X0, X0, X2);
		}
	}
	if (size > 1)
		vector_reverse(t, X0, size == 2 ? K_REV16 : K_REV32);
}

static void vps_whole(struct tx *t, unsigned b, unsigned xo)
{
	bool left = xo == 452 || xo == 1036;
	x86_load(B, 1, false, T0, x86_m(R_CPU, vr(b).disp + 15));
	if (xo >= 1024) {
		/* Shuffle indices i-n underflow to negative bytes. Bias i+n by
		 * 112 so overflow past 15 also sets PSHUFB's zeroing bit. */
		x86_shift_ri(B, X86_SHR, 0, T0, 3);
		x86_alu_ri(B, X86_AND, 0, T0, 15);
		if (left)
			x86_alu_ri(B, X86_ADD, 0, T0, 112);
		x86_vmovd_from(B, X1, T0);
		x86_vpbroadcast(B, X86_VPBROADCASTB, X1, X1);
		vps_splat(t, X2, 0x01010101);
		x86_vpd_m(B, X86_VXORPD, X2, X2, x86_rip(t->j->code + K_REV16));
		x86_vpi(B, left ? X86_VPADDB : X86_VPSUBB, X2, X2, X1);
		x86_vpshufb(B, X0, X0, X2);
	} else {
		/* Reverse the vector, shift both qwords by n and carry across
		 * their boundary with the opposite shift by 64-n (64 yields 0). */
		x86_alu_ri(B, X86_AND, 0, T0, 7);
		x86_mov_ri(B, T1, 64);
		x86_alu_rr(B, X86_SUB, 0, T1, T0);
		x86_vmovd_from(B, X1, T0);
		x86_vmovd_from(B, X2, T1);
		vps_splat(t, X3, 0x0C0C0C0C);
		x86_vpd_m(B, X86_VXORPD, X3, X3, x86_rip(t->j->code + K_REV32));
		x86_vpshufb(B, X0, X0, X3);
		vps_shift_bytes(t, left, X4, X0, 8);
		vps_shift_q(t, left, X0, X1);
		vps_shift_q(t, !left, X4, X2);
		x86_vpi(B, X86_VPOR, X0, X0, X4);
		x86_vpshufb(B, X0, X0, X3);
	}
}

static bool vector_pack_shift(struct tx *t, uint32_t i)
{
	unsigned d = (i >> 21) & 31, a = (i >> 16) & 31, b = (i >> 11) & 31, xo = i & 2047;
	if (i >> 26 != 4)
		return false;
	switch (xo) {
	case 14: case 78: case 142: case 206: case 270: case 334: case 398: case 462:
	case 782:
		x86_vmovdqu(B, false, X0, vr(a));
		x86_vmovdqu(B, false, X1, vr(b));
		if (xo == 782)
			vps_pack_pixel(t);
		else
			vps_pack(t, xo);
		break;
	case 526: case 590: case 654: case 718: case 846: case 974:
		if (a)
			return false;
		x86_vmovdqu(B, false, X0, vr(b));
		vps_unpack(t, xo);
		break;
	case 4: case 68: case 132: case 260: case 324: case 388:
	case 516: case 580: case 644: case 772: case 836: case 900:
		vps_lanes(t, a, b, xo);
		break;
	case 452: case 708: case 1036: case 1100:
		x86_vmovdqu(B, false, X0, vr(a));
		vps_whole(t, b, xo);
		break;
	default:
		return false;
	}
	x86_vmovdqu(B, true, X0, vr(d));
	return true;
}
