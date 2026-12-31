/* PowerPC 7400 memory operations, context state and JIT equivalence. */
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "../src/jit_int.h"
#include "../src/vmx.h"
#include "ppcasm.h"
#include "test.h"

#define CODE 0x10000u
#define DATA 0x30000u
#define VX(d, a, b, op) (4u << 26 | (d) << 21 | (a) << 16 | (b) << 11 | (op))
/* End the translated block here. An sc can be inlined, leaving a block
 * longer than the test budget, which would just run the interpreter. */
#define END 0x0FE00000u /* twi 31,r0,0 */

#ifdef JIT_HOST
/* A correct result alone wouldn't catch a valid opcode silently falling
 * back to the interpreter. Check in-block callouts and side exits. */
static bool (*saved_step)(struct ppc_cpu *, uint32_t, uint32_t);
static bool check_step(struct ppc_cpu *c, uint32_t insn, uint32_t pc)
{
	CHECK(insn >> 26 != 4);
	if (insn >> 26 == 31) {
		switch (insn >> 1 & 1023) {
		case 6: case 38: case 7: case 39: case 71: case 103: case 359:
		case 135: case 167: case 199: case 231: case 487: case 342: case 374: case 822:
			CHECK(false);
		}
	}
	return saved_step(c, insn, pc);
}
#endif

static void test_memory(struct mem *m, struct jit *jit)
{
	struct ppc_cpu c;
	ppc_init(&c, m);
	c.altivec = true;
	c.jit = jit;
	c.gpr[0] = 0x12345678;
	uint32_t base = DATA + MEM_PAGE_SIZE - 16;
	uint8_t *v = c.vmx.vr[31];
	for (unsigned k = 0; k < 16; k++)
		mem_w8(m, base + k, 0xA0 + k);
	for (unsigned off = 0; off < 16; off++) {
		c.gpr[4] = base + off;
		CHECK(ppc_step(&c, enc_x(31, 31, 0, 4, 6, 0), CODE));
		for (unsigned k = 0; k < 16; k++)
			CHECK_EQ(v[k], off + k);
		CHECK(ppc_step(&c, enc_x(31, 31, 0, 4, 38, 0), CODE));
		for (unsigned k = 0; k < 16; k++)
			CHECK_EQ(v[k], 16 - off + k);
		static const unsigned load[] = { 7, 39, 71, 103, 359 };
		for (unsigned t = 0; t < 5; t++) {
			unsigned n = t < 3 ? 1u << t : 16, at = off & ~(n - 1);
			memset(v, 0, 16);
			CHECK(ppc_step(&c, enc_x(31, 31, 0, 4, load[t], 0), CODE));
			CHECK(!memcmp(v + at, mem_ptr(m, base + at), n));
			memset(mem_ptr(m, DATA), 0, 16);
			mem_watch(m, DATA, 16);
			c.gpr[3] = DATA - base;
			CHECK(ppc_step(&c, enc_x(31, 31, 3, 4, load[t] + 128, 0), CODE));
			CHECK(!mem_watched(m, DATA));
			for (unsigned k = 0; k < 16; k++)
				CHECK_EQ(mem_r8(m, DATA + k), k >= at && k < at + n ? 0xA0 + k : 0);
		}
	}
	/* An unaligned load from two aligned vectors, including a destination
	 * that aliases a source. The second vector sits in the next 16 bytes. */
	for (unsigned k = 0; k < 32; k++)
		mem_w8(m, DATA + k, k);
	const uint32_t ops[] = {
		enc_x(31, 1, 0, 4, 103, 0), enc_x(31, 2, 5, 4, 359, 0), enc_x(31, 3, 0, 4, 6, 0),
		VX(1, 1, 2, 3 << 6 | 43), enc_x(31, 1, 0, 6, 231, 0), MTSPR(256, 4), MFSPR(7, 256),
		0x7C242AAC, 0x7C242AEC, 0x7E442AAC, 0x7E642AEC, 0x7C40066C, 0x7E00066C, END,
	};
	mem_invalidate(m, CODE, sizeof ops);
	for (unsigned k = 0; k < sizeof ops / 4; k++)
		mem_w32(m, CODE + k * 4, ops[k]);
	c.gpr[4] = DATA + 13;
	c.gpr[5] = 16;
	c.gpr[6] = DATA + 47;
	c.pc = CODE;
#ifdef JIT_HOST
	unsigned long slow = jit ? jit->exits[EXIT_INTERP] : 0;
#endif
	CHECK_EQ(ppc_run(&c, 100), PPC_EXIT_TRAP);
#ifdef JIT_HOST
	if (jit)
		CHECK_EQ(jit->exits[EXIT_INTERP], slow);
#endif
	CHECK_EQ(c.icount, sizeof ops / 4 - 1);
	CHECK_EQ(c.gpr[7], c.gpr[4]);
	CHECK(!memcmp(mem_ptr(m, DATA + 32), mem_ptr(m, DATA + 13), 16));
	mem_watch(m, DATA, 64);
	c.pc = CODE + 16;
	CHECK_EQ(ppc_run(&c, 100), PPC_EXIT_TRAP);
	CHECK(!mem_watched(m, DATA));
	c.pc = CODE;
	c.gpr[4] = DATA + MEM_PAGE_SIZE + 9;
	uint64_t before = c.icount;
	CHECK_EQ(ppc_run(&c, 100), PPC_EXIT_DSI);
	CHECK_EQ(c.fault_addr, DATA + MEM_PAGE_SIZE);
	CHECK(!c.fault_write && c.pc == CODE && c.icount == before);
	c.gpr[6] = DATA + 2 * MEM_PAGE_SIZE;
	c.pc = CODE + 16;
	CHECK_EQ(ppc_run(&c, 100), PPC_EXIT_DSI);
	CHECK(c.fault_write && c.pc == CODE + 16 && c.icount == before);
	CHECK_EQ(c.fault_addr, c.gpr[6]);
	CHECK_EQ(c.exit_insn, ops[4]);
	struct vmx_saved saved;
	c.vmx.vscr = 0x10001;
	vmx_save(&saved, &c);
	memset(&c.vmx, 0, sizeof c.vmx);
	c.vrsave = 0;
	vmx_load(&c, &saved);
	CHECK_EQ(c.vrsave, DATA + 13);
	CHECK_EQ(c.vmx.vscr, 0x10001);
	CHECK(!memcmp(c.vmx.vr[1], mem_ptr(m, DATA + 13), 16));
}

static uint32_t random_word(uint32_t *seed)
{
	*seed = *seed * 1664525u + 1013904223u;
	return *seed;
}

static void test_element_blocks(struct mem *m, struct jit *jit)
{
	static const unsigned ops[] = { 6, 38, 7, 39, 71, 103, 359, 135, 167, 199, 231, 487 };
	for (unsigned k = 0; k < sizeof ops / sizeof ops[0]; k++) {
		uint32_t pc = CODE + 8 * k;
		mem_invalidate(m, pc, 8);
		mem_w32(m, pc, enc_x(31, 29, 3, 4, ops[k], 0));
		mem_w32(m, pc + 4, END);
		for (unsigned j = 0; j < 18; j++) {
			struct ppc_cpu ref;
			ppc_init(&ref, m);
			ref.altivec = true;
			ref.pc = pc;
			ref.gpr[3] = DATA + MEM_PAGE_SIZE - 16;
			ref.gpr[4] = j;
			uint8_t *data = mem_ptr(m, ref.gpr[3]), before[16], after[16];
			for (unsigned n = 0; n < 16; n++) {
				data[n] = before[n] = (uint8_t)(0x40 + n);
				ref.vmx.vr[29][n] = (uint8_t)(0xe0 + n);
			}
			struct ppc_cpu actual = ref;
			actual.jit = jit;
			enum ppc_exit x = ppc_interp(&ref, 8);
			memcpy(after, data, 16);
			memcpy(data, before, 16);
#ifdef JIT_HOST
			unsigned long traps = jit->exits[EXIT_TRAP];
			unsigned long slow = jit->exits[EXIT_INTERP];
#endif
			CHECK_EQ(ppc_run(&actual, 8), x);
#ifdef JIT_HOST
			if (x == PPC_EXIT_TRAP) {
				CHECK_EQ(jit->exits[EXIT_TRAP], traps + 1);
				CHECK_EQ(jit->exits[EXIT_INTERP], slow);
			}
#endif
			CHECK_EQ(ref.pc, actual.pc);
			CHECK_EQ(ref.fault_addr, actual.fault_addr);
			CHECK_EQ(ref.fault_write, actual.fault_write);
			CHECK(!memcmp(&ref.vmx, &actual.vmx, sizeof ref.vmx));
			CHECK(!memcmp(after, data, 16));
		}
	}
}

/* Try every extended opcode, including the reserved ones, with aliases and
 * with zero fields for instructions that require them. The JIT must stop at
 * exactly the same instruction, including across interpreter callouts. */
static void test_translation(struct mem *m, struct jit *jit)
{
	struct ppc_cpu ref, actual;
	bool seen[2048] = { false };
	unsigned forms = 0;
	uint32_t seed = 0x7400;
	for (unsigned pass = 0; pass < 4; pass++) {
		for (unsigned op = 0; op < 2048; op++) {
			ppc_init(&ref, m);
			ref.altivec = true;
			ref.pc = CODE + (pass * 2048 + op) * 12;
			ref.cr = 0x12345678;
			ref.vmx.vscr = (pass & 1) << 16;
			for (unsigned k = 0; k < sizeof ref.vmx.vr; k++) {
				ref.vmx.vr[k / 16][k % 16] = random_word(&seed) >> 24;
			}
			unsigned a = pass < 2 ? 0 : pass == 2 ? 3 : 31;
			unsigned b = pass & 1 ? 0 : 17, d = pass == 1 ? 7 : pass == 2 ? b : a;
			uint32_t i = VX(d, a, b, op);
			mem_w32(m, ref.pc, i);
			mem_w32(m, ref.pc + 4, 0x7C600026); /* mfcr r3 */
			mem_w32(m, ref.pc + 8, END);
			actual = ref;
			actual.jit = jit;
#ifdef JIT_HOST
			unsigned long traps = jit->exits[EXIT_TRAP];
			unsigned long slow = jit->exits[EXIT_INTERP];
#endif
			enum ppc_exit x = ppc_interp(&ref, 32), y = ppc_run(&actual, 32);
			if (x == PPC_EXIT_TRAP) {
				/* VA has a fourth operand, VXR a separate record bit. */
				unsigned v = op & 63;
				unsigned key = v >= 32 && v <= 47 ? v : v == 6 ? op & 1023 : op;
				if (!seen[key]) {
					seen[key] = true;
					forms++;
				}
			}
#ifdef JIT_HOST
			if (x == PPC_EXIT_TRAP) {
				CHECK_EQ(jit->exits[EXIT_TRAP], traps + 1);
				CHECK_EQ(jit->exits[EXIT_INTERP], slow);
			}
#endif
			if (x != y || ref.pc != actual.pc || ref.icount != actual.icount || ref.tb != actual.tb ||
			    ref.exit_insn != actual.exit_insn || ref.cr != actual.cr || ref.gpr[3] != actual.gpr[3] ||
			    memcmp(&ref.vmx, &actual.vmx, sizeof ref.vmx)) {
				fprintf(stderr, "VMX mismatch at %08x: %s/%s\n", i, ppc_exit_name(x), ppc_exit_name(y));
				CHECK(false);
				return;
			}
		}
	}
	CHECK_EQ(forms, 144); /* plus 12 indexed operations and six data stream hints */
	/* The cached vaddubm must not survive a switch to the G3. */
	actual.altivec = false;
	actual.pc = CODE;
	CHECK_EQ(ppc_run(&actual, 32), PPC_EXIT_UNIMPL);
	actual.altivec = true;
	CHECK_EQ(ppc_run(&actual, 32), PPC_EXIT_TRAP);
}

/* Exercise narrowing, carry and saturation boundaries with ordinary and
 * aliased operands. Include comparisons producing all, none and mixed CR6. */
static void test_integer_blocks(struct mem *m, struct jit *jit)
{
	static const unsigned ops[] = {
		0x180, 0x580, 0x200, 0x240, 0x280, 0x300, 0x340, 0x380,
		0x600, 0x640, 0x680, 0x700, 0x740, 0x780,
		0x406, 0x446, 0x486, 0x606, 0x646, 0x686, 0x706, 0x746, 0x786,
		0x402, 0x442, 0x482, 0x502, 0x542, 0x582,
		0x008, 0x048, 0x108, 0x148, 0x208, 0x248, 0x308, 0x348,
		0x608, 0x648, 0x688, 0x708, 0x788,
		0xe0, 0xe1, 0xe2, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9,
		14, 78, 142, 206, 270, 334, 398, 462, 782, 526, 590, 654, 718, 846, 974,
		4, 68, 132, 260, 324, 388, 516, 580, 644, 772, 836, 900, 452, 708, 1036, 1100,
	};
	static const uint32_t edge[] = { 0, 1, 0x7fffffff, 0x80000000, 0xffffffff, 0x80008000,
		0x7fff7fff, 0x80808080, 0x7f7f7f7f, 0xff00ffff, 0x01010101, 0x5555aaaa };
	uint32_t seed = 0xcafef00d;
	mem_invalidate(m, CODE, 0x18000);
	for (unsigned k = 0; k < sizeof ops / sizeof ops[0]; k++) {
		unsigned xo = ops[k], a = xo >= 526 && xo != 782 && (xo & 63) == 14 ? 0 : 1;
		for (unsigned d = 1; d <= 4; d++) {
			uint32_t pc = CODE + 8 * (4 * k + d - 1);
			mem_w32(m, pc, VX(d, a, 2, xo));
			mem_w32(m, pc + 4, END);
			for (unsigned trial = 0; trial < 96; trial++) {
				struct ppc_cpu ref;
				ppc_init(&ref, m);
				ref.altivec = true;
				ref.pc = pc;
				ref.cr = random_word(&seed);
				ref.vmx.vscr = (trial & 1) | ((trial & 2) << 15);
				for (unsigned v = 1; v <= 3; v++) {
					for (unsigned j = 0; j < 4; j++) {
						uint32_t x = random_word(&seed);
						if (trial < 12)
							x = edge[trial];
						else if (trial < 64)
							x = edge[(x >> 8) % 12];
						put_be32(ref.vmx.vr[v] + 4 * j, x);
					}
				}
				struct ppc_cpu actual = ref;
				actual.jit = jit;
				if (ppc_interp(&ref, 4) != PPC_EXIT_TRAP || ppc_run(&actual, 4) != PPC_EXIT_TRAP ||
				    ref.cr != actual.cr || memcmp(&ref.vmx, &actual.vmx, sizeof ref.vmx)) {
					fprintf(stderr, "VMX integer mismatch: insn %08x trial %u, VSCR %x/%x, CR %x/%x\n",
						mem_r32(m, pc), trial, ref.vmx.vscr, actual.vmx.vscr, ref.cr, actual.cr);
					CHECK(false);
					return;
				}
			}
		}
	}
}

/* Mixed scalar/vector blocks: fused arithmetic, unordered lanes, signed
 * zeros, operand aliases, and a change of NJ while the same block is hot. */
static void test_float_blocks(struct mem *m, struct jit *jit)
{
	const uint32_t ops[] = {
		FADD(4, 1, 2), VX(4, 1, 2, 3 << 6 | 46), VX(5, 1, 2, 3 << 6 | 47),
		VX(6, 1, 2, 10), VX(7, 1, 2, 74), VX(8, 1, 2, 198), VX(9, 1, 2, 454), VX(10, 1, 2, 710),
		VX(0, 0, 31, 1604), /* mtvscr */
		VX(1, 1, 2, 3 << 6 | 46), VX(2, 1, 2, 3 << 6 | 47), VX(3, 1, 2, 3 << 6 | 46),
		FMUL(5, 4, 2), END,
	};
	static const uint32_t values[] = {
		0, 0x80000000, 0x3f800000, 0xbf800000, 0x3f800001, 0x3f7ffffe, 0x40000000,
		0x7f800000, 0xff800000, 0x7f800123, 0xffc00987, 1, 0x807fffff, 0x00800000, 0x7f7fffff,
	};
	mem_invalidate(m, CODE, sizeof ops);
	for (unsigned k = 0; k < sizeof ops / 4; k++)
		mem_w32(m, CODE + k * 4, ops[k]);
	unsigned n = sizeof values / sizeof values[0];
	for (unsigned j = 0; j < n * n * n; j++) {
		struct ppc_cpu ref;
		ppc_init(&ref, m);
		ref.pc = CODE;
		ref.altivec = true;
		ref.fpr[1] = 0x3ff0000000000000ull;
		ref.fpr[2] = 0x3fa23456789abcdeull;
		ref.vmx.vscr = (j & 1) << 16;
		put_be32(ref.vmx.vr[31] + 12, ref.vmx.vscr ^ 0x10001);
		for (unsigned k = 0; k < 4; k++) {
			put_be32(ref.vmx.vr[1] + 4 * k, values[(j + k) % n]);
			put_be32(ref.vmx.vr[2] + 4 * k, values[(j / n + k) % n]);
			put_be32(ref.vmx.vr[3] + 4 * k, values[(j / n / n + k) % n]);
		}
		struct ppc_cpu actual = ref;
		actual.jit = jit;
		CHECK_EQ(ppc_interp(&ref, 32), PPC_EXIT_TRAP);
		CHECK_EQ(ppc_run(&actual, 32), PPC_EXIT_TRAP);
		if (ref.fpscr != actual.fpscr || memcmp(ref.fpr, actual.fpr, sizeof ref.fpr) ||
		    memcmp(&ref.vmx, &actual.vmx, sizeof ref.vmx)) {
			fprintf(stderr, "VMX floating-point mismatch for case %u\n", j);
			CHECK(false);
			return;
		}
	}
}

/* Reuse VRs in long runs, with more live values than host cache slots.
 * Alternate Java and NJ at the same addresses and mix in scalar FP,
 * watched stores, integer vectors and changes to the vector status word. */
static void test_cache(struct mem *m, struct jit *jit)
{
	uint32_t seed = 7400;
	for (unsigned block = 0; block < 32; block++) {
		uint32_t pc = CODE + block * 512;
		mem_invalidate(m, pc, 512);
		for (unsigned k = 0; k < 127; k++) {
			unsigned a = random_word(&seed) >> 27, b = random_word(&seed) >> 27;
			unsigned d = random_word(&seed) >> 27, c = random_word(&seed) >> 27;
			if (k % 3)
				a = k % 5;
			if (k % 4 == 0)
				d = b;
			uint32_t insn = VX(d, a, b, (c << 6) | (46 + (k & 1)));
			switch (k) {
			case 0: case 92: insn = FADD(3, 1, 2); break;
			case 18: insn = VX(2, 3, 1, 0x780); break;
			case 42: insn = VX(0, 0, 30, 1604); break;
			case 63: insn = VX(29, 0, 0, 1540); break;
			case 64: insn = enc_x(31, 29, 0, 4, 231, 0); break;
			case 65: insn = enc_x(31, 1, 0, 4, 103, 0); break;
			case 100: insn = VX(0, 0, 31, 1604); break;
			default: break;
			}
			mem_w32(m, pc + 4 * k, insn);
		}
		mem_w32(m, pc + 127 * 4, END);
		for (unsigned pass = 0; pass < 4; pass++) {
			struct ppc_cpu ref;
			ppc_init(&ref, m);
			ref.altivec = true;
			ref.pc = pc;
			ref.gpr[4] = DATA;
			ref.vmx.vscr = (pass & 1) << 16;
			for (unsigned r = 0; r < 32; r++)
				for (unsigned k = 0; k < 16; k += 4)
					put_be32(ref.vmx.vr[r] + k, random_word(&seed));
			struct ppc_cpu actual = ref;
			actual.jit = jit;
			CHECK_EQ(ppc_interp(&ref, 150), PPC_EXIT_TRAP);
			uint8_t stored[16];
			memcpy(stored, mem_ptr(m, DATA), sizeof stored);
			memset(mem_ptr(m, DATA), 0xAA, 16);
			if (pass >= 2)
				mem_watch(m, DATA, 16);
			CHECK_EQ(ppc_run(&actual, 150), PPC_EXIT_TRAP);
			CHECK_EQ(actual.icount, 127);
			CHECK_EQ(actual.fpscr, ref.fpscr);
			CHECK(!memcmp(&actual.vmx, &ref.vmx, sizeof ref.vmx));
			CHECK(!memcmp(mem_ptr(m, DATA), stored, sizeof stored));
		}
	}
}

static void test_fp_lanes(struct mem *m, struct jit *jit)
{
	static const uint32_t edge[] = {
		0, 0x80000000, 1, 0x80000001, 0x007fffff, 0x807fffff, 0x00800000, 0x80800000,
		0x7f800000, 0xff800000, 0x7f7fffff, 0xff7fffff, 0x7fc12345, 0xff800123,
		0x3f800000, 0x3f7fffff, 0x3f800001, 0xbf800000, 0x3f400000, 0x3fc00000,
		0x3f000000, 0xbf000000, 0x4f000000, 0x4f800000, 0xcf000000, 0xc3160000, 0x43000000
	};
	static const unsigned ops[] = { 266, 330, 394, 458, 522, 586, 650, 714, 778, 842, 906, 970,
		1034, 1098, 198, 454, 710, 966, 1222, 1478, 1734, 1990 };
	uint32_t seed = 0x70804000, pc = CODE;
	mem_invalidate(m, CODE, 0x18000);
	for (unsigned k = 0; k < sizeof ops / sizeof ops[0]; k++) {
		unsigned op = ops[k];
		for (unsigned n = 0; n < (k >= 8 && k < 12 ? 32u : 1u); n++) {
			unsigned a = k < 12 ? n : 1;
			uint32_t i = VX(2, a, 2, op); /* overwrite the input */
			mem_w32(m, pc, i);
			mem_w32(m, pc + 4, END);
			for (unsigned j = 0; j < 256; j++) {
				struct ppc_cpu ref;
				ppc_init(&ref, m);
				ref.pc = pc;
				ref.altivec = true;
				ref.vmx.vscr = ((j & 1) << 16) | ((j >> 1) & 1);
				ref.cr = random_word(&seed);
				for (unsigned lane = 0; lane < 4; lane++) {
					unsigned count = sizeof edge / sizeof edge[0];
					uint32_t x = j < 64 ? edge[(j + lane) % count] : random_word(&seed);
					uint32_t y = j < 64 ? edge[(j / 2 + lane) % count] : random_word(&seed);
					put_be32(ref.vmx.vr[1] + lane * 4, x);
					put_be32(ref.vmx.vr[2] + lane * 4, y);
				}
				struct ppc_cpu actual = ref;
				actual.jit = jit;
				if (ppc_interp(&ref, 8) != PPC_EXIT_TRAP || ppc_run(&actual, 8) != PPC_EXIT_TRAP ||
				    ref.cr != actual.cr || memcmp(&ref.vmx, &actual.vmx, sizeof ref.vmx)) {
					fprintf(stderr, "VMX FP mismatch: insn %08x trial %u VSCR %x/%x CR %x/%x\n",
						i, j, ref.vmx.vscr, actual.vmx.vscr, ref.cr, actual.cr);
					for (unsigned l = 0; l < 16; l += 4)
						fprintf(stderr, "lane %u: %08x/%08x\n", l/4, be32(ref.vmx.vr[2] + l),
							be32(actual.vmx.vr[2] + l));
					CHECK(false);
					return;
				}
			}
			pc += 8;
		}
	}
}

/* Compare the estimates with an independent double-precision reference,
 * including tiny outputs, powers of two and both sides of each reduction. */
static void test_estimates(void)
{
	struct ppc_cpu c = { 0 };
	uint32_t seed = 7400;
	for (unsigned k = 0; k < 16384; k++) {
		float x = (float)(-150.0 + 278.0 * k / 16384);
		uint32_t bits;
		memcpy(&bits, &x, 4);
		put_be32(c.vmx.vr[1], bits);
		uint32_t y = (random_word(&seed) % 0x7f7fffff) + 1;
		put_be32(c.vmx.vr[2], y);
		CHECK(vmx_fp(&c, VX(3, 0, 1, 394)));
		CHECK(vmx_fp(&c, VX(4, 0, 2, 458)));
		float f;
		memcpy(&f, &y, 4);
		float expected[] = { (float)exp2((double)x), (float)log2((double)f) };
		for (unsigned n = 0; n < 2; n++) {
			memcpy(&bits, &expected[n], 4);
			uint32_t got = be32(c.vmx.vr[3 + n]);
			if (got > bits ? got - bits > 1 : bits - got > 1) {
				fprintf(stderr, "VMX estimate %u: %08x instead of %08x\n", n, got, bits);
				CHECK(false);
				return;
			}
		}
	}
}

void test_vmx(void)
{
	test_estimates();
	struct mem mem;
	if (mem_init(&mem)) {
		CHECK(false);
		return;
	}
	mem_map(&mem, CODE, 0x18000, MEM_RWX);
	mem_map(&mem, DATA, MEM_PAGE_SIZE, MEM_RW);
	mem_map(&mem, DATA + 2 * MEM_PAGE_SIZE, MEM_PAGE_SIZE, MEM_R);
	test_memory(&mem, NULL);
	setenv("BLUE_JIT_HOT", "0", 1);
	struct jit *jit = jit_create(&mem);
	unsetenv("BLUE_JIT_HOT");
	if (jit) {
#ifdef JIT_HOST
		saved_step = jit->st.step;
		jit->st.step = check_step;
#endif
		test_memory(&mem, jit);
		test_element_blocks(&mem, jit);
		mem_invalidate(&mem, CODE, 0x18000);
		test_translation(&mem, jit);
		test_integer_blocks(&mem, jit);
		test_float_blocks(&mem, jit);
		test_cache(&mem, jit);
		test_fp_lanes(&mem, jit);
		jit_free(jit);
	}
	mem_free(&mem);
}
