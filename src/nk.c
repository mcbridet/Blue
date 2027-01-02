#include "nk.h"

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "audio.h"
#include "burgundy.h"
#include "be.h"
#include "bootinfo.h"
#include "clip.h"
#include "cuda.h"
#include "dbdma.h"
#include "disk.h"
#include "display.h"
#include "drives.h"
#include "gltest.h"
#include "gpu.h"
#include "hfsread.h"
#include "imagewriter.h"
#include "install.h"
#include "jit.h"
#include "keyboard.h"
#include "macio.h"
#include "mic.h"
#include "mmio.h"
#include "modem.h"
#include "modemnet.h"
#include "mouse.h"
#include "mp.h"
#include "ndrv.h"
#include "net.h"
#include "nvram.h"
#include "ofnvram.h"
#include "ohci.h"
#include "oldworld.h"
#include "pci.h"
#include "perf.h"
#include "physmap.h"
#include "ppc_fp.h"
#include "printdialog.h"
#include "printer.h"
#include "priv.h"
#include "putaway.h"
#include "rsrc.h"
#include "opengl.h"
#include "isp.h"
#include "launcher.h"
#include "machinecfg.h"
#include "pad.h"
#include "pippin.h"
#include "rave.h"
#include "rtas.h"
#include "say.h"
#include "scc.h"
#include "seamless.h"
#include "serial.h"
#include "settings.h"
#include "share.h"
#include "startup.h"
#include "tools.h"
#include "usbhost.h"
#include "usbmouse.h"
#include "usbremote.h"
#include "usbmsd.h"
#include "via.h"
#include "video.h"
#include "vmx.h"
#include "wheel.h"

/* Mac OS low-memory globals */
#define LOWMEM_VIA 0x01D4u

/* ConfigInfo field offsets */
enum {
	CI_MAC68K_ROM_OFFSET = 0x034,
	CI_MAC68K_ROM_SIZE = 0x038,
	CI_EMULATOR_CODE_OFFSET = 0x054,
	CI_EMULATOR_CODE_SIZE = 0x058,
	CI_OPCODE_TABLE_OFFSET = 0x05C,
	CI_OPCODE_TABLE_SIZE = 0x060,
	CI_BOOTSTRAP_VERSION = 0x064,
	CI_BOOT_VERSION_OFFSET = 0x074,
	CI_ECB_OFFSET = 0x078,
	CI_IPL_VALUE_OFFSET = 0x07C,
	CI_EMULATOR_ENTRY_OFFSET = 0x080,
	CI_KERNEL_TRAP_TABLE_OFFSET = 0x084,
	CI_TEST_INT_MASK = 0x088,
	CI_CLEAR_INT_MASK = 0x08C,
	CI_POST_INT_MASK = 0x090,
	CI_LA_INTERRUPT_CTL = 0x094,
	CI_LA_INFO_RECORD = 0x09C,
	CI_LA_KERNEL_DATA = 0x0A0,
	CI_LA_EMULATOR_DATA = 0x0A4,
	CI_LA_DISPATCH_TABLE = 0x0A8,
	CI_LA_EMULATOR_CODE = 0x0AC,
	CI_MAC_LOWMEM_INIT_OFFSET = 0x0B0,
	CI_PAGE_MAP_INIT_SIZE = 0x0B8,
	CI_PAGE_MAP_INIT_OFFSET = 0x0BC,
	CI_PAGE_MAP_IRP_OFFSET = 0x0C0,
	CI_PAGE_MAP_KDP_OFFSET = 0x0C4,
	CI_PAGE_MAP_EDP_OFFSET = 0x0C8,
	CI_SEGMAP32_USR = 0x14C,
	CI_BAT_RANGE = 0x2CC,
	CI_BATMAP32_USR = 0x350,
	CI_PA_RELOCATED_LOWMEM = 0x360,
	CI_LA_OPEN_FIRMWARE = 0x36C,
	CI_LA_HARDWARE_PRIV = 0x374,
	CI_SIZE = 0x380,
};

/* PMDT attribute bits (low 12 bits of the second word) */
enum {
	PATTR_NOT_PTE = 0x800,
	PATTR_PTE_SINGLE = 0x400,
	PATTR_PTE_REL = 0x200,      /* RPN is ConfigInfo-relative */
	PTE_W = 0x040,              /* write-through */
	PTE_I = 0x020,              /* cache inhibited */
	PTE_PP = 0x003,
};

/*
 * Pages mapped write-through and read-only (PP 3), as the ROM is: the
 * NanoKernel drops stores to them (counting them in NanoKernelInfo's
 * QuietWriteCount) instead of raising an exception. Mac OS 8.5's own ROM
 * file has a 'thng' resource in it (the DAV audio component's), whose
 * description the Component Manager copies onto itself when it registers it.
 */
static bool quiet_attr(uint32_t attr)
{
	return (attr & (PTE_W | PTE_PP)) == (PTE_W | PTE_PP);
}

/* Kernel Data Page layout: PowerPC info records sit just below 0xFC0. */
enum {
	KDP_EMU_TRAP_TABLE = 0x648,     /* the emulator's kernel call table (EmuTrapTableLogical) */
	KDP_NK_INFO = 0x940,            /* (v2's longer record, where v1 kept its page map) */
	KDP_PROC_STATE = 0xB00,
	KDP_HW_INFO = 0xB80,
	KDP_SYS_INFO = 0xC20,
	KDP_DIAG_INFO = 0xD60,
	KDP_HW_INFO_2 = 0xE60,          /* (NanoKernel 2's longer HWInfo and ProcessorInfo, for mp_kernel) */
	KDP_PROC_INFO_2 = 0xF20,
	KDP_PROC_INFO = 0xF60,
	KDP_INFO_PTRS = 0xFC0,
};

/*
 * The NanoKernel's vector tables in the Kernel Data Page: 48 handlers each
 * (one per exception vector, 0x000-0x2F00), physical addresses, for the
 * System context (the 68k emulator, other tasks), the alternate one (native
 * code in the blue task) and memory retry. SPRG3 points at the one in use,
 * SPRG0 at the Kernel Data Page itself (the first processor's EWA), whose
 * page before it holds the rest of the EWA (EWA_*: offsets from its end).
 * Blue's kernel has no handlers there: the tables hold addresses in that
 * page (HW_STUB) that stand for its own, and code that puts its own
 * handler in a table gets it called (see hw_vector()), as Virtual PC does.
 */
enum {
	KDP_VEC_SYSTEM = 0x360,
	KDP_VEC_ALTERNATE = 0x420,
	KDP_VEC_MEMRETRY = 0x4E0,
	KDP_VEC_COUNT = 48,
	HW_STUB = 0x000,                /* the kernel's handlers: 0x100 a table, 4 a vector */
	HW_MARKER = 0x300,              /* where LR points as a handler is called: the vector, as the NanoKernel's stubs have */
	EWA_PA_IRP = 0xFE0,
	EWA_PA_CONTEXT_BLOCK = 0xFEC,
	EWA_FLAGS = 0xFF0,
	EWA_ENABLES = 0xFF4,
	EWA_PA_KDP = 0xFFC,
};
#define VEC_SYSTEM_CALL 0xCu
#define HW_SUPERVISOR_MSR 0x1002u       /* ME RI: the NanoKernel's handlers run with translation off */

/*
 * The NanoKernel version we report (NanoKernelInfo's). Mac OS 8.6 and later
 * carry a v2 kernel (resource 'krnl') and put it in place of an older one,
 * by way of supervisor mode, which there's none of here; a kernel at least
 * as new they leave alone. So we report the last version there was, and
 * NanoKernelInfo's v2 fields say there's no blue task, so that
 * Multiprocessing Services don't count on the kernel's.
 */
#define NK_INFO_VERSION 0x0228u
#define NK_INFO_LENGTH 0x160u
#define NKI_QUIET_WRITES 0x0D0u         /* NanoKernelInfo's QuietWriteCount (see quiet_attr()) */

/* NanoKernelInfo's version 2 fields */
enum {
	NKI_BLUE_PROCESS = 0x100,
	NKI_BLUE_TASK = 0x104,
	NKI_PAGE_QUEUE = 0x108,         /* (page faults for the blue task to handle) */
	NKI_TASK_COUNT = 0x10C,
};

/* Context block (EmulatorData at ECBOffset, and native contexts); 64-bit slots, value in the low word */
enum {
	CB_INTER_FLAGS = 0x000,
	CB_INTER_ENABLES = 0x004,
	CB_INTRA_FLAGS = 0x040,
	CB_INTRA_ENABLES = 0x040 + 0x04,
	CB_INTRA_HANDLER = 0x040 + 0x08 + 4,
	CB_INTRA_HANDLER_ARG = 0x040 + 0x10 + 4,
	CB_INTRA_HANDLER_RETURN = 0x040 + 0x18 + 4,
	CB_FAULT_SRC_PC = 0x080 + 4,
	CB_FAULT_SRC_LR = 0x088 + 4,
	CB_FAULT_SRC_R3 = 0x090 + 4,
	CB_FAULT_SRC_R4 = 0x098 + 4,
	CB_PRIORITY_SHIFTY = 0x0CC,     /* (NanoKernel 2's: see blue_boost()) */
	CB_XER = 0x0D0 + 4,
	CB_CR = 0x0D8 + 4,
	CB_FPSCR = 0x0E0 + 4,
	CB_LR = 0x0E8 + 4,
	CB_CTR = 0x0F0 + 4,
	CB_PC = 0x0F8 + 4,
	CB_GPR = 0x100,         /* r0..r31, 8 bytes each, value in the low word */
	CB_FPR = 0x200,         /* f0..f31, 8 bytes each */
	CB_SIZE = 0x300,
};

/* NanoKernel exception codes (high byte of the context flags) */
enum {
	EC_NO_EXCEPTION = 0,            /* an external interrupt ended the alternate context */
	EC_SYSTEM_CALL = 1,
	EC_TRAP_INSTR = 2,
	EC_INVALID_INSTR = 4,
	EC_PRIVILEGED_INSTR = 5,
	EC_INST_INVALID_ADDRESS = 10,
	EC_DATA_INVALID_ADDRESS = 18,
	EC_DATA_WRITE_VIOLATION = 21,
};

#define TWI_KCALL_MASK 0xFFFF0000u
#define TWI_KCALL 0x0FFF0000u           /* twi 31,r31,N */
#define USER_MSR PRIV_USER_MSR          /* EE PR ME IR DR RI, as the NanoKernel sets it */

static uint32_t ci32(const struct rom *rom, uint32_t off)
{
	return be32(rom->image + NK_CONFIGINFO_OFFSET + off);
}

int nk_config_parse(const struct rom *rom, struct nk_config *ci, char *err, size_t errlen)
{
	memset(ci, 0, sizeof *ci);

	memcpy(ci->bootstrap_version, rom->image + NK_CONFIGINFO_OFFSET + CI_BOOTSTRAP_VERSION, 16);
	for (int k = 0; k < 16; k++)
		if ((unsigned char)ci->bootstrap_version[k] < 0x20 || (unsigned char)ci->bootstrap_version[k] >= 0x7F)
			ci->bootstrap_version[k] = '\0';
	if (strncmp(ci->bootstrap_version, "NewWorld", 8) != 0 && strncmp(ci->bootstrap_version, "Boot ", 5) != 0) {
		snprintf(err, errlen, "no NanoKernel ConfigInfo at 0x%X", NK_CONFIGINFO_OFFSET);
		return -1;
	}

	ci->mac68k_rom_offset = (int32_t)ci32(rom, CI_MAC68K_ROM_OFFSET);
	ci->mac68k_rom_size = ci32(rom, CI_MAC68K_ROM_SIZE);
	ci->emulator_code_offset = (int32_t)ci32(rom, CI_EMULATOR_CODE_OFFSET);
	ci->emulator_code_size = ci32(rom, CI_EMULATOR_CODE_SIZE);
	ci->opcode_table_offset = (int32_t)ci32(rom, CI_OPCODE_TABLE_OFFSET);
	ci->opcode_table_size = ci32(rom, CI_OPCODE_TABLE_SIZE);
	ci->boot_version_offset = ci32(rom, CI_BOOT_VERSION_OFFSET);
	ci->ecb_offset = ci32(rom, CI_ECB_OFFSET);
	ci->ipl_value_offset = ci32(rom, CI_IPL_VALUE_OFFSET);
	ci->emulator_entry_offset = ci32(rom, CI_EMULATOR_ENTRY_OFFSET);
	ci->kernel_trap_table_offset = ci32(rom, CI_KERNEL_TRAP_TABLE_OFFSET);
	ci->la_interrupt_ctl = ci32(rom, CI_LA_INTERRUPT_CTL);
	ci->la_info_record = ci32(rom, CI_LA_INFO_RECORD);
	ci->la_kernel_data = ci32(rom, CI_LA_KERNEL_DATA);
	ci->la_emulator_data = ci32(rom, CI_LA_EMULATOR_DATA);
	ci->la_dispatch_table = ci32(rom, CI_LA_DISPATCH_TABLE);
	ci->la_emulator_code = ci32(rom, CI_LA_EMULATOR_CODE);
	ci->mac_lowmem_init_offset = ci32(rom, CI_MAC_LOWMEM_INIT_OFFSET);
	ci->page_map_init_size = ci32(rom, CI_PAGE_MAP_INIT_SIZE);
	ci->page_map_init_offset = ci32(rom, CI_PAGE_MAP_INIT_OFFSET);
	ci->page_map_irp_offset = ci32(rom, CI_PAGE_MAP_IRP_OFFSET);
	ci->page_map_kdp_offset = ci32(rom, CI_PAGE_MAP_KDP_OFFSET);
	ci->page_map_edp_offset = ci32(rom, CI_PAGE_MAP_EDP_OFFSET);
	for (int s = 0; s < 16; s++) {
		ci->segmap_usr[s][0] = ci32(rom, CI_SEGMAP32_USR + 8 * s);
		ci->segmap_usr[s][1] = ci32(rom, CI_SEGMAP32_USR + 8 * s + 4);
		ci->bat_range[s][0] = ci32(rom, CI_BAT_RANGE + 8 * s);
		ci->bat_range[s][1] = ci32(rom, CI_BAT_RANGE + 8 * s + 4);
	}
	ci->batmap_usr = ci32(rom, CI_BATMAP32_USR);
	ci->pa_relocated_lowmem = ci32(rom, CI_PA_RELOCATED_LOWMEM);
	ci->la_open_firmware = ci32(rom, CI_LA_OPEN_FIRMWARE);
	ci->la_hardware_priv = ci32(rom, CI_LA_HARDWARE_PRIV);

	uint32_t pm_end = ci->page_map_init_offset + ci->page_map_init_size;
	if (pm_end < ci->page_map_init_offset || NK_CONFIGINFO_OFFSET + pm_end > ROM_IMAGE_SIZE ||
	    NK_CONFIGINFO_OFFSET + ci->mac_lowmem_init_offset >= ROM_IMAGE_SIZE) {
		snprintf(err, errlen, "ConfigInfo tables lie outside the ROM image");
		return -1;
	}
	return 0;
}

/* ConfigInfo-relative offset -> Toolbox image offset, or -1 if outside the image. */
static int64_t ci_rel_to_rom(int32_t rel)
{
	int64_t off = (int64_t)NK_CONFIGINFO_OFFSET + rel;
	return (off < 0 || off >= ROM_IMAGE_SIZE) ? -1 : off;
}

static int add_region(struct nk_region *out, int n, int max, struct nk_region r)
{
	if (n < max)
		out[n] = r;
	return n + 1;
}

/*
 * ROM files with parcels leave the address space out of ConfigInfo
 * (the Trampoline in the same file hands the kernel a page map instead).
 * It's laid out here as earlier ROMs describe it, at the logical addresses
 * ConfigInfo still gives.
 */
static int default_regions(const struct nk_config *ci, struct nk_region *out, int max)
{
	int64_t code = ci_rel_to_rom(ci->emulator_code_offset), table = ci_rel_to_rom(ci->opcode_table_offset);
	if (code < 0 || code + ci->emulator_code_size > ROM_IMAGE_SIZE ||
	    table < 0 || table + ci->opcode_table_size > ROM_IMAGE_SIZE)
		return 0;
	const struct nk_region r[] = {
		{ .kind = NK_REGION_ROM, .logical = ROM_BASE, .size = ROM_IMAGE_SIZE, .quiet = true },
		/* the emulator's code and dispatch table, in the megabyte of the image around them */
		{ .kind = NK_REGION_ROM, .logical = ci->la_emulator_code & 0xFFF00000u, .size = 0x100000,
		  .rom_offset = (uint32_t)code & 0xFFF00000u },
		{ .kind = NK_REGION_ROM, .logical = ci->la_emulator_code, .size = ci->emulator_code_size,
		  .rom_offset = (uint32_t)code },
		{ .kind = NK_REGION_ROM, .logical = ci->la_dispatch_table, .size = ci->opcode_table_size,
		  .rom_offset = (uint32_t)table },
		{ .kind = NK_REGION_INFO_RECORD, .logical = ci->la_info_record, .size = MEM_PAGE_SIZE, .writable = true },
		{ .kind = NK_REGION_KERNEL_DATA, .logical = ci->la_kernel_data, .size = MEM_PAGE_SIZE },
		{ .kind = NK_REGION_EMULATOR_DATA, .logical = ci->la_emulator_data, .size = MEM_PAGE_SIZE, .writable = true },
		{ .kind = NK_REGION_IO, .logical = ci->la_interrupt_ctl, .size = MEM_PAGE_SIZE,
		  .physical = ci->la_interrupt_ctl, .writable = true },
		{ .kind = NK_REGION_PHYS, .logical = ci->la_open_firmware, .size = BOOTINFO_SIZE,
		  .physical = 0x00400000u, .writable = true },
		{ .kind = NK_REGION_PHYS, .logical = 0x60000000u | ROM_PHYS_BASE, .size = MEM_PAGE_SIZE,
		  .physical = ROM_PHYS_BASE },
		{ .kind = NK_REGION_IO, .logical = 0xF0000000u, .size = 0x0F010000u, .physical = 0xF0000000u,
		  .writable = true },
	};
	int n = 0;
	for (size_t k = 0; k < sizeof r / sizeof r[0]; k++) {
		n = add_region(out, n, max, r[k]);
		if (n <= max)
			out[n - 1].source = "auto";
	}
	return n < max ? n : max;
}

int nk_user_regions(const struct rom *rom, const struct nk_config *ci, struct nk_region *out, int max)
{
	int n = 0;

	if (!ci->page_map_init_size && !ci->batmap_usr)
		return default_regions(ci, out, max);

	/* BATs: four instruction and four data BAT indices, one nibble each */
	for (int k = 0; k < 8; k++) {
		unsigned idx = (ci->batmap_usr >> (28 - 4 * k)) & 0xF;
		uint32_t u = ci->bat_range[idx][0], l = ci->bat_range[idx][1];
		if (!(u & 3))
			continue;
		uint32_t logical = u & 0xFFFE0000u;
		uint32_t size = (((u >> 2) & 0x7FF) + 1) << 17;
		bool dup = false;
		for (int j = 0; j < n && j < max; j++)
			dup |= out[j].logical == logical && out[j].size == size;
		if (dup)
			continue;
		struct nk_region r = { .logical = logical, .size = size, .writable = (l & 3) == 2, .quiet = quiet_attr(l),
				       .source = "BAT" };
		if (l & PATTR_PTE_REL) {
			int64_t off = ci_rel_to_rom((int32_t)(l & 0xFFFFF000u));
			if (off < 0 || off + size > ROM_IMAGE_SIZE)
				continue;
			r.kind = NK_REGION_ROM;
			r.rom_offset = (uint32_t)off;
		} else {
			r.kind = (l & PTE_I) ? NK_REGION_IO : NK_REGION_PHYS;
			r.physical = l & 0xFFFE0000u;
		}
		n = add_region(out, n, max, r);
	}

	/* PMDTs reachable from the user segment map */
	const uint8_t *pm = rom->image + NK_CONFIGINFO_OFFSET + ci->page_map_init_offset;
	for (uint32_t seg = 0; seg < 16; seg++) {
		for (uint32_t o = ci->segmap_usr[seg][0]; o + 8 <= ci->page_map_init_size; o += 8) {
			uint16_t idx = be16(pm + o), cnt = be16(pm + o + 2);
			uint32_t w2 = be32(pm + o + 4), attr = w2 & 0xFFF;
			if (idx == 0 && cnt == 0xFFFF)
				break;  /* whole-segment entry ends the list */

			struct nk_region r = {
				.logical = seg << 28 | (uint32_t)idx << 12,
				.size = (attr & PATTR_PTE_SINGLE) ? MEM_PAGE_SIZE : ((uint32_t)cnt + 1) << 12,
				.writable = (attr & 3) != 3,
				.quiet = quiet_attr(attr),
				.source = "PMDT",
			};
			if (o == ci->page_map_irp_offset) {
				r.kind = NK_REGION_INFO_RECORD;
			} else if (o == ci->page_map_kdp_offset) {
				r.kind = NK_REGION_KERNEL_DATA;
			} else if (o == ci->page_map_edp_offset) {
				r.kind = NK_REGION_EMULATOR_DATA;
			} else if (attr & PATTR_NOT_PTE) {
				continue;
			} else if (attr & PATTR_PTE_REL) {
				int64_t off = ci_rel_to_rom((int32_t)(w2 & 0xFFFFF000u));
				if (off < 0 || off + r.size > ROM_IMAGE_SIZE)
					continue;
				r.kind = NK_REGION_ROM;
				r.rom_offset = (uint32_t)off;
			} else {
				r.kind = (attr & PTE_I) ? NK_REGION_IO : NK_REGION_PHYS;
				r.physical = w2 & 0xFFFFF000u;
			}
			n = add_region(out, n, max, r);
		}
	}
	return n < max ? n : max;
}

static const char *region_kind_name(enum nk_region_kind k)
{
	switch (k) {
	case NK_REGION_ROM:           return "rom";
	case NK_REGION_INFO_RECORD:   return "info records";
	case NK_REGION_KERNEL_DATA:   return "kernel data";
	case NK_REGION_EMULATOR_DATA: return "emulator data";
	case NK_REGION_IO:            return "i/o";
	case NK_REGION_PHYS:          return "physical";
	}
	return "?";
}

void nk_config_dump(const struct rom *rom, const struct nk_config *ci, FILE *f)
{
	fprintf(f, "bootstrap version:  \"%s\"\n", ci->bootstrap_version);
	fprintf(f, "emulator code:      0x%08X (rom 0x%06X, %u bytes), entry +0x%X, kernel traps +0x%X\n",
		ci->la_emulator_code, NK_CONFIGINFO_OFFSET + ci->emulator_code_offset, ci->emulator_code_size,
		ci->emulator_entry_offset, ci->kernel_trap_table_offset);
	fprintf(f, "dispatch table:     0x%08X (rom 0x%06X, %u bytes)\n",
		ci->la_dispatch_table, NK_CONFIGINFO_OFFSET + ci->opcode_table_offset, ci->opcode_table_size);
	fprintf(f, "emulator data:      0x%08X (ECB +0x%X, IPL +0x%X, boot version +0x%X)\n",
		ci->la_emulator_data, ci->ecb_offset, ci->ipl_value_offset, ci->boot_version_offset);
	fprintf(f, "kernel data:        0x%08X\n", ci->la_kernel_data);
	fprintf(f, "info records:       0x%08X\n", ci->la_info_record);
	fprintf(f, "interrupt control:  0x%08X\n", ci->la_interrupt_ctl);
	fprintf(f, "open firmware:      0x%08X\n", ci->la_open_firmware);
	fprintf(f, "hardware priv:      0x%08X\n", ci->la_hardware_priv);

	struct nk_region regions[NK_MAX_REGIONS];
	int n = nk_user_regions(rom, ci, regions, NK_MAX_REGIONS);
	fprintf(f, "\nuser address space:\n");
	for (int k = 0; k < n; k++) {
		const struct nk_region *r = &regions[k];
		fprintf(f, "  %08X-%08X  %-4s %-2s  %-13s", r->logical, r->logical + r->size - 1,
			r->source, r->writable ? "rw" : "ro", region_kind_name(r->kind));
		if (r->kind == NK_REGION_ROM)
			fprintf(f, "  rom 0x%06X", r->rom_offset);
		else if (r->kind == NK_REGION_IO || r->kind == NK_REGION_PHYS)
			fprintf(f, "  phys 0x%08X", r->physical);
		fprintf(f, "\n");
	}

	fprintf(f, "\nlow memory init:\n");
	for (uint32_t o = ci->mac_lowmem_init_offset; NK_CONFIGINFO_OFFSET + o + 8 <= ROM_IMAGE_SIZE; o += 8) {
		uint32_t addr = ci32(rom, o);
		if (addr == 0)
			break;
		fprintf(f, "  [0x%04X] = 0x%08X\n", addr, ci32(rom, o + 4));
	}
}

const char *nk_kcall_name(unsigned n)
{
	static const char *const names[16] = {
		"ReturnFromException", "RunAlternateContext", "ResetSystem", "VMDispatch",
		"PrioritizeInterrupts", "PowerDispatch", "RTASDispatch", "CacheDispatch",
		"MPDispatch", NULL, NULL, NULL,
		"CallAdapterProcPPC", NULL, "CallAdapterProc68k", "SystemCrash",
	};
	return n < 16 && names[n] ? names[n] : "unknown";
}

/* ---- boot ---------------------------------------------------------------- */

#define TIMEBASE_HZ 16600000u
#define SYNC_INSNS 20000u               /* instructions between device updates */
#define NK_FLAG_VEC 0x00080000u         /* EWA.kFlagVec, shared by both contexts */
#define CPU_HZ 266000000u
/*
 * The 750's timebase counts every fourth bus clock, and Mac OS takes it to
 * (9.1's and later ROM files convert AbsoluteTime with Gestalt's bus clock:
 * Microseconds, AbsoluteToNanoseconds): a 66.4 MHz bus for this timebase.
 */
#define BUS_HZ (4u * TIMEBASE_HZ)

/* Framebuffer: plain RAM in PCI memory space, described by the display node */
#define FB_BASE 0x84000000u
#define FB_SIZE 0x04000000u

/* Host call selectors (low 26 bits of the primary-opcode-6 instruction) */
enum {
	HOSTCALL_VIDEO_DRIVER = 1,      /* the display NDRV */
	HOSTCALL_DISK_DRIVER,           /* the block device NDRVs: one selector each */
	HOSTCALL_FLOPPY_DRIVER = HOSTCALL_DISK_DRIVER + NK_MAX_DISKS,  /* the floppy drive's */
};

/* Native context blocks belong to Mac OS, and some ROMs allocate just
 * the 0x300-byte scalar block. Keep the extra save areas in the kernel. */
struct vector_context {
	uint32_t cb;
	struct vmx_saved saved;
	struct vector_context *next;
};

struct machine {
	const struct rom *rom;
	struct nk_config ci;
	struct mem mem;
	struct ppc_cpu cpu;
	uint32_t pvr;
	struct vector_context system_vectors, *vectors, *alternate_vectors;
	unsigned vector_contexts;
	struct bootinfo bootinfo;
	struct rtas rtas;
	const uint8_t *kept_nvram;      /* NVRAM as it was before a restart (else it's the --nvram file's) */
	struct nvram nvram;             /* RTAS's NVRAM as a device (ROM files with parcels; see nvram.h) */
	struct mmio_bus bus;
	struct macio macio;
	struct dbdma dbdma;
	struct burgundy sound;              /* the sound chip */
	struct audio *audio;            /* host sound output, if open */
	struct mic *mic;                /* what the sound chip's microphone and sound in hear (mic.h) */
	struct mic_file *mic_file;      /* ... a WAV file standing in (--mic-file, scripts' mic play), or NULL */
	FILE *wav;                      /* sound capture (BLUE_SOUND_WAV), if any */
	uint32_t wav_frames, wav_rate;
	FILE *in_wav;                   /* ... and of what's recorded (BLUE_SOUND_IN_WAV) */
	uint32_t in_wav_frames, in_wav_rate;
	struct via via;
	struct cuda cuda;
	struct ohci ohci;               /* USB */
	struct pci_bus pci;             /* configuration space */
	struct guest_clock clock;
	struct scc scc;
	struct video video;
	struct helper helper;           /* the guest tools' helper application */
	struct clip clip;               /* ... and the clipboard it shares (the window's, or a script's) */
	struct rave rave;               /* ... and their 3D engine */
	struct opengl opengl;           /* ... and OpenGL */
	struct gltest gltest;           /* ... and its test application (gltest.h) */
	struct install install;         /* ... and installing them (see tools_startup()) */
	struct oldworld_startup early;  /* version and actual startup drive for the early guest tools */
	bool tools_offer;               /* ... which is offered in this run */
	unsigned tools_disk, tools_part;        /* ... on this drive's partition */
	uint16_t watched_trap;          /* the trap the idle hook stops at (see watch_trap()) */
	bool synch_idle_seen;           /* ... it has stopped at _SynchIdleTime (Mac OS 8: see tools_idle()) */
	/* the 3D engine's frames for the screen (see frame_shown()) */
	bool frame_started[RAVE_MAX_CONTEXTS];  /* each context began one since its last was shown */
	uint64_t frame_due;             /* the guest waits in the engine's call until this guest time (0: it doesn't) */
	uint32_t frame_pc, frame_sp;    /* ... the call's, there */
	uint64_t transfer_due;          /* ... or in a disk driver's, until its transfer ends (see drive_call()) */
	uint32_t transfer_pc, transfer_sp;
	unsigned long transfer_waits;   /* ... which it has done this often */
	uint64_t transfer_wait_tb;      /* ... for this long */
	struct gpu *gpu;                /* ... which draws with this, if the host can (see nk_boot()) */
	/* BLUE_PERF: the host's counters for this thread, printed every second */
	bool perf_on;
	struct perf perf;
	/* instruction time at another rate (the script's "clock"): this many million per guest second */
	unsigned clock_mips;
	unsigned throttle_mhz, throttle_fraction;
	uint64_t throttle_due;
	uint64_t clock_tb, clock_icount;
	uint64_t perf_ns, perf_cycles, perf_insns, perf_icount, perf_idle_ns, perf_disk_read, perf_disk_written;
	unsigned want_w, want_h;        /* screen size the window asks for (0: none) */
	uint64_t want_ns;               /* host time it last changed (0: from a script, at once) */
	unsigned follow_w, follow_h;    /* the screen's size while the helper ran (0: it hasn't): what a restart goes back to */
	struct display *display;        /* host window, if open */
	bool window_follows;            /* ... told the screen follows its size (display_follow()) */
	struct seamless seamless;
	bool seamless_wanted, seamless_active, seamless_show_desktop;
	bool host_focused;
	bool seamless_was_active, seamless_was_focused, seamless_was_finder;
	uint8_t shown_clut[256][3];     /* the CLUT the window was last handed */
	unsigned shown_gamma;           /* ... and the count of gamma tables set by then (video.gamma_serial) */
	uint64_t shown_ns;              /* ... and when it last had something new */
	bool window_compare;            /* BLUE_WINDOW_COMPARE: the window finds changes by comparing only (no watch) */
	/* BLUE_WINDOW_PROFILE (see window_profile()) */
	bool window_profile;
	uint64_t wp_ns, wp_start_ns;    /* host time of the last report, and the first frame */
	uint64_t wp_idle_ns;            /* idle_ns then */
	unsigned long wp_unwatched;     /* ... and the framebuffer's pages seen written (see video_copy_changes()) */
	struct display_times wp_display;        /* the window's times then */
	uint64_t wp_frames, wp_changed, wp_rows, wp_bytes;      /* since then: frames, those that changed, ... */
	uint64_t wp_ns_in, wp_cpu_in;   /* ... the time display_frame() took on this thread */
	uint64_t wp_changes_ns, wp_changes_cpu; /* ... finding the changes and copying them */
	uint64_t wp_input_ns, wp_input_cpu;     /* ... taking the window's input */
	bool quit;                      /* the run ends at the next frame (the window was closed, or Turn off) */
	const char *quit_why;           /* ... saying why */
	bool os_up;                     /* Mac OS has started up since the Mac last did (the Finder has run) */
	bool mouse_captured;            /* host motion goes to the ADB mouse (see follow_cursor()) */
	bool mouse_released;            /* ... but the user let the pointer go (Control-Option) */
	bool paused;                    /* the menu is open (F12): the guest doesn't run */
	bool restart;                   /* ... and Restart was chosen in it (or C was held: restart_why says) */
	const char *restart_why;
	uint64_t boot_ns;               /* when the Mac last started, as far as the window is concerned (see C_WAIT_NS) */
	bool boot_keys_seen;            /* C was looked for since then */
	bool prompting;                 /* a question or news is shown over the screen (the guest runs) */
	bool prompt_news;               /* ... news, only to be read (it stays through a restart) */
	bool prompt_quit;               /* ... whether to shut Mac OS down before quitting (see quit_asked()) */
	int quit_over;                  /* ... over the installer's question or news (QUIT_OVER_*), or not */
	char menu_status[480];          /* news it shows (where a screenshot went) */
	/* the status bar (see status_lights()) */
	uint64_t led_count[UI_LEDS], led_written[UI_LEDS];      /* devices' counts at the last frame */
	uint64_t led_until[UI_LEDS], led_amber_until[UI_LEDS];  /* host time their lights stay lit until */
	uint64_t led_ns, led_idle_ns;   /* host time, and idle_ns, at the last frame (0: none since a pause) */
	float cpu_busy;                 /* share of the time the guest hasn't napped (smoothed) */
	uint64_t busy_ns;               /* host time it hasn't, since ... */
	uint64_t speed_ns;              /* ... the speed and rates were last worked out (0: start again) */
	uint64_t run_ns, run_insns;     /* host time in sampled ppc_run() calls, and the instructions they ran */
	uint32_t run_sample;            /* (picks them) */
	uint32_t speed_mhz;
	uint64_t rate_from_in[UI_LEDS], rate_from_out[UI_LEDS];  /* devices' bytes in and out then */
	uint64_t rate_in[UI_LEDS], rate_out[UI_LEDS];            /* ... and a second since */
	uint64_t cursor_hidden_ns;      /* host time Mac OS's cursor was hidden (0: it's shown) */
	bool scripted;                  /* input comes from a script (coordinates assume its screen) */
	bool control_click;             /* the host's secondary button is down, as a Control-click */
	bool right_click_off;           /* ... the secondary button is the USB mouse's right one (--no-right-click, the menu, [mouse] right-click) */
	/* game controllers (see pads_ready()) */
	struct pad pad;
	bool pads_off;                  /* ... the menu turned them off */
	bool pad_window[PAD_MAX];       /* ... each one the window's (in scripted runs, a virtual one the script plugged in) */
	char pad_guid[PAD_MAX][33];     /* ... each one's SDL GUID ("": none, a script's without a window) */
	struct settings *settings;      /* Blue's mappings of them (settings.h) */
	char settings_path[1024];       /* ... kept here ("": not kept) */
	/*
	 * The menu's Settings (launcher.h's machine, for a run): the machine to change; the settings it
	 * changes (a copy of its own, if the run isn't the saved machine); what the run was started with;
	 * and whether it's to be started again with what's chosen, now (`apply`, which ends the run) or when
	 * Mac OS has shut down (`apply_on_off`)
	 */
	struct launcher *conf;
	struct settings *conf_own;
	struct settings_machine running;
	bool apply, apply_on_off;
	struct {
		bool attached;          /* a Pippin title runs, with Blue Pippin Library (pippin.h) */
		bool front;             /* ... in front, last seen (see pippin_front()) */
		uint32_t aj;            /* ... its first AppleJack's data (AJGlobalData) */
		unsigned applejacks;    /* ... how many the library has (an older one's: one) */
		unsigned now;           /* ... and the title has now, as the library was told */
		uint32_t psn[2];        /* ... its process */
		char name[32];
		uint8_t map[PIPPIN_APPLEJACKS][4 * PAD_AJ_SWITCHES];   /* ... the AppleJacks' mappings, as last seen */
	} pippin;
	struct wheel wheel;             /* the scroll wheel's lines (wheel.h) */
	struct isp isp;                 /* games reading them through InputSprocket (isp.h) */
	bool isp_used, isp_front;       /* ... one does, in front, last seen */
	bool realtime;                  /* guest time follows the host clock */
	bool idle_sleep;                /* ... and the host sleeps while the guest idles */
	uint64_t start_ns;              /* host time at boot */
	uint64_t lead_tb;               /* how far guest time is ahead of the host clock (see pass_guest_time) */
	uint64_t next_frame_ns;         /* when the window is next updated */
	unsigned long idle_calls;       /* _SynchIdleTime and PowerDispatch naps */
	uint64_t idle_ns;               /* host time spent sleeping for them */
	/* BLUE_LOG_AUDIO (see audio_report()) */
	bool audio_log;
	bool pads_log;                  /* BLUE_LOG_PADS: the game controllers' buttons and axes */
	uint64_t audio_log_ns;          /* host time of the last report */
	uint64_t disk_charged_tb;       /* guest time disk transfers took, all along */
	uint64_t log_disk, log_charged_tb, log_frames, log_naps;        /* ... and the rest, as of the last report */
	uint64_t naps, nap_over_ns, nap_over_max_ns;    /* host sleeps, and how much longer than asked they took */
	uint64_t sound_ns, sound_gap_ns;        /* host time sound frames last came from the guest, and the longest wait for them */
	uint32_t recompiled_traps;      /* the 68k emulator's trap entry for recompiled code, or 0 */
	/* fast start (see fast_start_begin()) */
	bool fast_start;
	bool fast_idled;                /* ... the guest has idled since it began */
	bool fast_finder;               /* ... the Finder has run */
	uint64_t fast_begin_tb, fast_begin_ns, fast_last_ns;
	uint64_t fast_finder_tb;        /* guest time the Finder first ran */
	uint64_t fast_pause_ns;         /* host time until which input holds it back (UINT64_MAX: held down) */
	uint64_t fast_keys[2];          /* ADB keys down, before the Finder runs */
	bool fast_button;               /* ... and the mouse button */
	uint64_t fast_disk;             /* bytes the disks had moved at the last idle call */
	uint64_t fast_idle_tb;          /* guest time of the last idle call */
	uint64_t fast_quiet_tb;         /* guest time since which the guest has idled without disk transfers */
	uint8_t display_ndrv[8192];
	struct disk disk[NK_MAX_DISKS];
	unsigned disks;
	uint8_t disk_ndrv[NK_MAX_DISKS][8192];                  /* (a CD-ROM drive's has its icons) */
	/* the floppy drive, if there's one (see drive_insert()): what's in it at startup, and what follows */
	bool has_floppy;
	struct disk floppy;
	uint8_t floppy_ndrv[8192];
	char floppy_path[1024];         /* ("": nothing) */
	const char *floppy_queue[NK_MAX_FLOPPIES];      /* (they go in in turn, as Mac OS ejects the one in) */
	unsigned floppy_queued;
	/* CD-ROM drives whose discs can be swapped (cd_swap: see nk_boot()), and what's in each at startup */
	bool cd_swap;
	char cd_path[NK_MAX_DISKS][1024];               /* ("": nothing) */
	struct drives drives;                           /* the drives with removable media (see drives.h) */
	struct disk *menu_drives[UI_DRIVES];            /* (those the menu shows, in its order) */
	bool share_swap;                /* the shared folder's disk comes and goes (see nk_boot()) */
	struct putaway putaway;         /* ... Mac OS asked to put it away (see share_refresh()) */
	bool share_refreshing;          /* ... for Refresh, which offers it again */
	struct disk *ejecting;          /* ... or this drive's, for the eject key (eject_key()) */
	char ejecting_name[256];
	struct net net;                 /* Ethernet */
	uint8_t lanlib[4096];
	uint64_t net_poll_ns;           /* host time the host network was last serviced */
	/* the host's USB devices passed through (real time): see usb_plug() */
	struct usbhost *usbhost;        /* libusb, once wanted (NULL: not yet, or it can't be had) */
	char usbhost_why[240];          /* ... why it can't be */
	char forward_why[300];          /* why a port forwarded to the guest isn't in place ("": all are) */
	char net_why[240];              /* why there's no network behind the guest's Ethernet ("": there is) */
	const struct nk_boot_options *net_opt;  /* (for net_started(), which may come later: see net.h) */
	bool usb_allowed;               /* host passthrough: Mac OS 8.1 or newer */
	struct usbhost_info usb_listed[UI_USB_DEVICES]; /* the host's devices, as the menu lists them */
	unsigned usb_listed_count;
	char usb_lost[OHCI_PORTS][16];  /* a device unplugged from the host, by VID:PID: it comes back if plugged in again */
	uint64_t usb_poll_ns;           /* host time unplugging and plugging in were last looked for */
	struct usbremote *usb_helper;   /* Blue's USB helper (macOS), once a device macOS's own drivers have is wanted */
	bool usb_declined;              /* ... its password was asked for at startup, and wasn't given (or it couldn't start) */
	struct usb_waiting {            /* ... the devices waiting for it to start */
		char spec[24];
		int port;
	} usb_waiting[OHCI_PORTS];
	unsigned usb_waiting_count;
	struct usb_device *usbmouse;    /* built-in 3-button + wheel USB mouse on OHCI_MOUSE_PORT */
	int usb_wheel_rem;              /* fractional WHEEL_LINE remainder for usbmouse */
	struct printer printer;         /* the virtual printer at 10.0.2.5, which a restart keeps (its jobs are on the host) */
	/* the Mac's serial port, on the SCC's channel B where the infrared port was (see serial_setup()) */
	bool serial_on;                 /* a host device or the virtual ImageWriter was chosen */
	bool imagewriter_on;
	struct imagewriter imagewriter;
	struct serial serial;           /* ... the host's side of it, which a restart keeps open */
	char serial_spec[SERIAL_PATH];  /* ... what it was opened as */
	uint64_t serial_poll_ns;        /* ... host time it was last serviced */
	char serial_why[300];           /* ... why it has no device now ("": it has one) */
	bool serial_told;               /* ... and Settings has said so */
	/* the internal modem, on the SCC's channel A (see modem_setup()) */
	bool modem_on;                  /* it's there */
	struct modem modem;
	struct modemnet modemnet;       /* ... its calls over TCP (real time) */
	struct modem_phonebook phonebook;
	int modem_far;                  /* the input script's far end (MODEM_FAR_*) */
	bool modem_pickup;              /* ... picks up the next call dialled */
	char modem_far_got[512];        /* ... and what it got since it last said */
	size_t modem_far_len;
	uint64_t modem_poll_ns;         /* host time the calls were last serviced */
	uint8_t modem_gpio;             /* its reset line, as Mac OS 9 sets it (see modem_gpio_read()) */
	uint32_t level_mask[2][8];      /* 68k interrupt level of each source */
	uint32_t pending[2];            /* last pending sources reported in HWInfo */
	unsigned ipl;                   /* last 68k interrupt level posted to the emulator */
	bool dev_dirty;                 /* devices may have changed since they were last updated */
	uint64_t dev_next_tb;           /* ... or will by themselves at this timebase (device_next_tb()) */
	uint64_t mmio_until;            /* device_hook() takes accesses before this instruction count only */
	bool in_place_on;               /* the main loop's run lets the engines do what they can in place (in_place()) */
	unsigned long dev_accesses, dev_inline;         /* device register accesses, and those device_hook() did */
	bool preempt;                   /* end the alternate context for a posted interrupt */
	bool watch_writable;            /* whether the --watch page is writable (see watch_protect()) */
	uint32_t ram_size;
	uint32_t logical_pages;          /* RAM pages visible to Mac OS (shrinks with VMAllocateMemory) */
	uint32_t context;               /* logical address of the running context block */
	uint32_t system_cb;             /* the emulator's ("System") context block */
	uint32_t native_cb;             /* most recent alternate (native PowerPC) context block */
	bool system;                    /* is the System context running? */
	uint32_t flags;                 /* context flags; exception code in the top byte */
	uint32_t enables;               /* exception enables of the running context */
	unsigned long kcalls_in_place[2];       /* kernel calls 0 and 1 the engines made (see kcall_in_place()) */
	unsigned long exceptions[32];
	uint8_t kdp[MEM_PAGE_SIZE];     /* kernel's copy of the KernelData page */
	uint32_t hw_info;               /* ... where HWInfo is in it (see init_info_records()) */
	bool mp_kernel;                 /* the ROM wants Multiprocessing Services from the kernel (see init_info_records()) */
	struct mp mp;                   /* ... which are these */
	struct priv priv;               /* the blue task's MSR, and supervisor mode by the skeleton key (see priv.h) */
	struct physmap physmap;         /* pages the VM Manager calls pointed at other physical pages */
	bool hw_mapped;                 /* the page before the Kernel Data Page is there (see hw_map()) */
	bool hw_super;                  /* supervisor mode, in a handler of the guest's from a vector table */
	bool hw_log;
	uint32_t hw_sdr1, hw_bat[16], hw_sr[16];        /* the translation as it was when that handler was called */
	unsigned long hw_calls, hw_passes;      /* handlers called, and calls passed back to the kernel's */
};

/*
 * The InfoRecord page is a user-writable alias of KernelData (one physical page
 * on real hardware). The kernel's copy is pushed to both views with kdp_sync().
 * The guest's view is read-only here: a store to it faults, the kernel makes it
 * with the page writable and pulls the change in with kdp_pull().
 */
static void kdp_sync(struct machine *m)
{
	mem_load(&m->mem, m->ci.la_kernel_data, m->kdp, MEM_PAGE_SIZE);
	mem_load(&m->mem, m->ci.la_info_record, m->kdp, MEM_PAGE_SIZE);
}

static void kdp_pull(struct machine *m)
{
	if (memcmp(m->kdp, mem_ptr(&m->mem, m->ci.la_info_record), MEM_PAGE_SIZE) != 0) {
		memcpy(m->kdp, mem_ptr(&m->mem, m->ci.la_info_record), MEM_PAGE_SIZE);
		mem_load(&m->mem, m->ci.la_kernel_data, m->kdp, MEM_PAGE_SIZE);
	}
}

/* ... from either view: the InfoRecord page, or the Kernel Data Page written in supervisor mode */
static void kdp_pull_from(struct machine *m, uint32_t view)
{
	if (memcmp(m->kdp, mem_ptr(&m->mem, view), MEM_PAGE_SIZE) != 0) {
		memcpy(m->kdp, mem_ptr(&m->mem, view), MEM_PAGE_SIZE);
		kdp_sync(m);
	}
}

static void kdp_info_ptr(struct machine *m, uint32_t slot, uint32_t rec, uint16_t ver, uint16_t len)
{
	put_be32(m->kdp + slot, m->ci.la_info_record + rec);
	put_be16(m->kdp + slot + 4, ver);
	put_be16(m->kdp + slot + 6, len);
}

/* The page before the Kernel Data Page: the EWA's start, and the kernel's handlers (see KDP_VEC_SYSTEM) */
static uint32_t hw_page(const struct machine *m)
{
	return m->ci.la_kernel_data - MEM_PAGE_SIZE;
}

/* The address standing for the kernel's handler of vector `vec` in table `table` (0 System, 1 alternate, 2 memory retry) */
static uint32_t hw_stub(const struct machine *m, unsigned table, unsigned vec)
{
	return hw_page(m) + HW_STUB + table * 0x100 + vec * 4;
}

static void init_info_records(struct machine *m)
{
	uint8_t *k = m->kdp;

	memset(k, 0, sizeof m->kdp);

	/*
	 * Pointer table at InfoRecord+0xFC0; versions/lengths as NanoKernel v1
	 * reports them, or for ROM files with parcels as NanoKernel 2.28 does
	 * (the kernel in Mac OS 9.2.2's): HWInfo 0x0108, 0xC0 bytes;
	 * ProcessorInfo 0x0112, 0xA0 bytes, with clock rates; SystemInfo
	 * 0x0107. Mac OS 9.2.2's ROM reads HWInfo's 0x0108 fields.
	 */
	uint32_t proc_info = m->mp_kernel ? KDP_PROC_INFO_2 : KDP_PROC_INFO;
	uint16_t proc_info_version = m->mp_kernel ? 0x0112 : 0x0101;
	uint16_t proc_info_length = m->mp_kernel ? 0xA0 : 0x60;
	m->hw_info = m->mp_kernel ? KDP_HW_INFO_2 : KDP_HW_INFO;
	put_be32(k + KDP_INFO_PTRS, m->ci.la_info_record + KDP_INFO_PTRS);
	kdp_info_ptr(m, 0xFC8, KDP_PROC_STATE, 0x0100, 0x80);
	kdp_info_ptr(m, 0xFD0, m->hw_info, m->mp_kernel ? 0x0108 : 0x0103, m->mp_kernel ? 0xC0 : 0xA0);
	kdp_info_ptr(m, 0xFD8, proc_info, proc_info_version, proc_info_length);
	kdp_info_ptr(m, 0xFE0, KDP_NK_INFO, NK_INFO_VERSION, NK_INFO_LENGTH);
	kdp_info_ptr(m, 0xFE8, KDP_DIAG_INFO, 0x0100, 0x100);
	kdp_info_ptr(m, 0xFF0, KDP_SYS_INFO, m->mp_kernel ? 0x0107 : 0x0105, 0x140);
	kdp_info_ptr(m, 0xFF8, proc_info, proc_info_version, proc_info_length);
	put_be32(k + KDP_EMU_TRAP_TABLE, m->ci.la_emulator_code + m->ci.kernel_trap_table_offset);
	for (unsigned t = 0; t < 3; t++)
		for (unsigned v = 0; v < KDP_VEC_COUNT; v++)
			put_be32(k + KDP_VEC_SYSTEM + t * KDP_VEC_COUNT * 4 + v * 4, hw_stub(m, t, v));

	/*
	 * ROM files with parcels start Multiprocessing Services
	 * themselves and want a NanoKernel 2 underneath: one that runs Mac OS
	 * as its "blue" task, in the blue process (see mp.h). The ROM checks
	 * that the blue process has ID 1, the first one a NanoKernel 2 makes.
	 */
	if (m->mp_kernel) {
		uint8_t *nki = k + KDP_NK_INFO;
		put_be32(nki + NKI_BLUE_PROCESS, m->mp.blue_process);
		put_be32(nki + NKI_BLUE_TASK, m->mp.blue_task);
		put_be32(nki + NKI_PAGE_QUEUE, m->mp.page_queue);
		put_be32(nki + NKI_TASK_COUNT, m->mp.tasks);
	}

	/* ProcessorInfo: a 266 MHz 750 or 7400 on a 66.4 MHz bus */
	uint8_t *pi = k + proc_info;
	put_be32(pi + 0x00, m->pvr);
	put_be32(pi + 0x04, CPU_HZ);
	put_be32(pi + 0x08, BUS_HZ);
	put_be32(pi + 0x0C, TIMEBASE_HZ);       /* decrementer clock */
	put_be32(pi + 0x10, MEM_PAGE_SIZE);
	put_be32(pi + 0x14, 32768);             /* D-cache */
	put_be32(pi + 0x18, 32768);             /* I-cache */
	put_be16(pi + 0x1C, 32);                /* coherency block */
	put_be16(pi + 0x1E, 32);                /* reservation granule */
	put_be16(pi + 0x22, 32);                /* I-cache line */
	put_be16(pi + 0x24, 32);                /* D-cache line */
	put_be16(pi + 0x26, 32);                /* dcbt block */
	put_be16(pi + 0x28, 32);                /* I-cache block */
	put_be16(pi + 0x2A, 32);                /* D-cache block */
	put_be16(pi + 0x2C, 8);                 /* I-cache associativity */
	put_be16(pi + 0x2E, 8);                 /* D-cache associativity */
	put_be16(pi + 0x30, 128);               /* TLB entries */
	put_be16(pi + 0x32, 2);                 /* TLB associativity */
	/* ProcessorFlags: L2CR, PLRU L1, TAU, plus VMX and MSS registers on the 7400. */
	put_be32(pi + 0x48, m->pvr == PPC_PVR_7400 ? 0x1F : 7);
	if (m->mp_kernel) {                     /* ClockRates, the first step's */
		put_be32(pi + 0x60, CPU_HZ);
		put_be32(pi + 0x64, BUS_HZ);
		put_be32(pi + 0x68, TIMEBASE_HZ);
	}

	/* SystemInfo: one bank of RAM at 0, no L2 */
	uint8_t *si = k + KDP_SYS_INFO;
	put_be32(si + 0x00, m->ram_size);       /* physical */
	put_be32(si + 0x04, m->ram_size);       /* usable */
	put_be32(si + 0x08, m->ram_size);       /* logical */
	put_be32(si + 0x0C, 0x00100000);        /* hash table size */
	put_be16(si + 0x18, 1);                 /* L2 combined (none) */
	put_be32(si + 0x30, 0);                 /* bank 0 start */
	put_be32(si + 0x34, m->ram_size);       /* bank 0 size */
	put_be32(si + 0x100, MACIO_INTCTL);     /* IntCntrBaseAddr */

	/* HWInfo: built by our Trampoline replacement */
	bootinfo_hwinfo(&m->bootinfo, k + m->hw_info);
}

static uint64_t host_ns(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}

/* The processor time this thread has taken */
static uint64_t thread_ns(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
	return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}

/*
 * Played sound: the codec's volume applied, then to the host and the
 * capture file. Nothing here feeds back into the guest, which is paced by
 * guest time only.
 */
static void play_sound(void *ctx, const uint8_t *frames, unsigned count, unsigned rate)
{
	struct machine *m = ctx;
	if (m->audio_log) {
		uint64_t now = host_ns();
		if (m->sound_ns && now - m->sound_ns > m->sound_gap_ns)
			m->sound_gap_ns = now - m->sound_ns;
		m->sound_ns = now;
	}
	unsigned gl, gr;
	burgundy_gain(&m->sound, &gl, &gr);
	uint8_t out[256 * 4], wav[256 * 4];
	while (count) {
		unsigned n = count < 256 ? count : 256;
		for (unsigned k = 0; k < n; k++) {
			int l = (int16_t)be16(frames + 4 * k) * (int)gl / 65536;
			int r = (int16_t)be16(frames + 4 * k + 2) * (int)gr / 65536;
			put_be16(out + 4 * k, (uint16_t)l);
			put_be16(out + 4 * k + 2, (uint16_t)r);
			put_le32(wav + 4 * k, (uint32_t)(uint16_t)l | (uint32_t)(uint16_t)r << 16);
		}
		if (m->audio)
			audio_play(m->audio, out, n, rate);
		if (m->wav) {
			m->wav_rate = m->wav_rate ? m->wav_rate : rate;
			m->wav_frames += (uint32_t)fwrite(wav, 4, n, m->wav);
		}
		frames += 4 * n;
		count -= n;
	}
}

/* What input DMA records, to the capture file for it (BLUE_SOUND_IN_WAV) */
static void recorded_sound(void *ctx, const uint8_t *frames, unsigned count, unsigned rate)
{
	struct machine *m = ctx;
	uint8_t wav[256 * 4];
	while (count) {
		unsigned n = count < 256 ? count : 256;
		for (unsigned k = 0; k < n; k++)
			put_le32(wav + 4 * k, be16(frames + 4 * k) | (uint32_t)be16(frames + 4 * k + 2) << 16);
		m->in_wav_rate = m->in_wav_rate ? m->in_wav_rate : rate;
		m->in_wav_frames += (uint32_t)fwrite(wav, 4, n, m->in_wav);
		frames += 4 * n;
		count -= n;
	}
}

/*
 * The sound chip's analog input: what the CD-ROM drives play (one on the
 * iMac; here each one's player, mixed).
 */
static void cd_input_run(void *ctx, uint64_t time)
{
	struct machine *m = ctx;
	for (unsigned k = 0; k < m->disks; k++)
		if (m->disk[k].cd)
			cdaudio_run(&m->disk[k].cd->audio, time);
}

static bool cd_input_pull(void *ctx, int16_t *frames, unsigned count, unsigned rate)
{
	struct machine *m = ctx;
	int16_t more[2 * 256];
	bool any = false;
	for (unsigned k = 0; k < m->disks; k++) {
		struct cdaudio *p = m->disk[k].cd ? &m->disk[k].cd->audio : NULL;
		if (!p || !cdaudio_active(p))
			continue;
		for (unsigned at = 0; at < count; at += 256) {
			unsigned n = count - at < 256 ? count - at : 256;
			if (!any)
				cdaudio_pull(p, frames + 2 * at, n, rate);
			else if (cdaudio_pull(p, more, n, rate))
				for (unsigned j = 0; j < 2 * n; j++) {
					int v = frames[2 * at + j] + more[j];
					frames[2 * at + j] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
				}
		}
		any = true;
	}
	return any;
}

static bool cd_input_active(const void *ctx)
{
	const struct machine *m = ctx;
	for (unsigned k = 0; k < m->disks; k++)
		if (m->disk[k].cd && cdaudio_active(&m->disk[k].cd->audio))
			return true;
	return false;
}

/*
 * The sound chip's microphone and sound in: the host's sound input (in
 * real time, opened only while Mac OS records from them: see mic_sync()),
 * or a WAV file standing in. Mac OS takes their frames at the pace of guest
 * time, so what it records never depends on the host's timing.
 */
static bool mic_input_pull(void *ctx, int16_t *frames, unsigned count, unsigned rate)
{
	struct machine *m = ctx;
	if (m->mic)
		return mic_take(m->mic, frames, count, rate);
	memset(frames, 0, (size_t)count * 2 * sizeof *frames);
	return false;
}

static void *capture_open(void *ctx, unsigned *rate, unsigned *channels)
{
	(void)ctx;
	return audio_capture_open(rate, channels);
}

static void capture_close(void *ctx, void *dev)
{
	(void)ctx;
	audio_capture_close(dev);
}

static unsigned capture_read(void *ctx, void *dev, int16_t *samples, unsigned max_frames)
{
	(void)ctx;
	return audio_capture_read(dev, samples, max_frames);
}

static const struct mic_host host_mic = { capture_open, capture_close, capture_read, NULL };

/* A WAV file as the microphone, from its start (once, or over and over); 0, or -1 with a message */
static int mic_play(struct machine *m, const char *path, bool loop)
{
	char why[200];
	struct mic_wav w;
	if (mic_wav_load(path, &w, why, sizeof why)) {
		fprintf(stderr, "mic: %s: %s\n", path, why);
		return -1;
	}
	if (!m->mic_file && !(m->mic_file = calloc(1, sizeof *m->mic_file))) {
		mic_wav_free(&w);
		return -1;
	}
	mic_wav_free(&m->mic_file->wav);
	m->mic_file->wav = w;
	mic_file_start(m->mic_file, loop);
	m->mic->file = m->mic_file;
	return 0;
}

/* ... no more (silence) */
static void mic_stop(struct machine *m)
{
	if (!m->mic_file)
		return;
	mic_wav_free(&m->mic_file->wav);
	mic_file_start(m->mic_file, false);
}

static void wav_header(uint8_t h[44], uint32_t frames, uint32_t rate)
{
	memcpy(h, "RIFF\0\0\0\0WAVEfmt \x10\0\0\0\x01\0\x02\0", 24);
	put_le32(h + 4, 36 + frames * 4);
	put_le32(h + 24, rate);
	put_le32(h + 28, rate * 4);
	put_le32(h + 32, 4u | 16u << 16);       /* block align 4, 16 bits */
	memcpy(h + 36, "data", 4);
	put_le32(h + 40, frames * 4);
}

/* DMA channels pulse their interrupt sources; Mac I/O latches them */
static void dma_interrupt(void *ctx, unsigned source)
{
	macio_pulse(ctx, source);
}

/* A Mac I/O cell with nothing behind it here: its registers read as zeros and ignore writes */
static uint32_t empty_cell_read(void *ctx, uint32_t offset, unsigned size)
{
	(void)ctx, (void)offset, (void)size;
	return 0;
}

static void empty_cell_write(void *ctx, uint32_t offset, unsigned size, uint32_t value)
{
	(void)ctx, (void)offset, (void)size, (void)value;
}

static const struct mmio_ops empty_cell_ops = { empty_cell_read, empty_cell_write };

/*
 * Generated code reaches guest memory through host page protection (see
 * jit.c), and host pages may be 16 KB (Asahi): a 4 KB guest page that can't
 * be read, in the same 16 KB as one that can, would make every access to
 * that one take the slow way. The ROM maps some one-page regions so (the
 * kernel's and the emulator's data, the info records); the pages around
 * them read as zeros here instead of faulting, unless they're I/O. This is
 * done on every host, so that the machine is the same everywhere.
 */
#define FILL_BLOCK_PAGES 4u

static void fill_page_holes(struct machine *m)
{
	struct nk_region regions[NK_MAX_REGIONS];
	int n = nk_user_regions(m->rom, &m->ci, regions, NK_MAX_REGIONS);
	for (uint32_t pg = 0; pg < (1u << (32 - MEM_PAGE_SHIFT)); pg += FILL_BLOCK_PAGES) {
		unsigned readable = 0;
		for (unsigned k = 0; k < FILL_BLOCK_PAGES; k++)
			readable += m->mem.pageflags[pg + k] & MEM_R;
		if (!readable || readable == FILL_BLOCK_PAGES)
			continue;
		for (unsigned k = 0; k < FILL_BLOCK_PAGES; k++) {
			uint32_t addr = (pg + k) << MEM_PAGE_SHIFT;
			bool io = mmio_find(&m->bus, addr) != NULL;
			for (int r = 0; r < n && !io; r++)
				io = regions[r].kind == NK_REGION_IO && addr - regions[r].logical < regions[r].size;
			if (!(m->mem.pageflags[pg + k] & MEM_R) && !io) {
				memset(mem_ptr(&m->mem, addr), 0, MEM_PAGE_SIZE);
				mem_map(&m->mem, addr, MEM_PAGE_SIZE, MEM_R);
			}
		}
	}
}

/* ---- the internal modem ----------------------------------------------------------- */

/*
 * The iMac's internal modem (modem.h) on the SCC's channel A, its serial
 * port. It's there in a window or real time (unless --no-modem), and in
 * instruction-time runs that ask for it (--modem-listen, --modem-phonebook,
 * or an input script's "modem" commands): the device tree has the SCC's
 * channels only then (Mac OS's serial driver and the iMac Modem Extension
 * find the modem by them), so other runs stay as they were. Its calls go
 * over TCP in real time only, as Ethernet does; in instruction time
 * dialling gives NO CARRIER, but for the input script's own far end
 * (modem pickup, modem ring), so runs stay reproducible.
 */
enum { MODEM_FAR_NONE, MODEM_FAR_RINGING, MODEM_FAR_CALL };    /* the input script's far end */

static void update_device_time(struct machine *m);

static void scc_to_modem(void *ctx, uint8_t byte, uint64_t tb)
{
	struct machine *m = ctx;
	modem_from_dte(&m->modem, byte, tb);
}

static int modem_to_scc(void *ctx, uint64_t tb)
{
	struct machine *m = ctx;
	modem_set_time(&m->modem, tb);
	return modem_to_dte(&m->modem);
}

static void scc_lines_to_modem(void *ctx, bool dtr, bool rts, uint64_t tb)
{
	struct machine *m = ctx;
	modem_dte_lines(&m->modem, dtr, rts, tb);
}

static void modem_ready(void *ctx)
{
	struct machine *m = ctx;
	scc_rx_ready(&m->scc, SCC_A);
}

static void modem_lines_to_scc(void *ctx, bool dcd, bool cts)
{
	struct machine *m = ctx;
	scc_set_inputs(&m->scc, SCC_A, dcd, cts);
}

/* What the script's far end got since it last said, printed (\r, \n, \\, \" and \xHH for the rest) */
static void far_end_got(struct machine *m)
{
	if (!m->modem_far_len)
		return;
	printf("modem: the far end got \"");
	for (size_t k = 0; k < m->modem_far_len; k++) {
		uint8_t b = (uint8_t)m->modem_far_got[k];
		if (b == '\r' || b == '\n')
			printf("\\%c", b == '\r' ? 'r' : 'n');
		else if (b == '"' || b == '\\')
			printf("\\%c", b);
		else if (b >= 32 && b < 127)
			putchar(b);
		else
			printf("\\x%02X", b);
	}
	printf("\"\n");
	m->modem_far_len = 0;
}

static bool far_dial(void *ctx, const char *host, unsigned port)
{
	struct machine *m = ctx;
	if (m->modem_pickup) {
		m->modem_pickup = false;
		m->modem_far = MODEM_FAR_CALL;
		printf("modem: the script's far end answers the call to %s:%u\n", host, port);
		modem_connected(&m->modem);
		return true;
	}
	return m->realtime && modemnet_dial(&m->modemnet, host, port);
}

static bool far_answer(void *ctx)
{
	struct machine *m = ctx;
	if (m->modem_far == MODEM_FAR_RINGING) {
		m->modem_far = MODEM_FAR_CALL;
		return true;
	}
	return modemnet_answer(&m->modemnet);
}

static void far_send(void *ctx, const uint8_t *data, size_t len)
{
	struct machine *m = ctx;
	if (m->modem_far != MODEM_FAR_CALL) {
		modemnet_send(&m->modemnet, data, len);
		return;
	}
	for (size_t k = 0; k < len; k++) {
		if (m->modem_far_len == sizeof m->modem_far_got)
			far_end_got(m);
		m->modem_far_got[m->modem_far_len++] = (char)data[k];
	}
}

static void far_hangup(void *ctx)
{
	struct machine *m = ctx;
	if (m->modem_far == MODEM_FAR_NONE) {
		modemnet_hangup(&m->modemnet);
		return;
	}
	far_end_got(m);
	m->modem_far = MODEM_FAR_NONE;
	printf("modem: the call with the script's far end ended\n");
}

/*
 * Mac OS 9's Internal V.90 Modem resets the modem through the Heathrow GPIO
 * for it (+0x6D) at the iMac's Mac I/O address, 0x80000000, which it has
 * written in; Blue's Mac I/O is elsewhere (bootinfo.h), so while the modem is
 * attached that byte is answered there too. The modem needs no resetting:
 * what's written is only kept.
 */
#define MODEM_GPIO_BASE 0x80000000u
#define MODEM_GPIO_RESET 0x6Du

static uint32_t modem_gpio_read(void *ctx, uint32_t offset, unsigned size)
{
	const struct machine *m = ctx;
	uint32_t v = 0;
	for (unsigned k = 0; k < size; k++)
		v = v << 8 | (offset + k == MODEM_GPIO_RESET ? m->modem_gpio : 0);
	return v;
}

static void modem_gpio_write(void *ctx, uint32_t offset, unsigned size, uint32_t value)
{
	struct machine *m = ctx;
	for (unsigned k = 0; k < size; k++)
		if (offset + k == MODEM_GPIO_RESET)
			m->modem_gpio = (uint8_t)(value >> (8 * (size - 1 - k)));
}

static const struct mmio_ops modem_gpio_ops = { modem_gpio_read, modem_gpio_write };

/*
 * The host's ports forwarded to the guest are `f`'s (the ones that were, taken away): what's in place, and why not
 * what isn't, is said at the terminal and, if the menu is up, in it
 */
static unsigned forwards_set(struct machine *m, const struct net_forward *f, unsigned count)
{
	char err[300];
	unsigned in = net_forwards_set(&m->net, f, count, err, sizeof err);
	if (count) {
		for (unsigned k = 0; k < count; k++)
			printf("net: %s port %u of %s to the Mac's port %u\n", f[k].udp ? "udp" : "tcp", f[k].host_port,
			       f[k].address == 0 ? "every address" : f[k].address == 0x7F000001 ? "this computer" : "the host",
			       f[k].guest_port);
		printf("net: %u of %u forwarded port%s in place\n", in, count, count == 1 ? "" : "s");
	}
	if (err[0])
		fprintf(stderr, "net: %s\n", err);
	snprintf(m->forward_why, sizeof m->forward_why, "%s", err);
	return in;
}

/*
 * The Mac's serial port is the SCC's channel B, which on the iMac is the infrared port's: a host serial device (or a
 * pseudo-terminal Blue makes) behind it, in real time. The SCC paces the characters in guest time; the device is set
 * to what Mac OS programs, and its modem lines go both ways (see serial.h).
 */
static void scc_to_serial(void *ctx, uint8_t byte, uint64_t tb)
{
	struct machine *m = ctx;
	(void)tb;
	if (m->imagewriter_on) {
		if (imagewriter_send(&m->imagewriter, byte))
			scc_rx_ready(&m->scc, SCC_B);
		return;
	}
	serial_send(&m->serial, byte);
}

static int serial_to_scc(void *ctx, uint64_t tb)
{
	struct machine *m = ctx;
	(void)tb;
	return m->imagewriter_on ? imagewriter_recv(&m->imagewriter) : serial_recv(&m->serial);
}

static void scc_lines_to_serial(void *ctx, bool dtr, bool rts, uint64_t tb)
{
	struct machine *m = ctx;
	(void)tb;
	if (m->imagewriter_on) {
		if (!dtr) {
			if (m->imagewriter.len || m->imagewriter.failed)
				printer_imagewriter(&m->printer, &m->imagewriter);
			imagewriter_reset(&m->imagewriter);
		}
		return;
	}
	serial_set_lines(&m->serial, dtr, rts);
}

/* Attaches the port, and opens the host's device unless it's open already (a restart keeps it: a pty keeps its name) */
static void serial_setup(struct machine *m, const struct nk_boot_options *opt)
{
	scc_attach(&m->scc, SCC_B, &(struct scc_port){ scc_to_serial, serial_to_scc, scc_lines_to_serial, m });
	m->serial_why[0] = '\0';
	m->imagewriter_on = !strcasecmp(opt->serial, SERIAL_IMAGEWRITER);
	if (m->imagewriter_on) {
		serial_close(&m->serial);
		printf("serial: ImageWriter on the printer port (Faster or Best, Automatic feed)\n");
		return;
	}
	if (serial_is_open(&m->serial) && !strcmp(m->serial_spec, opt->serial)) {
		serial_set_lines(&m->serial, false, false);     /* (the Mac is new: its lines are low, and it sets its format when it opens the port) */
		m->serial.formatted = false;
		m->serial.lines_changed = true;
		return;
	}
	char err[300];
	if (serial_open(&m->serial, opt->serial, err, sizeof err)) {
		say(m->serial_spec, sizeof m->serial_spec, "%s", opt->serial);
		if (m->serial.pty)
			printf("serial: the Mac's serial port is the pseudo-terminal %s\n", m->serial.path);
		else
			printf("serial: the Mac's serial port is %s\n", m->serial.path);
	} else {
		m->serial_spec[0] = '\0';
		fprintf(stderr, "serial: %s\n", err);
		say(m->serial_why, sizeof m->serial_why, "%s", err);
	}
}

/* Services the host's side: what Mac OS programmed is put on the device, what it sent is written, what came is the SCC's */
static void serial_step(struct machine *m)
{
	struct serial *s = &m->serial;
	const struct scc_channel *c = &m->scc.ch[SCC_B];
	if ((c->wr[3] & 0x01) || (c->wr[5] & 0x08)) {           /* (the driver has opened the port: its receiver or transmitter is on) */
		const struct scc_format f = scc_format(&m->scc, SCC_B);
		serial_set_format(s, &(struct serial_format){ f.rate, f.data, (enum serial_parity)f.parity, f.stop });
	}
	if (serial_poll(s) || s->in_count)
		scc_rx_ready(&m->scc, SCC_B);
	if (serial_lines_changed(s))
		scc_set_inputs(&m->scc, SCC_B, s->dcd, s->cts);
	if (s->lost) {
		s->lost = false;
		fprintf(stderr, "serial: %s\n", s->error);
		say(m->serial_why, sizeof m->serial_why, "%s", s->error);
		if (m->conf)
			say(m->conf->news, sizeof m->conf->news, "%s", s->error);
	}
}

static void modem_setup(struct machine *m, const struct nk_boot_options *opt)
{
	m->modem.log = getenv("BLUE_LOG_MODEM") != NULL;
	m->modem.book = &m->phonebook;
	m->modem.line = (struct modem_line){ far_dial, far_answer, far_send, far_hangup, m };
	m->modem.dte = (struct modem_dte){ modem_ready, modem_lines_to_scc, m };
	scc_attach(&m->scc, SCC_A, &(struct scc_port){ scc_to_modem, modem_to_scc, scc_lines_to_modem, m });
	modem_init(&m->modem, TIMEBASE_HZ);
	modemnet_init(&m->modemnet, &m->modem);
	m->modemnet.log = m->modem.log;
	mmio_add(&m->bus, MODEM_GPIO_BASE, MEM_PAGE_SIZE, &modem_gpio_ops, m, "modem gpio");
	if (opt->modem_listen && m->realtime) {
		char err[300];
		if (modemnet_listen(&m->modemnet, opt->modem_listen, err, sizeof err))
			printf("modem: listening for calls on %s\n", m->modemnet.listening);
		else
			fprintf(stderr, "modem: can't listen for calls: %s\n", err);
	}
}

/* --modem-phonebook's file: nonzero (and why, said) if it can't be read */
static int modem_load_phonebook(struct modem_phonebook *pb, const char *path)
{
	FILE *f = fopen(path, "r");
	char *text = NULL, err[200];
	size_t len = 0;
	if (f) {
		fseek(f, 0, SEEK_END);
		long size = ftell(f);
		fseek(f, 0, SEEK_SET);
		text = size >= 0 && size < (1 << 20) ? malloc((size_t)size + 1) : NULL;
		if (text) {
			len = fread(text, 1, (size_t)size, f);
			text[len] = '\0';
		}
		fclose(f);
	}
	if (!text) {
		fprintf(stderr, "%s: can't be read\n", path);
		return -1;
	}
	int n = modem_phonebook_parse(pb, text, err, sizeof err);
	free(text);
	if (n < 0) {
		fprintf(stderr, "%s: %s\n", path, err);
		return -1;
	}
	printf("modem: %d number%s in the phonebook\n", n, n == 1 ? "" : "s");
	return 0;
}

/* The input script's modem commands: its own far end, for reproducible runs */
static int modem_text(const char *in, uint8_t *out, size_t size)
{
	size_t n = 0;
	for (; *in && n < size; in++) {
		unsigned v;
		if (*in == '\\' && (in[1] == 'r' || in[1] == 'n' || in[1] == '\\')) {
			in++;
			out[n++] = *in == 'r' ? '\r' : *in == 'n' ? '\n' : '\\';
		} else if (*in == '\\' && in[1] == 'x' && sscanf(in + 2, "%2x", &v) == 1) {
			out[n++] = (uint8_t)v;
			in += isxdigit((unsigned char)in[3]) ? 3 : 2;
		} else {
			out[n++] = (uint8_t)*in;
		}
	}
	return (int)n;
}

static void modem_script(struct machine *m, int what, const char *arg)
{
	struct modem *mo = &m->modem;
	update_device_time(m);
	switch (what) {
	case 1:                                 /* ring: the script's far end calls */
		if (mo->call != MODEM_IDLE) {
			printf("modem: the script's call finds the line busy\n");
			break;
		}
		m->modem_far = MODEM_FAR_RINGING;
		modem_incoming(mo, "the input script");
		break;
	case 2:                                 /* pickup: it answers the next call dialled */
		m->modem_pickup = true;
		break;
	case 3: {                               /* recv TEXT: it sends that */
		uint8_t data[256];
		int n = modem_text(arg, data, sizeof data);
		if (mo->call != MODEM_CONNECTED || (size_t)n > modem_room(mo))
			printf("modem: the far end's text goes nowhere (no call, or the modem's in command mode)\n");
		else
			modem_received(mo, data, (size_t)n);
		break;
	}
	case 4:                                 /* hangup: the far end hangs up */
		if (m->modem_far != MODEM_FAR_NONE) {
			far_end_got(m);
			m->modem_far = MODEM_FAR_NONE;
		} else {
			modemnet_hangup(&m->modemnet);
		}
		modem_far_hangup(mo);
		break;
	default:
		fprintf(stderr, "input script: modem ring, modem pickup, modem recv TEXT or modem hangup\n");
		break;
	}
	m->dev_dirty = true;
}

/* What the menu shows of the modem */
static void modem_state(struct machine *m)
{
	char text[400] = "", state[300];
	if (!m->display)
		return;
	if (m->modem_on) {
		modem_state_text(&m->modem, state, sizeof state);
		if (m->modem.call != MODEM_IDLE || !m->modemnet.listening[0])
			snprintf(text, sizeof text, "Modem: %s", state);
		else
			snprintf(text, sizeof text, "Modem: idle, listening for calls on %s", m->modemnet.listening);
	}
	display_modem_state(m->display, m->modem_on ? text : NULL, m->modem_on && m->modem.call != MODEM_IDLE);
}

/* What went in the floppy drive */
static void floppy_said(const struct disk *d)
{
	printf("floppy: %s in the drive (%lluK%s%s, %s%s)\n", d->media_path,
	       (unsigned long long)(d->image.data_size >> 10),
	       d->image.kind == FLOPPY_DC42 ? " Disk Copy 4.2 image" : d->image.kind == FLOPPY_PACKED ? " " : "",
	       d->image.kind == FLOPPY_PACKED ? d->image.format : "", d->image.volume, d->read_only ? ", locked" : "");
	if (d->image.kind == FLOPPY_DC42 && !d->image.checksums_ok)
		printf("floppy: %s: its Disk Copy checksums don't match what's in it (it may be damaged)\n",
		       d->media_path);
}

/*
 * The startup disk's System file's resource fork (into `found`; false if
 * there's none): the drive the ROM file came from, else the first with a
 * System Folder.
 */
static bool startup_system(const struct machine *m, const struct nk_boot_options *opt, struct hfsread_found *found)
{
	enum { TYPE_ZSYS = 0x7A737973 };
	for (unsigned k = 0; k < opt->disks && k < m->disks; k++) {
		bool chosen = opt->rom_from_disk && opt->rom_disk < m->disks;
		unsigned d = chosen ? opt->rom_disk : k;
		for (unsigned p = 0; p < m->disk[d].partitions; p++) {
			if (chosen && p != opt->rom_part)
				continue;
			char err[200];
			if (opt->disk[d] && hfsread_system_rsrc_in(opt->disk[d], m->disk[d].part[p].map_entry, TYPE_ZSYS,
								   found, err, sizeof err) == 1)
				return true;
		}
		if (chosen)
			break;
	}
	return false;
}

/* The wrappers of new HFS+ disks (no System Folder yet) given the startup disk's System file, for Mac OS's installer */
static void fill_wrappers(struct machine *m, const struct hfsread_found *system)
{
	for (unsigned k = 0; k < m->disks; k++) {
		struct disk *d = &m->disk[k];
		for (unsigned p = 0; p < d->partitions && d->fd >= 0 && !d->read_only && !d->removable; p++)
			if (disk_wrapper_fill(d->fd, d->part[p].offset, d->part[p].size, system->data, system->size) > 0)
				printf("disk %u: %s: its HFS wrapper given the startup disk's System file, as Mac OS's "
				       "installer expects of a new disk\n", k, d->path);
	}
}

/* Only use System 7.1.2's LAP Manager if the guest has the EtherTalk
 * extension. Otherwise it falls back to LocalTalk on a missing port. */
static bool has_ethertalk(const struct disk *d)
{
	for (unsigned i = 0; i < d->partitions; i++) {
		struct disk_reader reader = { d, i };
		struct hfsread_volume v;
		struct hfsread_file ext, file;
		if (!disk_bootable(d, i) || hfsread_open_with(&v, disk_read, &reader, d->part[i].size) || !v.blessed)
			continue;
		if (hfsread_lookup(&v, v.blessed, "Extensions", &ext) != 1 || !ext.folder ||
		    hfsread_lookup(&v, ext.id, "EtherTalk Phase 2", &file) != 1 ||
		    file.type != 0x61646576 || file.creator != 0x65743230 || /* adev/et20 */
		    !file.rsrc.size || file.rsrc.size > 1024 * 1024)
			return false;
		/* A compressed installer file or a file without atlk 10 can't
		 * service that port. Don't switch the startup selection to it. */
		uint8_t *fork = malloc(file.rsrc.size);
		struct rsrc r;
		bool found = fork && !hfsread_read(&v, &file.rsrc, 0, fork, file.rsrc.size) &&
			     !rsrc_find(fork, file.rsrc.size, 0x61746C6B, 0, &r) && r.id == 10 && r.len;
		free(fork);
		return found;
	}
	return false;
}

/* The guest's Ethernet has the host's network behind it: bridged, or behind NAT with the virtual printer */
static void net_started(struct net *n, void *ctx)
{
	struct machine *m = ctx;
	const struct nk_boot_options *opt = m->net_opt;
	const uint8_t *a = n->mac;
	if (n->bridged[0])
		printf("net: Ethernet bridged to %s (Mac OS is %02x:%02x:%02x:%02x:%02x:%02x there; no virtual "
		       "printer)\n", n->bridged, a[0], a[1], a[2], a[3], a[4], a[5]);
	else if (n->backend)
		printf("net: Ethernet behind NAT (DHCP 10.0.2.15, gateway 10.0.2.2, DNS 10.0.2.3)\n");
	if (n->backend && !n->bridged[0] && !opt->no_printer) {
		char folder[PRINTER_PATH], why[300];
		printer_default_folder(folder, sizeof folder);
		if (printer_start(&m->printer, n, folder, why, sizeof why))
			printf("printer: a printer at " PRINTER_ADDRESS_TEXT " for Mac OS to print to over LPR (queue \"" PRINTER_QUEUE
			       "\"); jobs are kept in %s\n", folder);
		else
			fprintf(stderr, "printer: %s\n", why);
	}
	if (opt->forwards)
		forwards_set(m, opt->forward, opt->forwards);
}

static int setup_machine(struct machine *m, const struct nk_boot_options *opt)
{
	const struct nk_config *ci = &m->ci;
	m->pvr = opt->g4 ? PPC_PVR_7400 : PPC_PVR_750;

	if (mem_init(&m->mem)) {
		fprintf(stderr, "cannot reserve the guest address space\n");
		return -1;
	}

	/* RAM: logical = physical, starting at 0 */
	mem_map(&m->mem, 0, m->ram_size, MEM_RWX);

	struct nk_region regions[NK_MAX_REGIONS];
	int n = nk_user_regions(m->rom, ci, regions, NK_MAX_REGIONS);
	for (int k = 0; k < n; k++) {
		const struct nk_region *r = &regions[k];
		switch (r->kind) {
		case NK_REGION_ROM:
			mem_load(&m->mem, r->logical, m->rom->image + r->rom_offset, r->size);
			mem_map(&m->mem, r->logical, r->size, MEM_RX);
			break;
		case NK_REGION_INFO_RECORD:     /* user-writable view (e.g. HWInfo.CompletedInts) */
			mem_map(&m->mem, r->logical, r->size, MEM_RW);
			break;
		case NK_REGION_KERNEL_DATA:
			mem_map(&m->mem, r->logical, r->size, MEM_R);
			break;
		case NK_REGION_EMULATOR_DATA:
			mem_map(&m->mem, r->logical, r->size, MEM_RW);
			break;
		case NK_REGION_IO:
			/* left unmapped: accesses show up as DSI exits */
			break;
		case NK_REGION_PHYS:
			if (r->logical == ci->la_open_firmware && r->size == BOOTINFO_SIZE) {
				/* where the Trampoline leaves its tables; ours go here too */
				mem_map(&m->mem, r->logical, r->size, MEM_RW);
			} else if (r->physical >= ROM_PHYS_BASE && r->physical - ROM_PHYS_BASE < ROM_IMAGE_SIZE &&
				   r->size <= ROM_IMAGE_SIZE - (r->physical - ROM_PHYS_BASE)) {
				/* a view of the ROM through its physical copy */
				mem_load(&m->mem, r->logical, m->rom->image + (r->physical - ROM_PHYS_BASE), r->size);
				mem_map(&m->mem, r->logical, r->size, MEM_RX);
			}
			break;
		}
	}

	/* Display: framebuffer RAM and the driver Mac OS finds in the device tree */
	memset(mem_ptr(&m->mem, FB_BASE), 0, FB_SIZE);
	mem_map(&m->mem, FB_BASE, FB_SIZE, MEM_RW);
	video_init(&m->video, &m->mem, FB_BASE, FB_SIZE, TIMEBASE_HZ);
	helper_init(&m->helper);
	seamless_init(&m->seamless);
	m->helper.log_wheel = getenv("BLUE_LOG_WHEEL") != NULL;
	isp_init(&m->isp, TIMEBASE_HZ);
	m->isp.log = getenv("BLUE_LOG_PADS") != NULL;
	clip_guest_reset(&m->clip);
	rave_init(&m->rave, &m->mem);
	m->rave.gpu = m->gpu;
	m->rave.log = getenv("BLUE_LOG_RAVE") != NULL;
	m->rave.fps = getenv("BLUE_RAVE_FPS") != NULL;
	opengl_init(&m->opengl, &m->mem);
	m->opengl.gpu = opt->old_world ? NULL : m->gpu;
	m->opengl.video = &m->video;
	m->opengl.log = getenv("BLUE_LOG_GL") != NULL;
	m->opengl.fps = getenv("BLUE_GL_FPS") != NULL;
	gltest_init(&m->gltest);
	if (getenv("BLUE_PERF") && !m->perf_on) {
		m->perf_on = perf_open(&m->perf);
		if (!m->perf_on)
			fprintf(stderr, "BLUE_PERF: no processor counters here\n");
	}
	m->video.log = opt->log_hostcalls;

	size_t disk_ndrv_size[NK_MAX_DISKS] = { 0 };
	bool parcels = m->rom->format == ROM_FORMAT_PARCELS;
	bool boot = false;
	unsigned boot_disk = 0, boot_map_entry = 0;
	unsigned prepared = NK_MAX_DISKS;
	if (opt->old_world) {
		char message[512];
		int rc = oldworld_start(opt, &m->early, m->disk, &m->mem, message, sizeof message);
		fprintf(stderr, "%s\n", message);
		if (rc != 1)
			return -1;
		prepared = m->early.drive;
		m->seamless.early = true;
		m->helper.early_version = m->early.version;
	}
	m->usb_allowed = oldworld_usb(opt->old_world, m->early.version);
	m->throttle_mhz = opt->realtime ? opt->throttle_mhz : 0;
	m->throttle_due = m->throttle_fraction = 0;
	m->video.hw_cursor = opt->window && opt->realtime && oldworld_cursor(opt, &m->early, m->modem_on);
	size_t ndrv_size = video_build_ndrv(&m->video, m->display_ndrv, sizeof m->display_ndrv, HOSTCALL_VIDEO_DRIVER);
	for (unsigned k = 0; k < opt->disks + (opt->share != NULL) && k < NK_MAX_DISKS; k++) {
		struct disk *d = &m->disk[k];
		bool swap = k < opt->disks && opt->cdrom[k] && m->cd_swap;
		if (k == opt->disks && m->share_swap)
			disk_open_removable(d, &m->mem, share_disk(opt->share));
		else if (k != prepared && (swap ? disk_open_cdrom(d, &m->mem, m->cd_path[k][0] ? m->cd_path[k] : NULL) :
			 k < opt->disks ? disk_open(d, &m->mem, opt->disk[k], opt->cdrom[k], opt->cdrom[k]) :
					  disk_open_backend(d, &m->mem, share_disk(opt->share)))) {
			if (prepared < NK_MAX_DISKS && prepared > k)
				disk_close(&m->disk[prepared]);
			return -1;
		}
		m->disks = k + 1;
		d->log = opt->log_hostcalls;
		d->boot_gestalt = parcels;
		d->fixed_icon = m->early.version && m->early.version < 0x800 && k < opt->disks &&
				!opt->cdrom[k] && !(opt->boot_floppy && k == prepared);
		d->unit = disk_devfn(k) >> 3;
		disk_ndrv_size[k] = disk_build_ndrv(d, m->disk_ndrv[k], sizeof m->disk_ndrv[k],
						    HOSTCALL_DISK_DRIVER + k);
		if (d->removable && !d->media)
			printf("disk %u: %s, empty\n", k, d->cdrom ? "a CD-ROM drive" : "the shared folder's drive");
		for (unsigned p = 0; p < d->partitions && (d->media || !d->removable); p++) {
			printf("disk %u: %s%s, %llu MB at %llu%s%s\n", k, d->path,
			       d->removable && d->cdrom ? " (a CD: read-only, ejectable)" :
			       d->backend && !d->cdrom && !d->packed ? (d->removable ? " (shared folder, ejectable)" :
										" (shared folder)") :
			       d->read_only ? " (read-only)" : "",
			       (unsigned long long)(d->part[p].size >> 20),
			       (unsigned long long)d->part[p].offset, d->part[p].name[0] ? ", partition " : "",
			       d->part[p].name);
			if (parcels && !boot && disk_bootable(d, p)) {  /* (where Open Firmware would boot from) */
				boot = true;
				boot_disk = k;
				boot_map_entry = d->part[p].map_entry;
			}
		}
	}
	for (unsigned k = 0; k < m->disks; k++) {
		const struct cdimage *c = m->disk[k].disc;
		unsigned audio = 0;
		for (unsigned t = 0; c && t < c->tracks; t++)
			audio += !c->track[t].mode;
		if (audio)
			printf("disk %u: %u tracks, %u of them audio%s\n", k, c->tracks, audio,
			       c->data < 0 ? " (no data: Mac OS reads its tracks with Audio CD Access)" : "");
	}
	/* Open Firmware boots from where it found the ROM file */
	if (parcels && opt->rom_from_disk && opt->rom_disk < m->disks &&
	    disk_bootable(&m->disk[opt->rom_disk], opt->rom_part)) {
		boot = true;
		boot_disk = opt->rom_disk;
		boot_map_entry = m->disk[opt->rom_disk].part[opt->rom_part].map_entry;
	}

	/* The floppy drive, with the image that was in it (never a startup disk: see disk.h) */
	size_t floppy_ndrv_size = 0;
	/* With neither a modem nor a second drive, 7.1.2's CHRP startup
	 * crashes on a clean restart. Supply the usual empty floppy drive. */
	if (opt->floppies || opt->floppy_drive || (m->early.version == 0x712 && !m->modem_on && m->disks == 1)) {
		char why[512];
		m->has_floppy = true;
		disk_open_floppy(&m->floppy, &m->mem);
		m->floppy.log = opt->log_hostcalls;
		floppy_ndrv_size = disk_build_ndrv(&m->floppy, m->floppy_ndrv, sizeof m->floppy_ndrv,
						   HOSTCALL_FLOPPY_DRIVER);
		if (m->floppy_path[0] && disk_insert(&m->floppy, m->floppy_path, why, sizeof why))
			fprintf(stderr, "floppy: %s: %s\n", m->floppy_path, why);
		else if (m->floppy_path[0])
			floppy_said(&m->floppy);
	}
	m->drives.floppy = m->has_floppy ? &m->floppy : NULL;
	for (unsigned k = 0; k < m->disks && m->drives.cds < DRIVES_MAX_CDS; k++)
		if (m->disk[k].removable && m->disk[k].cdrom)
			m->drives.cd[m->drives.cds++] = &m->disk[k];
	if (opt->share && m->share_swap) {
		m->drives.share = &m->disk[opt->disks];
		m->drives.folder = opt->share;
	}

	/*
	 * NVRAM, before the tree. ROM files with parcels get Open Firmware's
	 * variables there too (boot-device, which the Startup Disk control panel
	 * sets: see ofnvram.h), in a partition Blue makes the first time, and
	 * its settings in the tree: when NVRAM is kept (--nvram) or someone can
	 * choose (real time). Mac OS reads them at startup, so other runs (in
	 * instruction time, without --nvram) are as they were without.
	 */
	rtas_init(&m->rtas);
	if (m->kept_nvram) {
		memcpy(m->rtas.nvram, m->kept_nvram, sizeof m->rtas.nvram);
	} else if (opt->nvram && rtas_nvram_load(&m->rtas, opt->nvram) < 0) {
		fprintf(stderr, "%s: not a %u-byte NVRAM image\n", opt->nvram, RTAS_NVRAM_SIZE);
		return -1;
	}
	bool settings = parcels && (opt->nvram || opt->realtime);
	char boot_device[OFNVRAM_VALUE_MAX];
	if (settings)
		ofnvram_format(m->rtas.nvram, RTAS_NVRAM_SIZE);
	bool have_boot_device = settings && ofnvram_get(m->rtas.nvram, RTAS_NVRAM_SIZE, "boot-device", boot_device,
							sizeof boot_device);

	static const uint8_t mac[6] = { 0x52, 0x54, 0x00, 0x12, 0x34, 0x56 };   /* (locally administered) */
	net_init(&m->net, &m->mem, mac, TIMEBASE_HZ);
	m->net.log = getenv("BLUE_LOG_NET") != NULL;
	size_t lanlib_size = net_build_lanlib(&m->net, m->lanlib, sizeof m->lanlib);
	const bool want_net = (opt->realtime && !opt->no_net) || getenv("BLUE_NET");
	m->net_opt = opt;
	m->net.started = net_started;
	m->net.started_ctx = m;
	if (want_net && net_start(&m->net)) {
		if (!m->net.pending[0])
			net_started(&m->net, m);
	} else if (!want_net) {
		snprintf(m->net_why, sizeof m->net_why, opt->no_net ? "The network is off for this Mac (Settings, or --no-net)." :
			 "The network is there in real time only (the window's).");
	} else if (net_available(m->net_why, sizeof m->net_why)) {
		snprintf(m->net_why, sizeof m->net_why, "libslirp wouldn't start.");     /* (else it said why) */
	}

	struct hfsread_found startup;
	if (!opt->old_world && startup_system(m, opt, &startup)) {
		fill_wrappers(m, &startup);
		free(startup.data);
	}
	struct bootinfo_machine hw = {
		.old_world = opt->old_world,
		.startup_cd = opt->old_world && opt->cdrom[m->early.drive],
		.early_version = m->early.version,
		.ram_size = m->ram_size,
		.pvr = m->pvr,
		.cpu_hz = CPU_HZ,
		.bus_hz = BUS_HZ,
		.timebase_hz = TIMEBASE_HZ,
		.fb_base = FB_BASE,
		.fb_size = FB_SIZE,
		.fb_width = video_width(&m->video),
		.fb_height = video_height(&m->video),
		.fb_depth = video_bpp(&m->video),
		.fb_row_bytes = video_row_bytes(&m->video),
		.display_ndrv = m->display_ndrv,
		.display_ndrv_size = ndrv_size,
		.disks = m->disks,
		.lanlib = m->lanlib,
		.lanlib_size = lanlib_size,
		.parcels = parcels ? &m->rom->parcels : NULL,
		.interrupt_index = rom_interrupt_index(m->rom),
		.boot = boot,
		.boot_disk = boot_disk,
		.boot_map_entry = boot_map_entry,
		.settings = settings,
		.boot_device = have_boot_device && !opt->boot_floppy ? boot_device : NULL,
		/* (a ROM file without parcels has its Start Manager take the first drive that works: the chosen one) */
		.first_disk = !parcels && opt->rom_from_disk && opt->rom_chosen ? opt->rom_disk : 0,
		.escc = m->modem_on || m->serial_on,
		.modem = m->modem_on,
	};
	memcpy(hw.mac, m->net.mac, 6);         /* (net_start() made it the interface's, bridged) */
	for (unsigned k = 0; k < m->disks; k++) {
		hw.disk_ndrv[k] = m->disk_ndrv[k];
		hw.disk_ndrv_size[k] = disk_ndrv_size[k];
	}
	hw.floppy_ndrv = m->floppy_ndrv;
	hw.floppy_ndrv_size = floppy_ndrv_size;
	if (!ndrv_size || (m->has_floppy && !floppy_ndrv_size) || bootinfo_build(&m->mem, &m->bootinfo, &hw))
		return -1;
	if (hw.parcels)
		printf("rom: %u parcels, %u device-tree properties from them (tree %u KB)\n", hw.parcels->count,
		       m->bootinfo.parcel_props, m->bootinfo.device_tree_size >> 10);
	bootinfo_level_masks(m->level_mask, hw.escc);
	m->clock = (struct guest_clock){ opt->fixed_time, &m->cpu.tb, TIMEBASE_HZ };
	m->rtas.clock = &m->clock;

	/* Devices (HAL side of the I/O the ROM was told about) */
	macio_init(&m->macio);
	via_init(&m->via);
	cuda_init(&m->cuda, &m->via);
	if (opt->keyboard)
		adb_keyboard(&m->cuda.adb, opt->keyboard);
	m->cuda.adb.shared_sides = opt->old_world;
	m->cuda.clock = &m->clock;
	mmio_add(&m->bus, MACIO_BASE, MACIO_PAGE_SIZE, &macio_mmio_ops, &m->macio, "mac-io");
	mmio_add(&m->bus, MACIO_VIA1, VIA_SIZE, &via_mmio_ops, &m->via, "via1");
	mmio_pure_reads(&m->bus, via_pure_read);
	scc_init(&m->scc, TIMEBASE_HZ);
	m->scc.log = getenv("BLUE_LOG_SERIAL") != NULL;
	mmio_add(&m->bus, MACIO_SCC, SCC_SIZE, &scc_mmio_ops, &m->scc, "scc");
	dbdma_init(&m->dbdma, &m->mem, m->ram_size);
	m->dbdma.bus = &m->bus;
	m->dbdma.interrupt = dma_interrupt;
	m->dbdma.interrupt_ctx = &m->macio;
	mmio_add(&m->bus, MACIO_DBDMA, DBDMA_SIZE, &dbdma_mmio_ops, &m->dbdma, "dbdma");
	scc_dma(&m->scc, &m->dbdma);
	/* Classic networking also looks up .ENET0, without consulting the
	 * device tree. Keep 7.1.2's firmware layout and installer CDs intact. */
	m->net.mace.classic = hw.old_world && !hw.startup_cd && hw.early_version == 0x712;
	m->net.mace.ethertalk = m->net.mace.classic && has_ethertalk(&m->disk[m->early.drive]);
	if (bootinfo_mace(&hw) || m->net.mace.classic) {
		m->net.mace.enabled = true;
		mmio_add(&m->bus, MACIO_ENET, 0x1000, &mace_mmio_ops, &m->net, "mace");
	}
	if (m->modem_on)
		modem_setup(m, opt);
	if (m->serial_on)
		serial_setup(m, opt);
	burgundy_init(&m->sound, &m->dbdma, TIMEBASE_HZ);
	m->sound.awacs = bootinfo_awacs(&hw);
	m->sound.s7.enabled = opt->old_world && sound7_supported(m->early.version);
	m->sound.log = getenv("BLUE_LOG_SOUND") != NULL;
	m->audio_log = getenv("BLUE_LOG_AUDIO") != NULL;
	m->pads_log = getenv("BLUE_LOG_PADS") != NULL;
	m->window_profile = getenv("BLUE_WINDOW_PROFILE") != NULL;
	m->window_compare = getenv("BLUE_WINDOW_COMPARE") != NULL;
	/*
	 * The codec's status says it's valid, as a running codec's does. Mac
	 * OS's sound plug-in polls for it after setting the codec up, and
	 * without it gives up only after a thousand polls (2 s of guest time
	 * at startup for 9.1, more for 9.2.2's two plug-ins, and more again in
	 * real time with fast start).
	 */
	m->sound.valid = true;
	m->sound.sink = play_sound;
	m->sound.sink_ctx = m;
	m->sound.input = (struct burgundy_input){ cd_input_run, cd_input_pull, cd_input_active, m };
	m->sound.mic = (struct burgundy_input){ NULL, mic_input_pull, NULL, m };
	if (!m->wav && getenv("BLUE_SOUND_WAV") && (m->wav = fopen(getenv("BLUE_SOUND_WAV"), "wb"))) {
		uint8_t h[44];
		wav_header(h, 0, 44100);
		fwrite(h, 1, sizeof h, m->wav);
	}
	if (!m->in_wav && getenv("BLUE_SOUND_IN_WAV") && (m->in_wav = fopen(getenv("BLUE_SOUND_IN_WAV"), "wb"))) {
		uint8_t h[44];
		wav_header(h, 0, 44100);
		fwrite(h, 1, sizeof h, m->in_wav);
	}
	if (m->in_wav)
		m->sound.recorded = recorded_sound;
	mmio_add(&m->bus, MACIO_SOUND, BURGUNDY_SIZE, &burgundy_mmio_ops, &m->sound, "sound");
	ohci_init(&m->ohci, &m->mem);
	m->ohci.log = getenv("BLUE_LOG_USB") ? (atoi(getenv("BLUE_LOG_USB")) > 1 ? 2 : 1) : 0;
	mmio_add(&m->bus, USB_BASE, OHCI_SIZE, &ohci_mmio_ops, &m->ohci, "usb");
	mmio_pure_reads(&m->bus, ohci_pure_read);

	/* PCI configuration space: the functions the device tree lists */
	pci_init(&m->pci);
	m->pci.log = getenv("BLUE_LOG_PCI") != NULL;
	pci_add(&m->pci, 0x00, PCI_VENDOR_MOTOROLA, PCI_DEVICE_GRACKLE, PCI_CLASS_HOST_BRIDGE, 0x40, 0, 0);
	_Static_assert(PCI_MAX_FUNCTIONS >= NK_MAX_DISKS + 5, "room for host bridge, display, floppy, USB and Mac I/O");
	pci_add(&m->pci, PCI_DEVFN_DISPLAY, PCI_VENDOR_BLUE, PCI_DEVICE_DISPLAY, PCI_CLASS_DISPLAY, 1, FB_BASE, FB_SIZE);
	for (unsigned k = 0; k < m->disks; k++)
		pci_add(&m->pci, (uint8_t)disk_devfn(k), PCI_VENDOR_BLUE, PCI_DEVICE_DISK, PCI_CLASS_DISK, 1, 0, 0);
	if (m->has_floppy)
		pci_add(&m->pci, PCI_DEVFN_FLOPPY, PCI_VENDOR_BLUE, PCI_DEVICE_FLOPPY, PCI_CLASS_DISK, 1, 0, 0);
	pci_add(&m->pci, PCI_DEVFN_USB, OHCI_PCI_VENDOR, OHCI_PCI_DEVICE, OHCI_PCI_CLASS, OHCI_PCI_REVISION, USB_BASE, OHCI_SIZE);
	pci_add(&m->pci, PCI_DEVFN_MACIO, PCI_VENDOR_APPLE, PCI_DEVICE_HEATHROW, PCI_CLASS_MACIO, 0, MACIO_BASE, MACIO_SIZE);
	mmio_add(&m->bus, PCI_CONFIG_ADDR, PCI_CONFIG_SIZE, &pci_addr_mmio_ops, &m->pci, "pci config address");
	mmio_add(&m->bus, PCI_CONFIG_DATA, PCI_CONFIG_SIZE, &pci_data_mmio_ops, &m->pci, "pci config data");
	m->rtas.pci = &m->pci;
	m->mp_kernel = m->rom->format == ROM_FORMAT_PARCELS;
	if (m->mp_kernel) {
		nvram_init(&m->nvram, m->rtas.nvram, RTAS_NVRAM_SIZE);
		mmio_add(&m->bus, MACIO_NVRAM, MACIO_NVRAM_SIZE, &nvram_mmio_ops, &m->nvram, "nvram");
		/*
		 * The floppy controller's cell (SWIM3), with no drive on the iMac.
		 * Mac OS 9.2.2's clock task ('accu') reads mac-io +0x15038, where
		 * KeyLargo has a counter to measure the timebase's drift by; with
		 * zeros it finds the counter stopped and corrects nothing.
		 */
		mmio_add(&m->bus, MACIO_SWIM3, MACIO_SWIM3_SIZE, &empty_cell_ops, NULL, "swim3");
		m->mp.log = getenv("BLUE_LOG_MP") != NULL;
		mp_init(&m->mp, TIMEBASE_HZ);
		/* the areas a NanoKernel 2 makes from the page map: Mac OS's RAM, then the rest */
		struct nk_region regions[NK_MAX_REGIONS];
		int n = nk_user_regions(m->rom, &m->ci, regions, NK_MAX_REGIONS);
		mp_add_area(&m->mp, 0, m->ram_size, MP_AREA_READ_WRITE, true);
		for (int k = 0; k < n; k++)
			mp_add_area(&m->mp, regions[k].logical, regions[k].size,
				    (regions[k].writable ? MP_AREA_READ_WRITE : MP_AREA_READ_ONLY) |
				    (regions[k].kind == NK_REGION_IO ? MP_AREA_IO : 0), false);
		/* a new task's entry point returns into the kernel's data page, which can't run: that ends it (see nk_boot()) */
		m->mp.task_return = ci->la_kernel_data;
		m->mp.emulator_data = mem_ptr(&m->mem, ci->la_emulator_data);
		m->mp.ecb = ci->ecb_offset;
		/*
		 * NanoKernel 2 starts its free page list with 18 pages and one per 8 MB
		 * of RAM, from outside Mac OS's (for its own pool, and the page
		 * ager's reserve). Blue's kernel needs none of them.
		 */
		m->mp.free_pages = 18 + (m->ram_size >> MEM_PAGE_SHIFT) / 2048;
	}
	init_info_records(m);
	kdp_sync(m);

	/* Low memory: zero the first 8 KB, then apply ConfigInfo's address/value list */
	memset(mem_ptr(&m->mem, 0), 0, 0x2000);
	for (uint32_t o = ci->mac_lowmem_init_offset; NK_CONFIGINFO_OFFSET + o + 8 <= ROM_IMAGE_SIZE; o += 8) {
		uint32_t addr = ci32(m->rom, o);
		if (addr == 0)
			break;
		if (addr + 4 <= m->ram_size)
			mem_w32(&m->mem, addr, ci32(m->rom, o + 4));
	}
	/* The Trampoline points the VIA low-memory global at this machine's VIA1. */
	mem_w32(&m->mem, LOWMEM_VIA, MACIO_VIA1);
	fill_page_holes(m);

	/* EmulatorData: bootstrap version string and the emulator's context block,
	 * prepared as if returning from an exception into the emulator's entry point */
	uint32_t edp = ci->la_emulator_data;
	uint32_t ecb = edp + ci->ecb_offset;
	uint32_t entry = ci->la_emulator_code + ci->emulator_entry_offset;
	uint32_t traps = ci->la_emulator_code + ci->kernel_trap_table_offset;

	mem_load(&m->mem, edp + ci->boot_version_offset,
		 m->rom->image + NK_CONFIGINFO_OFFSET + CI_BOOTSTRAP_VERSION, 16);
	mem_w32(&m->mem, edp + ci->ipl_value_offset, 0x80000000u);
	mem_w32(&m->mem, ecb + CB_FAULT_SRC_PC, entry);
	mem_w32(&m->mem, ecb + CB_FAULT_SRC_R3, edp);
	mem_w32(&m->mem, ecb + CB_FAULT_SRC_R4, ci->la_dispatch_table);
	mem_w32(&m->mem, ecb + CB_INTRA_HANDLER_RETURN, traps);

	ppc_init(&m->cpu, &m->mem);
	if (opt->g4) {
		m->cpu.altivec = true;
		m->flags |= NK_FLAG_VEC;
		m->system_vectors.cb = ecb;
		m->vectors = &m->system_vectors;
		printf("cpu: PowerPC 7400 (G4, AltiVec)\n");
	}
	struct jit_options jit_opts = {
		.no_fast_memory = opt->no_fast_memory,
		.no_loop_optimisation = opt->no_loop_optimisation,
	};
	if (!opt->interp && !(m->cpu.jit = jit_create_with_options(&m->mem, jit_opts)))
		fprintf(stderr, "%s: interpreting\n", jit_unavailable());
	m->cpu.pc = entry;
	m->cpu.gpr[3] = edp;
	m->cpu.gpr[4] = ci->la_dispatch_table;
	m->cpu.trace_reg = opt->trace_reg;
	m->cpu.trace_lo = opt->trace_lo;
	m->cpu.trace_hi = opt->trace_hi;
	m->cpu.trace_insn = opt->trace_insn;
	m->context = m->system_cb = ecb;
	m->system = true;
	return 0;
}

/* Timebase ticks in `ns` nanoseconds of host time. */
static uint64_t ns_to_tb(uint64_t ns)
{
	return ns / 1000000000u * TIMEBASE_HZ + ns % 1000000000u * TIMEBASE_HZ / 1000000000u;
}

static uint64_t tb_to_ns(uint64_t tb)
{
	return tb / TIMEBASE_HZ * 1000000000u + tb % TIMEBASE_HZ * 1000000000u / TIMEBASE_HZ;
}

/*
 * Moves guest time on by `ticks` at once, as if the processor had waited
 * that long. In real time, guest time then runs ahead of the host clock;
 * idle_wait() makes it up.
 */
static void pass_guest_time(struct machine *m, uint64_t ticks)
{
	m->cpu.tb += ticks;
	if (m->clock_mips)
		m->clock_tb += ticks;
	if (m->realtime)
		m->lead_tb += ticks;
	m->dev_dirty = true;
}

#define IDLE_MAX_NS 50000000u          /* longest sleep while the guest idles (50 ms) */
#define SOUND_WAKE_NS 4000000u          /* ... and while sound plays (4 ms) */
#define NET_WAKE_NS 4000000u            /* ... and with a host network (4 ms) */
#define NET_POLL_NS 1000000u            /* the host network is serviced every millisecond while running */
#define USB_WAKE_NS 1000000u            /* ... and with USB transfers waiting on the host's devices (1 ms) */
#define USB_POLL_NS 20000000u           /* the host's devices unplugged and plugged in are looked for every 20 ms */
#define TRAP_SYNCH_IDLE_TIME 0xABF7u    /* the Process Manager's "nothing to run" call (before Mac OS 9) */
#define TRAP_IDLE_9 0xAAAAu             /* Mac OS 9's idle routine's call in its place, ... */
#define TRAP_IDLE_9_SELECTOR 0x82F0u    /* ... with this in D0.W (see tools_idle()) */
#define PPC_CRSET_CR1LT 0x4C842242u     /* crset cr1lt */
#define PPC_LHA_R4_R24 0xA8980000u      /* lha r4,0(r24) */

/*
 * The 68k emulator runs _SynchIdleTime through its dispatch table entry
 * for the trap word when it interprets it, but code its dynamic recompiler
 * has translated calls a trap entry of its own for every A-line trap, with
 * r24 pointing at the trap word. That entry starts like the table's A-line
 * entries (with the load of the emulator global they all begin with) after
 * a crset, and then loads the trap word. 0 if this emulator has no such
 * entry.
 */
static uint32_t recompiled_trap_entry(const struct machine *m)
{
	const struct nk_config *ci = &m->ci;
	uint32_t first = mem_r32(&m->mem, ci->la_dispatch_table + 8u * TRAP_SYNCH_IDLE_TIME);
	for (uint32_t a = ci->la_emulator_code + 4; a + 8 <= ci->la_emulator_code + ci->emulator_code_size; a += 4)
		if (mem_r32(&m->mem, a) == first && mem_r32(&m->mem, a + 4) == PPC_LHA_R4_R24 &&
		    mem_r32(&m->mem, a - 4) == PPC_CRSET_CR1LT)
			return a - 4;
	return 0;
}

/* The idle hook stops where the emulator dispatches this trap (interpreted or recompiled) */
static void watch_trap(struct machine *m, uint16_t trap)
{
	m->cpu.hook_pc = m->ci.la_dispatch_table + 8u * trap;
	m->cpu.hook_match_value = trap;
	m->watched_trap = trap;
}

/*
 * Fast start: in real time, from startup until the Finder is up, guest
 * time runs FAST_START_SPEED times as fast as the host clock. Startup waits
 * out timeouts by the guest's clock (AppleTalk on Ethernet looking for
 * other machines, Apple Remote Access making sure of its name, USB, DHCP),
 * mostly in busy loops that don't look idle, and so they pass in a
 * fraction of the time; meanwhile the guest sees a processor that much
 * slower. The Finder is up once it has run (the Process Manager names the
 * current application in CurApName, which stays unset until the first one
 * runs) and the guest has then idled for FAST_START_QUIET of guest time
 * without disk transfers or busy stretches: the Process Manager first idles
 * once the Finder runs, and idles all the time once nothing has anything
 * left to do. (Network traffic doesn't count: what's left may be looking
 * for printers in the background.) Input ends it too once the Finder has
 * run; before, it only holds it back for a while (see fast_start_input()).
 * FAST_START_MAX of guest time after the Finder has
 * run ends it as well (the Mac OS Setup Assistant never idles), and
 * FAST_START_EARLY_MAX from the start if the Finder never runs (startup
 * itself may wait out minutes of guest time first). Guest time is then
 * ahead of the host clock by what it gained, which idle_wait() makes up as
 * it does for disk transfers. Not while sound plays.
 */
#define FAST_START_SPEED 10u
#define FAST_START_QUIET_TB (TIMEBASE_HZ * 3ull / 2)   /* 1.5 s */
#define FAST_START_BUSY_TB (TIMEBASE_HZ / 4ull)         /* longer between idle calls: busy, not idle */
#define FAST_START_MAX_TB (TIMEBASE_HZ * 120ull)        /* after the Finder has run */
#define FAST_START_EARLY_MAX_TB (TIMEBASE_HZ * 600ull)  /* before */

#define LM_FINDER_NAME 0x02E0u          /* Str15: the Finder's name, from the boot blocks */
#define LM_DOUBLE_TIME 0x02F0u          /* long: the double-click time, in ticks */
#define LM_CUR_AP_NAME 0x0910u          /* Str31: the current application's */

static void fast_start_begin(struct machine *m)
{
	m->fast_start = true;
	m->fast_idled = false;
	m->fast_finder = false;
	m->fast_pause_ns = 0;
	m->fast_keys[0] = m->fast_keys[1] = 0;
	m->fast_button = false;
	m->fast_begin_tb = m->cpu.tb;
	m->fast_begin_ns = m->fast_last_ns = host_ns();
}

static void fast_start_end(struct machine *m, const char *why)
{
	if (!m->fast_start)
		return;
	m->fast_start = false;
	printf("fast start: over (%s) after %.1f s, at %.1f s of guest time, %.1f s ahead of the host clock\n", why,
	       (double)(host_ns() - m->fast_begin_ns) / 1e9, (double)(m->cpu.tb - m->fast_begin_tb) / TIMEBASE_HZ,
	       (double)m->lead_tb / TIMEBASE_HZ);
}

/* Whether the Finder is the current application */
static bool finder_current(const struct machine *m)
{
	if (!mem_ok(&m->mem, LM_FINDER_NAME, 16, MEM_R) || !mem_ok(&m->mem, LM_CUR_AP_NAME, 32, MEM_R))
		return false;
	const uint8_t *finder = mem_ptr(&m->mem, LM_FINDER_NAME), *cur = mem_ptr(&m->mem, LM_CUR_AP_NAME);
	return finder[0] && finder[0] <= 15 && cur[0] == finder[0] && !memcmp(cur + 1, finder + 1, finder[0]);
}

/* At each sync point: guest time gains on the host clock, unless input holds it back */
static void fast_start_step(struct machine *m, uint64_t now)
{
	uint64_t d = now - m->fast_last_ns;
	m->fast_last_ns = now;
	if (!burgundy_playing(&m->sound) && now >= m->fast_pause_ns)
		m->lead_tb += ns_to_tb(d) * (FAST_START_SPEED - 1);
	if (!m->fast_finder && finder_current(m)) {
		m->fast_finder = true;
		m->fast_finder_tb = m->cpu.tb;
	}
	if (m->fast_finder ? m->cpu.tb - m->fast_finder_tb >= FAST_START_MAX_TB :
			     m->cpu.tb - m->fast_begin_tb >= FAST_START_EARLY_MAX_TB)
		fast_start_end(m, m->fast_finder ? "time limit" : "time limit, without the Finder");
}

/* At each idle call: whether the Finder is up */
static void fast_start_idle(struct machine *m)
{
	uint64_t disk = 0;
	for (unsigned k = 0; k < m->disks; k++)
		disk += m->disk[k].bytes_read + m->disk[k].bytes_written;
	disk += m->floppy.bytes_read + m->floppy.bytes_written;
	bool busy = m->cpu.tb - m->fast_idle_tb > FAST_START_BUSY_TB;  /* (since the last idle call) */
	if (!m->fast_idled || busy || disk != m->fast_disk || !m->fast_finder) {
		m->fast_idled = true;
		m->fast_disk = disk;
		m->fast_quiet_tb = m->cpu.tb;
	} else if (m->cpu.tb - m->fast_quiet_tb >= FAST_START_QUIET_TB) {
		fast_start_end(m, "the Finder is up");
	}
	m->fast_idle_tb = m->cpu.tb;
}

/* The guest's double-click time, in host ns (Mac OS's default if it's unset) */
static uint64_t double_click_ns(const struct machine *m)
{
	uint32_t ticks = mem_ok(&m->mem, LM_DOUBLE_TIME, 4, MEM_R) ? mem_r32(&m->mem, LM_DOUBLE_TIME) : 0;
	if (!ticks || ticks > 255)
		ticks = 32;
	return ticks * 1000000000ull / 60;     /* (about 60 ticks a second) */
}

/*
 * Input: a key (its ADB code) or the mouse button (-1) went down or up.
 * Someone is there, and guest time keeps the host clock's pace for them,
 * since Mac OS times clicks, double-clicks and key repeat in its own ticks.
 * Once the Finder has run, for good. Before (a dialog during startup, such
 * as the one after a crash, or keys held down), only while a key or the
 * button is down and for the double-click time after the last is let go
 * (a second click then still makes a double-click), and then startup goes
 * on faster.
 */
static void fast_start_input(struct machine *m, int key, bool down)
{
	if (!m->fast_start)
		return;
	if (m->fast_finder) {
		fast_start_end(m, "input");
		return;
	}
	if (key < 0)
		m->fast_button = down;
	else if (down)
		m->fast_keys[key >> 6 & 1] |= 1ull << (key & 63);
	else
		m->fast_keys[key >> 6 & 1] &= ~(1ull << (key & 63));
	uint64_t now = host_ns();
	if (now >= m->fast_pause_ns)
		printf("fast start: held back by input (the Finder hasn't run yet)\n");
	bool held = m->fast_button || m->fast_keys[0] || m->fast_keys[1];
	m->fast_pause_ns = held ? UINT64_MAX : now + double_click_ns(m);
}

/*
 * The guest has nothing to do until an interrupt arrives (the Process
 * Manager found no process to run, or the system asked to nap), or until
 * guest time reaches `deadline` (UINT64_MAX: none). In real time, sleep
 * until the next device event: the next VIA timer interrupt, USB frame
 * that interrupts (see ohci_next_interrupt()) or vertical blank, the next
 * window frame, or host input, whichever is first. Interrupts only come
 * from the VIA timers, USB, the display and Cuda, which only talks after
 * input, and from DMA, while sound plays or the host network is connected
 * (both handled below). With Multiprocessing Services, a timer's,
 * timeout's or delay's end counts too.
 *
 * Guest time that disk transfers put ahead of the host clock is made up
 * here, while nothing shows it: guest time runs at 3/4 speed while the guest
 * idles, unless sound plays. Not while it waits for a frame of its 3D
 * engine's (see frame_shown()): that shows.
 */
#define IDLE_CATCH_UP 4u                /* (a quarter of each sleep) */

/* Host time at which guest time reaches `ticks` of a `hz` clock (now, if it has already). */
static uint64_t host_ns_at(const struct machine *m, uint64_t ticks, uint64_t hz)
{
	uint64_t at = m->start_ns + ticks / hz * 1000000000u + ticks % hz * 1000000000u / hz;
	uint64_t lead = tb_to_ns(m->lead_tb);
	return at > lead ? at - lead : 0;
}

/* (`idle`: the guest has nothing to do, rather than waiting for its 3D engine) */
static void nap(struct machine *m, uint64_t deadline, bool idle)
{
	if (!m->idle_sleep || m->ipl)
		return;
	if (m->mp_kernel && mp_next_due(&m->mp) < deadline)
		deadline = mp_next_due(&m->mp);
	uint64_t now = host_ns(), until = now + IDLE_MAX_NS;
	uint64_t ev = via_next_event(&m->via);
	if (ev != UINT64_MAX && host_ns_at(m, ev, VIA_HZ) < until)
		until = host_ns_at(m, ev, VIA_HZ);
	ev = ohci_next_interrupt(&m->ohci);
	if (ev != UINT64_MAX && host_ns_at(m, ev, OHCI_BIT_HZ) < until)
		until = host_ns_at(m, ev, OHCI_BIT_HZ);
	ev = video_next_vbl(&m->video);
	if (ev != UINT64_MAX && host_ns_at(m, ev, TIMEBASE_HZ) < until)
		until = host_ns_at(m, ev, TIMEBASE_HZ);
	ev = scc_next_event(&m->scc);
	if (m->modem_on && modem_next_event(&m->modem) < ev)
		ev = modem_next_event(&m->modem);
	if (ev != UINT64_MAX && host_ns_at(m, ev, TIMEBASE_HZ) < until)
		until = host_ns_at(m, ev, TIMEBASE_HZ);
	if (deadline != UINT64_MAX && host_ns_at(m, deadline, TIMEBASE_HZ) < until)
		until = host_ns_at(m, deadline, TIMEBASE_HZ);
	bool sound = burgundy_playing(&m->sound), fast = m->fast_start && !sound && now >= m->fast_pause_ns;
	if (fast && until > now)        /* (see fast_start_step()) */
		until = now + (until - now) / FAST_START_SPEED;
	if (m->display && m->next_frame_ns < until)
		until = m->next_frame_ns;
	if (sound && now + SOUND_WAKE_NS < until)
		until = now + SOUND_WAKE_NS;   /* (the sound DMA moves only as time is seen to pass) */
	if ((m->net.backend || (m->modem_on && modemnet_active(&m->modemnet)) ||
	     (m->serial_on && (serial_is_open(&m->serial) || m->serial.lost))) && now + NET_WAKE_NS < until)
		until = now + NET_WAKE_NS;     /* (to see the host network's traffic, the modem's calls and the serial port's device) */
	if (m->usbhost && ohci_waiting(&m->ohci) && now + USB_WAKE_NS < until)
		until = now + USB_WAKE_NS;     /* (to see the host's USB devices' answers) */
	if (until <= now + 20000)       /* not worth a system call */
		return;
	if (m->display) {
		display_wait(m->display, until - now);
	} else {
		struct timespec ts = { 0, (long)(until - now) };
		nanosleep(&ts, NULL);
	}
	uint64_t slept = host_ns() - now;
	m->idle_ns += slept;
	m->opengl.prof_nap += slept;
	m->naps++;
	if (slept > until - now) {
		m->nap_over_ns += slept - (until - now);
		if (slept - (until - now) > m->nap_over_max_ns)
			m->nap_over_max_ns = slept - (until - now);
	}
	if (idle && !m->fast_start && !sound) {
		uint64_t catch_up = ns_to_tb(slept / IDLE_CATCH_UP);
		m->lead_tb -= catch_up < m->lead_tb ? catch_up : m->lead_tb;
	}
}

static void idle_wait(struct machine *m, uint64_t deadline)
{
	m->idle_calls++;
	if (m->fast_start)
		fast_start_idle(m);
	nap(m, deadline, true);
}

/* Low-memory mouse globals (Points are v, h) */
#define LM_MTEMP 0x0828u
#define LM_RAW_MOUSE 0x082Cu
#define LM_CRSR_NEW 0x08CEu
#define LM_CRSR_COUPLE 0x08CFu
#define LM_CRSR_STATE 0x08D0u           /* HideCursor's nesting: 0 when the cursor is shown */

#define CAPTURE_AFTER_NS 300000000u

/*
 * Puts the cursor where the host pointer is, the way SheepShaver and
 * Basilisk II do it: set the raw mouse position and flag it as new.
 */
static void move_mouse_to(struct machine *m, int x, int y)
{
	int w = (int)video_width(&m->video), h = (int)video_height(&m->video);
	x = x < 0 ? 0 : x >= w ? w - 1 : x;
	y = y < 0 ? 0 : y >= h ? h - 1 : y;
	mem_w16(&m->mem, LM_MTEMP, (uint16_t)y);
	mem_w16(&m->mem, LM_MTEMP + 2, (uint16_t)x);
	mem_w16(&m->mem, LM_RAW_MOUSE, (uint16_t)y);
	mem_w16(&m->mem, LM_RAW_MOUSE + 2, (uint16_t)x);
	mem_w8(&m->mem, LM_CRSR_NEW, mem_r8(&m->mem, LM_CRSR_COUPLE));
	cuda_mouse_moved(&m->cuda);
}

/*
 * Games hide Mac OS's cursor and read the mouse's motion (InputSprocket
 * reads it from the ADB mouse), which putting the cursor where the host
 * pointer is doesn't give them. So once the cursor has been hidden a while
 * (not just around some drawing), the host pointer is captured and its
 * motion goes to the ADB mouse, as a real mouse's would; when the cursor
 * comes back, so does the pointer. Control-Option lets it go until a click
 * in the window (or the cursor showing again).
 */
static void follow_cursor(struct machine *m, uint64_t now)
{
	bool hidden = (int16_t)mem_r16(&m->mem, LM_CRSR_STATE) < 0;
	if (!hidden) {
		m->cursor_hidden_ns = 0;
		m->mouse_released = false;
	} else if (!m->cursor_hidden_ns) {
		m->cursor_hidden_ns = now;
	}
	bool capture = hidden && now - m->cursor_hidden_ns >= CAPTURE_AFTER_NS && !m->scripted && !m->mouse_released &&
		       !m->paused && !m->prompting;
	if (capture != m->mouse_captured) {
		m->mouse_captured = capture;
		display_capture_mouse(m->display, capture);
		printf("mouse: %s\n", capture ? "captured (the guest hid its cursor; Control-Option releases it)" :
		       m->mouse_released ? "released (click in the window to capture it again)" : "released");
		fflush(stdout);
	}
}

static void display_input(struct machine *m, uint64_t now);
static void stay_paused(struct machine *m);
static void tools_show(struct machine *m);

/* A path's last part, as the menu and messages name images */
static const char *file_name(const char *path)
{
	const char *slash = strrchr(path, '/');
	return slash && slash[1] ? slash + 1 : path;
}

/*
 * Drives with removable media (see disk.h, drives.h): the floppy drive and
 * swappable CD-ROM drives. An image goes in when a drive is empty, or Mac
 * OS isn't using the disc in it; only Mac OS ejects one it has mounted (Put
 * Away, the Trash, an installer's Eject). Messages go to the output, and to
 * the menu's news.
 */
static const char *drive_name(const struct machine *m, const struct disk *d)
{
	static char name[24];
	return drives_name(&m->drives, d, name, sizeof name);
}

/* An image goes in a drive: the one `want` (NULL: as `kind` says, see drives_pick()) */
/* USB: devices in the controller's two ports (the test disk, usbmsd.h) */
static bool usb_plug(struct machine *m, struct usb_device *d)
{
	for (unsigned k = 0; k < OHCI_PORTS; k++) {
		if (!ohci_device(&m->ohci, k) && ohci_connect(&m->ohci, k, d)) {
			printf("usb: %s connected to port %u\n", d->name, k + 1);
			m->dev_dirty = true;
			return true;
		}
	}
	fprintf(stderr, "usb: %s: both ports are taken\n", d->name);
	d->ops->destroy(d);
	return false;
}

static void usb_unplug(struct machine *m, unsigned k, const char *why)
{
	struct usb_device *d = ohci_disconnect(&m->ohci, k);
	if (!d)
		return;
	printf("usb: %s disconnected from port %u%s\n", d->name, k + 1, why);
	d->ops->destroy(d);
	m->dev_dirty = true;
}

static void usb_test_disk(struct machine *m, const char *path)
{
	char err[300];
	struct usb_device *d = usbmsd_open(path, false, err, sizeof err);
	if (!d)
		fprintf(stderr, "usb: %s\n", err);
	else
		usb_plug(m, d);
}

static void usb_unplug_test_disks(struct machine *m)
{
	for (unsigned k = 0; k < OHCI_PORTS; k++) {
		struct usb_device *d = ohci_device(&m->ohci, k);
		if (d && usbmsd_is(d))
			usb_unplug(m, k, "");
	}
}

/* libusb, started when first wanted (in real time only: the host's devices answer in its time) */
static struct usbhost *usb_host(struct machine *m)
{
	if (!m->usb_allowed) {
		snprintf(m->usbhost_why, sizeof m->usbhost_why, "USB passthrough requires Mac OS 8.1 or later.");
		return NULL;
	}
	if (!m->usbhost && !m->usbhost_why[0]) {
		if (!m->realtime)
			snprintf(m->usbhost_why, sizeof m->usbhost_why, "Your computer's USB devices are passed through "
				 "in real time only (the window, or --headless --realtime)");
		else
			m->usbhost = usbhost_start(m->usbhost_why, sizeof m->usbhost_why);
	}
	return m->usbhost;
}

/* A device taken from the host, directly or through the USB helper: what the host says of it (NULL: it isn't one) */
static const struct usbhost_info *usb_host_info(const struct usb_device *d)
{
	return !d ? NULL : usbhost_is(d) ? usbhost_device_info(d) : usbremote_is(d) ? usbremote_device_info(d) : NULL;
}

static bool usb_host_gone(const struct usb_device *d)
{
	return usbhost_is(d) ? usbhost_gone(d) : usbremote_is(d) && usbremote_gone(d);
}

static bool usb_helper_is(struct machine *m, enum usbremote_state state)
{
	return m->usb_helper && usbremote_state(m->usb_helper, NULL, 0) == state;
}

/*
 * A device macOS's own driver has, which only root can take from it: taken
 * through Blue's USB helper, started when first wanted (if `ask`: macOS asks
 * for an administrator's password, and the device waits for it, as the Mac
 * runs; if `wait` too, nothing runs until the password is given or refused:
 * for a Mac that's starting, whose devices are to be there as it does). NULL, with
 * `err` saying why not ("": it's waiting).
 */
static struct usb_device *usb_take_held(struct machine *m, const char *spec, int port, bool ask, bool wait, char *err,
					size_t size)
{
	char why[400] = "";
	if (m->usb_helper && usbremote_state(m->usb_helper, why, sizeof why) == USBREMOTE_FAILED) {
		usbremote_stop(m->usb_helper);  /* (it's stopped: it's started again when wanted) */
		m->usb_helper = NULL;
	}
	if (!m->usb_helper) {
		if (!ask)
			return NULL;
		m->usb_helper = usbremote_start(why, sizeof why);
		if (!m->usb_helper) {
			if (why[0])
				snprintf(err, size, "%s", why);
			return NULL;
		}
		printf("usb: asking for an administrator's password, for Blue's USB helper\n");
	}
	if (wait && usb_helper_is(m, USBREMOTE_ASKING)) {
		printf("usb: the Mac starts when the password is given, or the dialog is cancelled\n");
		fflush(stdout);
		if (usbremote_wait(m->usb_helper, 0, why, sizeof why) != USBREMOTE_READY) {
			usbremote_stop(m->usb_helper);
			m->usb_helper = NULL;
			m->usb_declined = true;         /* (and not asked again for the next device) */
			snprintf(err, size, "%s: the Mac starts without it (%s)", spec, why[0] ? why : "Blue's USB helper didn't start");
			return NULL;
		}
		printf("usb: Blue's USB helper has started\n");
	}
	if (usb_helper_is(m, USBREMOTE_ASKING)) {
		bool queued = false;
		for (unsigned k = 0; k < m->usb_waiting_count; k++)
			queued |= !strcmp(m->usb_waiting[k].spec, spec);
		if (!queued && m->usb_waiting_count < OHCI_PORTS) {
			struct usb_waiting *w = &m->usb_waiting[m->usb_waiting_count++];
			snprintf(w->spec, sizeof w->spec, "%s", spec);
			w->port = port;
		}
		*err = 0;
		return NULL;
	}
	return usbremote_open(m->usb_helper, spec, err, size);
}

/* What the host says of the device `spec` names (listed afresh); false if it isn't plugged in, or there's no libusb */
static bool usb_info_of(struct machine *m, const char *spec, struct usbhost_info *out)
{
	struct usbhost_info list[UI_USB_DEVICES];
	struct usbhost *h = usb_host(m);
	unsigned n = h ? usbhost_list(h, list, UI_USB_DEVICES) : 0;
	for (unsigned k = 0; k < n && k < UI_USB_DEVICES; k++)
		if (usbhost_matches(&list[k], spec)) {
			*out = list[k];
			return true;
		}
	return false;
}

/*
 * Takes the host's device `spec` names into a free port (`port`: that one,
 * if free); false (and why, in the menu) if not, or not yet (it waits for
 * an administrator's password, if `ask`; or the password is waited for, if `wait`)
 */
static bool usb_take(struct machine *m, const char *spec, int port, bool ask, bool wait)
{
	char err[400];
	struct usbhost *h = usb_host(m);
	bool held = false;
	struct usb_device *d = h ? usbhost_open(h, spec, &held, err, sizeof err) : NULL;
	if (!h)
		snprintf(err, sizeof err, "%s", m->usbhost_why);
	if (!d && held) {
		struct usbhost_info info;
		char why[240];
		if (usb_info_of(m, spec, &info) && usbhost_keyboard_refused(&info, why, sizeof why))
			snprintf(err, sizeof err, "%s: %s", info.name[0] ? info.name : spec, why);  /* (no password for what's refused) */
		else
			d = usb_take_held(m, spec, port, ask, wait, err, sizeof err);
	}
	if (!d && !err[0]) {
		snprintf(m->menu_status, sizeof m->menu_status, "Waiting for an administrator's password: macOS's own "
			 "driver has the device");
		return false;
	}
	if (!d) {
		fprintf(stderr, "usb: %s\n", err);
		snprintf(m->menu_status, sizeof m->menu_status, "%s", err);
		return false;
	}
	if (port >= 0 && !ohci_device(&m->ohci, (unsigned)port) && ohci_connect(&m->ohci, (unsigned)port, d)) {
		printf("usb: %s connected to port %d\n", d->name, port + 1);
		m->dev_dirty = true;
		return true;
	}
	return usb_plug(m, d);
}

static void usb_list(struct machine *m);
static void menu_state(struct machine *m);

/* Once the USB helper has started, or hasn't: the devices waiting for it are taken, or it's said why not */
static void usb_helper_poll(struct machine *m)
{
	if (!m->usb_waiting_count || !m->usb_helper)
		return;
	char why[400];
	enum usbremote_state state = usbremote_state(m->usb_helper, why, sizeof why);
	if (state == USBREMOTE_ASKING)
		return;
	struct usb_waiting waiting[OHCI_PORTS];
	unsigned n = m->usb_waiting_count;
	memcpy(waiting, m->usb_waiting, sizeof waiting);
	m->usb_waiting_count = 0;
	m->menu_status[0] = '\0';
	if (state == USBREMOTE_READY) {
		printf("usb: Blue's USB helper has started\n");
		for (unsigned k = 0; k < n; k++)
			usb_take(m, waiting[k].spec, waiting[k].port, false, false);
	} else {
		fprintf(stderr, "usb: Blue's USB helper didn't start: %s\n", why);
		snprintf(m->menu_status, sizeof m->menu_status, "Not connected: %s (macOS's own driver keeps the device)",
			 why);
		usbremote_stop(m->usb_helper);
		m->usb_helper = NULL;
	}
	if (m->paused && m->display) {
		usb_list(m);
		menu_state(m);
	}
}

/* The host's devices, as the menu lists them */
static void usb_list(struct machine *m)
{
	struct usbhost *h = usb_host(m);
	m->usb_listed_count = h ? usbhost_list(h, m->usb_listed, UI_USB_DEVICES) : 0;
	if (m->usb_listed_count > UI_USB_DEVICES)
		m->usb_listed_count = UI_USB_DEVICES;
}

/* What the menu shows of USB */
static void usb_state(struct machine *m)
{
	static struct ui_usb u;
	if (!m->display)
		return;
	if (!m->usb_allowed) {
		display_usb_state(m->display, NULL);
		return;
	}
	memset(&u, 0, sizeof u);
	bool free_port = false;
	for (unsigned k = 0; k < OHCI_PORTS && k < UI_USB_PORTS; k++) {
		struct usb_device *d = ohci_device(&m->ohci, k);
		snprintf(u.port[k], sizeof u.port[k], "%s", d ? d->name : "");
		free_port |= !d;
	}
	if (!m->usbhost)
		snprintf(u.why_none, sizeof u.why_none, "%s", m->usbhost_why);
	bool helper = usb_helper_is(m, USBREMOTE_READY), asking = usb_helper_is(m, USBREMOTE_ASKING);
	u.count = m->usb_listed_count;
	for (unsigned k = 0; k < u.count; k++) {
		const struct usbhost_info *i = &m->usb_listed[k];
		struct ui_usb_device *d = &u.dev[k];
		snprintf(d->name, sizeof d->name, "%s", i->name[0] ? i->name : "(no name)");
		snprintf(d->about, sizeof d->about, "%04x:%04x, %s", i->vendor, i->product, usbhost_speed_name(i->speed));
		bool taken = false;
		char why[200];
		for (unsigned p = 0; p < OHCI_PORTS; p++) {
			const struct usbhost_info *t = usb_host_info(ohci_device(&m->ohci, p));
			taken |= t && !strcmp(t->id, i->id);
		}
		if (taken)
			snprintf(d->why_not, sizeof d->why_not, "It's connected to the Mac");
		else if (usbhost_keyboard_refused(i, why, sizeof why))
			snprintf(d->why_not, sizeof d->why_not, "%s", why);
		else if (!free_port)
			snprintf(d->why_not, sizeof d->why_not, "Both of the Mac's USB ports are taken: disconnect one first");
		else if (i->held && asking)
			snprintf(d->why_not, sizeof d->why_not, "Blue is waiting for an administrator's password");
		d->password = !taken && i->held && !i->keyboard && geteuid() != 0 && !helper;
	}
	display_usb_state(m->display, &u);
}

/*
 * The host's devices that are unplugged go from Mac OS; one plugged in
 * again (by VID:PID) goes back into the port it was in, if it's free.
 */
static void usb_poll(struct machine *m)
{
	uint64_t now = host_ns();
	if (!m->usbhost || now - m->usb_poll_ns < USB_POLL_NS)
		return;
	m->usb_poll_ns = now;
	usb_helper_poll(m);
	bool changed = false;
	for (unsigned k = 0; k < OHCI_PORTS; k++) {
		struct usb_device *d = ohci_device(&m->ohci, k);
		const struct usbhost_info *i = usb_host_info(d);
		if (i && usb_host_gone(d)) {
			snprintf(m->usb_lost[k], sizeof m->usb_lost[k], "%04x:%04x", i->vendor, i->product);
			usb_unplug(m, k, " (unplugged from your computer)");
			changed = true;
		}
	}
	struct usbhost_info info;
	while (usbhost_arrived(m->usbhost, &info)) {
		changed = true;
		for (unsigned k = 0; k < OHCI_PORTS; k++) {
			if (m->usb_lost[k][0] && !ohci_device(&m->ohci, k) && usbhost_matches(&info, m->usb_lost[k]) &&
			    usb_take(m, info.id, (int)k, false, false)) {
				m->usb_lost[k][0] = '\0';
				break;
			}
		}
	}
	if (changed && m->paused) {
		usb_list(m);
		usb_state(m);
	}
}

/*
 * The devices the options plug in at startup: the test disk, and the host's. They're taken before the Mac's clock
 * starts and waited for (`wait`): a device macOS's own drivers have needs Blue's USB helper, which needs an
 * administrator's password, and a Mac that went on meanwhile would have it plugged in late (a startup disk, say, found
 * after Mac OS looked). The password refused, the Mac starts without that device.
 */
static void usb_startup(struct machine *m, const struct nk_boot_options *opt)
{
	if (opt->usb_disk)
		usb_test_disk(m, opt->usb_disk);
	/* Keep saved host devices for a compatible boot. The synthetic
	 * test disk and the emulated OHCI controller don't use libusb. */
	if (!m->usb_allowed)
		return;
	for (unsigned k = 0; k < opt->usbs; k++)
		usb_take(m, opt->usb[k], -1, !m->usb_declined, true);
	m->menu_status[0] = '\0';
}

static bool drive_insert(struct machine *m, const char *path, enum drives_for kind, struct disk *want)
{
	char why[400];
	struct disk *d = want ? drives_pick_in(&m->drives, want, path, m->menu_status, sizeof m->menu_status) :
				drives_pick(&m->drives, path, kind, m->menu_status, sizeof m->menu_status);
	if (!d) {
		if (want)
			kind = want->floppy ? DRIVES_FLOPPY : DRIVES_CD;
		fprintf(stderr, "%s: %s\n", kind == DRIVES_FLOPPY ? "floppy" : kind == DRIVES_CD ? "cdrom" : "drop",
			m->menu_status);
		return false;
	}
	if (disk_insert(d, path, why, sizeof why)) {
		snprintf(m->menu_status, sizeof m->menu_status, "%.60s: %s", file_name(path), why);
		fprintf(stderr, "%s: %s: %s\n", d->floppy ? "floppy" : "cdrom", path, why);
		return false;
	}
	snprintf(m->menu_status, sizeof m->menu_status, "Put %.100s in the %s", file_name(path), drive_name(m, d));
	if (d->floppy)
		floppy_said(d);
	else
		printf("cdrom: %s in the %s\n", path, drive_name(m, d));
	return true;
}

/* Takes the image out of a drive, unless Mac OS is using it */
static void drive_eject(struct machine *m, struct disk *d)
{
	if (!d->media)
		return;
	if (disk_in_use(d)) {
		snprintf(m->menu_status, sizeof m->menu_status,
			 "Mac OS is using %.100s: put it away there (drag it to the Trash) to eject it",
			 file_name(d->media_path));
		fprintf(stderr, "%s: %s\n", d->floppy ? "floppy" : "cdrom", m->menu_status);
		return;
	}
	printf("%s: %s taken out\n", d->floppy ? "floppy" : "cdrom", d->media_path);
	snprintf(m->menu_status, sizeof m->menu_status, "Took %.100s out of the %s", file_name(d->media_path),
		 drive_name(m, d));
	disk_eject(d);
}

/* Takes a disc out of a CD-ROM drive: the first whose disc Mac OS isn't using */
static void cd_eject(struct machine *m)
{
	struct disk *first = NULL;
	for (unsigned k = 0; k < m->drives.cds; k++) {
		struct disk *d = m->drives.cd[k];
		if (!d->media)
			continue;
		if (!disk_in_use(d)) {
			drive_eject(m, d);
			return;
		}
		first = first ? first : d;
	}
	if (first)
		drive_eject(m, first);  /* (which says Mac OS is using it) */
}

/* Mac OS ejected the floppy drive's disk: the next of --floppy's goes in */
static void floppy_next(struct machine *m)
{
	if (!m->floppy_queued)
		return;
	const char *path = m->floppy_queue[0];
	memmove(m->floppy_queue, m->floppy_queue + 1, --m->floppy_queued * sizeof m->floppy_queue[0]);
	drive_insert(m, path, DRIVES_FLOPPY, NULL);
}

static void menu_state(struct machine *m);

/*
 * The shared folder's volume, where its disk comes and goes (share_swap:
 * see nk_boot()): when Mac OS ejects it, what it changed is written back
 * and it's offered again, made from the folder as it is then (see
 * drives_share_ejected()). Refresh (in the menu, and scripts' "share
 * refresh") asks Mac OS to put it away (putaway.h), unless it has files
 * open on it; "share eject" asks it even then (Mac OS then refuses).
 */
static void share_ejected(struct machine *m)
{
	drives_share_ejected(&m->drives, guest_clock_now(&m->clock, NULL));
	fflush(stdout);
}

/* What came of Refresh, said (and in the menu, opened again for it, if it was asked for there) */
static void share_news(struct machine *m, bool menu, const char *fmt, ...) __attribute__((format(printf, 3, 4)));

static void share_news(struct machine *m, bool menu, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(m->menu_status, sizeof m->menu_status, fmt, ap);
	va_end(ap);
	printf("share: %s\n", m->menu_status);
	fflush(stdout);
	if (menu && m->display && !m->paused && !m->prompting) {
		m->paused = true;
		follow_cursor(m, host_ns());
		menu_state(m);
		display_menu(m->display, true);
		printf("paused (F12 resumes)\n");
	}
}

/* True if it goes ahead: Mac OS asked to put it away, or (not mounted) the volume made again now */
static bool share_refresh(struct machine *m, bool refresh, bool menu)
{
	struct disk *d = m->drives.share;
	char why[300];
	if (!d) {
		printf("share: there's no shared folder whose disk Mac OS can put away (see --share)\n");
		return false;
	}
	const char *name = share_name(m->drives.folder);
	if (m->putaway.phase != PUTAWAY_OFF) {
		share_news(m, menu, "Mac OS is putting \"%s\" away already", name);
		return false;
	}
	if (d->media && disk_in_use(d)) {
		unsigned open = disk_files_open(d);
		if (refresh && open) {
			share_news(m, menu, "Mac OS has %u file%s open on \"%s\": close %s (or quit the programs using "
				   "%s), then refresh it", open, open == 1 ? "" : "s", name, open == 1 ? "it" : "them",
				   open == 1 ? "it" : "them");
			return false;
		}
		putaway_ask(&m->putaway, d->part[0].drive_num, m->cpu.tb);
		m->share_refreshing = menu;
		printf("share: asking Mac OS to put \"%s\" away\n", name);
		return true;
	}
	if (!refresh) {
		printf("share: Mac OS hasn't mounted \"%s\": there's nothing to put away\n", name);
		return false;
	}
	if (!drives_share_remake(&m->drives, guest_clock_now(&m->clock, NULL), why, sizeof why)) {
		share_news(m, menu, "%s", why);
		return false;
	}
	return true;
}

/*
 * The keyboard's eject key, as on a Mac: Mac OS puts the disc away and
 * ejects it (the first CD-ROM drive's with one in, else the floppy drive's).
 * One Mac OS hasn't mounted is taken out.
 */
static void eject_key(struct machine *m)
{
	struct disk *d = NULL;
	for (unsigned k = 0; k < m->drives.cds && !d; k++)
		if (m->drives.cd[k]->media)
			d = m->drives.cd[k];
	if (!d && m->has_floppy && m->floppy.media)
		d = &m->floppy;
	if (!d) {
		printf("eject: there's no disc or floppy disk in\n");
		return;
	}
	if (!disk_in_use(d)) {
		drive_eject(m, d);
		return;
	}
	if (m->putaway.phase != PUTAWAY_OFF) {
		printf("eject: Mac OS is putting a disk away already\n");
		return;
	}
	uint16_t drive = d->part[0].drive_num;
	for (unsigned k = 0; k < d->media_parts && k < DISK_MAX_PARTITIONS; k++)
		if (d->part[k].mounted) {
			drive = d->part[k].drive_num;
			break;
		}
	putaway_ask(&m->putaway, drive, m->cpu.tb);
	m->ejecting = d;
	snprintf(m->ejecting_name, sizeof m->ejecting_name, "%.200s", file_name(d->media_path));
	printf("eject: asking Mac OS to put %s away and eject it\n", m->ejecting_name);
}

static void eject_done(struct machine *m)
{
	struct putaway *p = &m->putaway;
	const char *name = m->ejecting_name;
	m->ejecting = NULL;
	p->phase = PUTAWAY_OFF;
	if (!p->ran)
		snprintf(m->menu_status, sizeof m->menu_status, "Mac OS didn't put %.100s away: %.200s", name, p->why);
	else if (!p->unmounted && p->error == PUTAWAY_FILES_OPEN)
		snprintf(m->menu_status, sizeof m->menu_status, "Mac OS has files open on %.100s, so it can't eject it: "
			 "close them (or quit the programs using them), then eject it", name);
	else if (!p->unmounted)
		snprintf(m->menu_status, sizeof m->menu_status, "Mac OS couldn't put %.100s away (error %d)", name,
			 p->error);
	else if (p->error)
		snprintf(m->menu_status, sizeof m->menu_status, "Mac OS put %.100s away, but couldn't eject it (error %d)",
			 name, p->error);
	else
		snprintf(m->menu_status, sizeof m->menu_status, "Mac OS ejected %.100s", name);
	printf("eject: %s\n", m->menu_status);
	fflush(stdout);
}

/* The put-away code has finished (or gave up waiting for Mac OS) */
static void share_put_away_done(struct machine *m)
{
	struct putaway *p = &m->putaway;
	const char *name = share_name(m->drives.folder);
	char why[300];
	bool menu = m->share_refreshing;
	if (m->ejecting) {
		eject_done(m);
		return;
	}
	p->phase = PUTAWAY_OFF;
	if (!p->ran)
		share_news(m, menu, "Mac OS didn't put \"%s\" away: %s", name, p->why);
	else if (!p->unmounted && p->error == PUTAWAY_FILES_OPEN)
		share_news(m, menu, "Mac OS has files open on \"%s\", so it can't put it away: close them (or quit the "
			   "programs using them), then refresh it", name);
	else if (!p->unmounted)
		share_news(m, menu, "Mac OS couldn't put \"%s\" away (error %d)", name, p->error);
	else if (p->error && !drives_share_remake(&m->drives, guest_clock_now(&m->clock, NULL), why, sizeof why))
		share_news(m, menu, "%s", why);         /* (unmounted, but not ejected) */
}

/* What the menu shows of the drives with removable media */
static void drives_state(struct machine *m)
{
	struct ui_drives dr;
	drives_menu(&m->drives, m->floppy_queue, m->floppy_queued, &dr, m->menu_drives);
	if (m->putaway.phase != PUTAWAY_OFF && !m->ejecting && dr.share[0])
		snprintf(dr.share_why_not, sizeof dr.share_why_not, "Mac OS is putting \"%s\" away", dr.share);
	display_drives_state(m->display, dr.count || dr.share[0] ? &dr : NULL);
}

/* ---- game controllers -------------------------------------------------------------- */

/*
 * The pads (pad.h) go to the ADB keyboard and mouse, as the window's keys
 * and mouse do. A Pippin title's AppleJack (pippin.h) has its mapping in
 * guest memory, and gets its switches' states there.
 */
static void pad_key(void *ctx, uint8_t key, bool down)
{
	struct machine *m = ctx;
	adb_key(&m->cuda.adb, key, down);
	fast_start_input(m, key, down);
}

static void pad_click(void *ctx, bool down)
{
	struct machine *m = ctx;
	adb_mouse_button(&m->cuda.adb, down);
	fast_start_input(m, -1, down);
}

static void pad_motion(void *ctx, int dx, int dy)
{
	struct machine *m = ctx;
	adb_mouse_move(&m->cuda.adb, dx, dy);
}

/* Whether a Pippin title runs in front (Blue Enhancements asks Mac OS which is; without it, it's taken to be) */
static bool pippin_front(const struct machine *m)
{
	return m->pippin.attached && (!m->helper.running || !m->helper.front_known ||
				      (m->helper.front[0] == m->pippin.psn[0] && m->helper.front[1] == m->pippin.psn[1]));
}

/* Whether a game reads them through InputSprocket, in front (as pippin_front()); `name` its name */
static bool isp_front(const struct machine *m, const char **name)
{
	uint32_t psn[2];
	return isp_in_use(&m->isp, psn, name) &&
	       (!m->helper.running || !m->helper.front_known || (m->helper.front[0] == psn[0] && m->helper.front[1] == psn[1]));
}

/* A Pippin title's AppleJack k's data (0: none to be had) */
static uint32_t applejack_data(const struct machine *m, unsigned k)
{
	uint32_t aj = m->pippin.aj + PAD_AJ_SIZE * k;
	return m->pippin.attached && k < m->pippin.applejacks && mem_ok(&m->mem, aj, PAD_AJ_SIZE, MEM_RW) ? aj : 0;
}

/* The mapping, and whether presses count, before the pads change */
static void pads_ready(struct machine *m)
{
	struct pad *p = &m->pad;
	p->quiet = m->paused || m->prompting;
	p->mapping = m->pads_off ? PAD_MAP_OFF : PAD_MAP_DEFAULT;
	p->applejacks = m->pippin.now;
	bool isp = isp_front(m, NULL);
	for (unsigned k = 0; k < PAD_MAX; k++)
		p->slot[k].taken = isp ? isp_taken(&m->isp, k) : 0;
	uint32_t aj = applejack_data(m, 0), second = applejack_data(m, 1);
	if (!m->pads_off && !isp && pippin_front(m) && aj && pad_pipp(mem_ptr(&m->mem, aj), PAD_AJ_SIZE, p->pippin[0])) {
		p->mapping = PAD_MAP_PIPPIN;
		if (!second || !pad_pipp(mem_ptr(&m->mem, second), PAD_AJ_SIZE, p->pippin[1]))
			memcpy(p->pippin[1], p->pippin[0], sizeof p->pippin[1]);
	}
}

/*
 * ... and after: how many AppleJacks a Pippin title has (two while two pads
 * are plugged in, if its library has them), and their switches as they are
 * now (0 while down)
 */
static void pads_done(struct machine *m)
{
	if (!m->pippin.attached)
		return;
	unsigned now = m->pippin.applejacks > 1 && pad_count(&m->pad) > 1 ? 2 : 1;
	uint32_t aj = applejack_data(m, 0);
	if (now != m->pippin.now && aj && mem_ok(&m->mem, aj + PIPPIN_AJ_COUNT, 2, MEM_RW)) {
		mem_w16(&m->mem, aj + PIPPIN_AJ_COUNT, (uint16_t)now);
		if (m->pippin.now)
			printf("pippin: %s has %s\n", m->pippin.name, now > 1 ? "two AppleJacks: the second pad is the second" :
			       "one AppleJack");
		fflush(stdout);
		m->pippin.now = now;
	}
	m->pad.applejacks = m->pippin.now;
	for (unsigned k = 0; k < PIPPIN_APPLEJACKS; k++)
		if ((aj = applejack_data(m, k)) != 0)
			mem_w32(&m->mem, aj + PAD_AJ_STATES, ~pad_applejack(&m->pad, k));
}

/* What the menu shows of them */
static void pads_state(struct machine *m)
{
	if (!m->display)
		return;
	struct ui_pads s;
	memset(&s, 0, sizeof s);
	for (unsigned k = 0; k < PAD_MAX; k++) {
		size_t n = strlen(s.names);
		if (m->pad.slot[k].connected && n + 1 < sizeof s.names)
			snprintf(s.names + n, sizeof s.names - n, "%s%s", s.count++ ? ", " : "", m->pad.slot[k].name);
	}
	s.on = !m->pads_off;
	const char *game;
	if (m->pads_off)
		snprintf(s.mapping, sizeof s.mapping, "off: they do nothing in Mac OS");
	else if (isp_front(m, &game))
		snprintf(s.mapping, sizeof s.mapping, "%s's, through InputSprocket (the rest by Blue's mapping)", game);
	else if (pippin_front(m) && m->pippin.now > 1)
		snprintf(s.mapping, sizeof s.mapping, "as the Pippin's AppleJacks (the second pad the second), by %s's "
			 "mapping", m->pippin.name);
	else if (pippin_front(m))
		snprintf(s.mapping, sizeof s.mapping, "as the Pippin's AppleJack, by %s's mapping", m->pippin.name);
	else
		snprintf(s.mapping, sizeof s.mapping, "Blue's mapping%s", s.count ? "" :
			 ": the arrows, Return, Space, Tab, the mouse...");
	/* the mappings: for all of them, and for each type plugged in */
	snprintf(s.type[0].name, sizeof s.type[0].name, "All controllers");
	s.type[s.types++].map = m->settings->all;
	for (unsigned k = 0; k < PAD_MAX; k++) {
		const struct pad_slot *slot = &m->pad.slot[k];
		const char *id = m->pad_guid[k][0] ? m->pad_guid[k] : slot->name;
		bool seen = !slot->connected;
		for (unsigned j = 1; j < s.types && !seen; j++)
			seen = !strcmp(s.type[j].id, id);
		if (seen || s.types == UI_PAD_TYPES)
			continue;
		struct ui_pad_type *t = &s.type[s.types++];
		snprintf(t->id, sizeof t->id, "%s", id);
		snprintf(t->name, sizeof t->name, "%s", slot->name);
		t->map = *settings_pad_map(m->settings, m->pad_guid[k], slot->name, &t->own);
	}
	if (m->settings_path[0])
		snprintf(s.kept, sizeof s.kept, "Kept in %s", m->settings_path);
	else if (m->scripted || !m->realtime || !m->display)
		snprintf(s.kept, sizeof s.kept, "For this run only (runs with an input script or in instruction time "
			 "keep them only with --settings FILE)");
	else
		snprintf(s.kept, sizeof s.kept, "For this run only (no settings file)");
	display_pads_state(m->display, &s);
}

/* Each pad's mapping, Blue's (its type's, or the one for all) */
static void pads_mapped(struct machine *m)
{
	for (unsigned k = 0; k < PAD_MAX; k++)
		if (m->pad.slot[k].connected)
			pad_set_map(&m->pad, k, settings_pad_map(m->settings, m->pad_guid[k], m->pad.slot[k].name, NULL));
}

/* A change to a mapping in the menu: made, kept in the settings file (if there's one), and in force */
static void pad_edit(struct machine *m, const struct display_event *ev)
{
	const char *id = ev->path ? ev->path : "";
	const char *guid = NULL, *name = NULL;
	for (unsigned k = 0; k < PAD_MAX && id[0] && !name; k++) {
		const struct pad_slot *slot = &m->pad.slot[k];
		if (slot->connected && !strcmp(id, m->pad_guid[k][0] ? m->pad_guid[k] : slot->name)) {
			guid = m->pad_guid[k];
			name = slot->name;
		}
	}
	if (id[0] && !name)
		return;                 /* (unplugged meanwhile) */
	bool own = !id[0];
	struct pad_map map = id[0] ? *settings_pad_map(m->settings, guid, name, &own) : m->settings->all;
	const char *what = NULL;
	char text[64];
	switch ((enum ui_pad_change)ev->button) {
	case UI_PAD_SET:
		if ((unsigned)ev->value >= PAD_CONTROLS || !own)
			return;
		map.control[ev->value] = (struct pad_switch){ (uint8_t)(ev->x >> 24), (uint8_t)(ev->x >> 16),
							      (uint8_t)(ev->x >> 8), (uint8_t)ev->x };
		pad_action_name(&map.control[ev->value], text, sizeof text);
		printf("pads: %s: %s is %s\n", id[0] ? name : "all controllers", pad_control_name((unsigned)ev->value), text);
		break;
	case UI_PAD_STICK:
		if ((unsigned)ev->value > 1 || !own)
			return;
		map.stick[ev->value] = ev->x == PAD_STICK_MOUSE ? PAD_STICK_MOUSE : PAD_STICK_KEYS;
		printf("pads: %s: the %s stick is %s\n", id[0] ? name : "all controllers", ev->value ? "right" : "left",
		       ev->x == PAD_STICK_MOUSE ? "the mouse" : "keys");
		break;
	case UI_PAD_OWN:
		if (!id[0])
			return;
		own = ev->x != 0;
		map = m->settings->all;
		printf("pads: %s has %s\n", name, own ? "a mapping of its own" : "the mapping for all controllers");
		break;
	case UI_PAD_RESTORE:
		if (!own)
			return;
		map = pad_default_map;
		printf("pads: %s: Blue's default mapping\n", id[0] ? name : "all controllers");
		break;
	default:
		return;
	}
	if (!id[0])
		m->settings->all = map;
	else if (!settings_set_pad_map(m->settings, guid, name, own ? &map : NULL))
		what = "Blue keeps mappings for at most 32 kinds of controller";
	char err[1200] = "";
	if (!what && m->settings_path[0] && settings_save(m->settings, m->settings_path, err, sizeof err))
		what = err;
	if (what) {
		printf("pads: the mapping can't be kept: %s\n", what);
		snprintf(m->menu_status, sizeof m->menu_status, "The mapping can't be kept: %s", what);
		menu_state(m);
	}
	fflush(stdout);
	pads_mapped(m);
	pads_state(m);
}

/* A Pippin title's AppleJack mapping, as it changes it */
static void pippin_watch(struct machine *m)
{
	static const struct { const char *name; unsigned sw; } shown[] = {
		{ "D-pad up", 10 }, { "left", 11 }, { "right", 12 }, { "down", 13 }, { "A (red)", 14 },
		{ "B (green)", 15 }, { "X (yellow)", 9 }, { "Y (blue)", 8 }, { "left shoulder (left fire)", 17 },
		{ "right shoulder (right fire)", 16 }, { "Back", 0 }, { "Guide", 1 }, { "Start", 2 },
	};
	for (unsigned j = 0; j < m->pippin.applejacks; j++) {
		uint32_t aj = applejack_data(m, j);
		struct pad_switch map[PAD_AJ_SWITCHES];
		if (!aj || !memcmp(mem_ptr(&m->mem, aj + PAD_AJ_MAP), m->pippin.map[j], sizeof m->pippin.map[j]))
			continue;
		memcpy(m->pippin.map[j], mem_ptr(&m->mem, aj + PAD_AJ_MAP), sizeof m->pippin.map[j]);
		if (!pad_pipp(mem_ptr(&m->mem, aj), PAD_AJ_SIZE, map))
			continue;
		if (j && !memcmp(m->pippin.map[j], m->pippin.map[0], sizeof m->pippin.map[j])) {
			printf("pippin: %s's second AppleJack mapping: the same\n", m->pippin.name);
			continue;
		}
		printf("pippin: %s's %sAppleJack mapping:", m->pippin.name, j ? "second " : "");
		for (size_t k = 0; k < sizeof shown / sizeof shown[0]; k++) {
			char what[48];
			pad_switch_text(&map[shown[k].sw], what, sizeof what);
			printf("%s %s %s", k ? "," : "", shown[k].name, what);
		}
		printf("\n");
	}
	fflush(stdout);
}

/* The Pippin library's host calls: a title starts (with its AppleJack), or quits */
static void pippin_call(struct machine *m, struct ndrv_call *c)
{
	uint32_t aj = c->arg[0];
	if (c->entry == PIPPIN_ENTRY_ATTACH && mem_ok(&m->mem, aj, PAD_AJ_SIZE, MEM_RW) &&
	    mem_ok(&m->mem, c->arg[1], 8, MEM_R)) {
		m->pippin.attached = true;
		m->pippin.front = false;
		m->pippin.aj = aj;
		/* (an older library's has one: its 68k code after it) */
		m->pippin.applejacks = mem_ok(&m->mem, aj, PIPPIN_AJ_COUNT + 2, MEM_RW) &&
				       mem_r32(&m->mem, aj + PAD_AJ_SIZE) == PAD_AJ_SIGNATURE ? PIPPIN_APPLEJACKS : 1;
		m->pippin.now = 0;
		m->pippin.psn[0] = mem_r32(&m->mem, c->arg[1]);
		m->pippin.psn[1] = mem_r32(&m->mem, c->arg[1] + 4);
		memset(m->pippin.map, 0, sizeof m->pippin.map);
		const uint8_t *name = mem_ptr(&m->mem, LM_CUR_AP_NAME);
		snprintf(m->pippin.name, sizeof m->pippin.name, "%.*s", name[0] < 31 ? name[0] : 31, name + 1);
		m->helper.front_known = false;
		if (m->pippin.applejacks > 1)
			printf("pippin: %s runs, with AppleJacks for game controllers (their data at 0x%08X and 0x%08X)\n",
			       m->pippin.name, aj, aj + PAD_AJ_SIZE);
		else
			printf("pippin: %s runs, with an AppleJack for game controllers (its data at 0x%08X)\n",
			       m->pippin.name, aj);
		m->pippin.now = 1;
		if (m->pippin.applejacks > 1)
			mem_w16(&m->mem, aj + PIPPIN_AJ_COUNT, 1);
		pads_done(m);
		pads_state(m);
	} else if (c->entry == PIPPIN_ENTRY_DETACH && m->pippin.attached && aj == m->pippin.aj) {
		m->pippin.attached = false;
		printf("pippin: %s quit\n", m->pippin.name);
		pads_state(m);
	}
	fflush(stdout);
	ndrv_finish(c, 0);
}

/* Whether a game has begun or stopped reading them through InputSprocket, or come to the front or gone */
static void isp_watch(struct machine *m)
{
	const char *game = NULL;
	bool used = isp_in_use(&m->isp, NULL, &game);
	if (used != m->isp_used) {
		m->isp_used = used;
		m->helper.front_known = false;
		if (used)
			printf("isp: %s reads the pads through InputSprocket\n", game);
		else
			printf("isp: no game reads the pads through InputSprocket\n");
	}
	bool front = isp_front(m, &game);
	if (front != m->isp_front) {
		m->isp_front = front;
		if (used)
			printf("isp: %s %s\n", game, front ? "is in front: the pads' controls it uses are its own, the rest "
			       "the keyboard and mouse" : "isn't in front: the pads are the keyboard and mouse");
		pads_state(m);
	}
	fflush(stdout);
}

/* At each sync point: the right stick moves the mouse, and a Pippin title's mapping is watched */
static void pads_sync(struct machine *m)
{
	isp_watch(m);
	m->helper.want_front = m->pippin.attached || m->isp_used || m->seamless_active;
	if (m->pippin.attached) {
		pippin_watch(m);
		if (pippin_front(m) != m->pippin.front) {
			m->pippin.front = !m->pippin.front;
			printf("pippin: %s %s\n", m->pippin.name, m->pippin.front ? "is in front: the pads are its AppleJack" :
			       "isn't in front: the pads are the keyboard and mouse, by Blue's mapping");
			fflush(stdout);
			pads_state(m);
		}
	}
	if (!pad_count(&m->pad))
		return;
	pads_ready(m);
	pad_tick(&m->pad, m->cpu.tb, TIMEBASE_HZ);
}

/* A pad plugged in (slot k, or -1: the first free) or out, the window's or a script's */
static void pad_plugged(struct machine *m, int k, const char *name, const char *guid, bool window)
{
	pads_ready(m);
	k = pad_plug(&m->pad, k, name);
	if (k < 0)
		return;
	m->pad_window[k] = window;
	snprintf(m->pad_guid[k], sizeof m->pad_guid[k], "%s", guid ? guid : "");
	bool own;
	pad_set_map(&m->pad, (unsigned)k, settings_pad_map(m->settings, m->pad_guid[k], m->pad.slot[k].name, &own));
	printf("pad %d: %s plugged in%s\n", k, m->pad.slot[k].name, own ? " (with a mapping of its own)" : "");
	fflush(stdout);
	pads_done(m);
	pads_state(m);
}

static void pad_unplugged(struct machine *m, unsigned k)
{
	if (k >= PAD_MAX || !m->pad.slot[k].connected)
		return;
	pads_ready(m);
	printf("pad %u: %s unplugged\n", k, m->pad.slot[k].name);
	fflush(stdout);
	pad_unplug(&m->pad, k);
	pads_done(m);
	pads_state(m);
}

/* A button or an axis */
static void pad_changed(struct machine *m, unsigned k, bool axis, unsigned which, int value)
{
	if (k >= PAD_MAX || !m->pad.slot[k].connected)
		return;
	pads_ready(m);
	if (m->pads_log) {
		static const char *const mappings[] = { "off", "Blue's mapping", "the AppleJack's" };
		if (axis)
			printf("pad %u: %s %d (%s)\n", k, pad_axis_name(which), value, mappings[m->pad.mapping]);
		else
			printf("pad %u: %s %s (%s)\n", k, pad_button_name(which), value ? "down" : "up",
			       mappings[m->pad.mapping]);
		fflush(stdout);
	}
	if (axis)
		pad_axis(&m->pad, k, which, value);
	else
		pad_button(&m->pad, k, which, value != 0);
	pads_done(m);
}

/* What the menu shows of the microphone (in real time: then the host's may be used) */
static void mic_state(struct machine *m)
{
	if (!m->display || !m->mic || !m->realtime)
		return;
	const char *what = m->mic->off ? "off: Mac OS records silence" :
			   m->mic->file ? "a sound file stands in for it" :
			   mic_open(m->mic) ? "in use (Mac OS is recording)" : "not in use";
	display_mic_state(m->display, what, !m->mic->off);
}

/*
 * The host's microphone is open only while Mac OS records from it: input
 * DMA moving with the microphone or sound in selected, or the System 7
 * input driver reading, for a tenth of a second at least (not for the
 * moment it runs at startup). It closes
 * MIC_CLOSE_NS after (see mic_want()).
 */
static void mic_sync(struct machine *m, uint64_t now)
{
	if (!m->mic)
		return;
	bool was = mic_open(m->mic);
	bool recording = (burgundy_recording(&m->sound) & (BURGUNDY_IN_MIC | BURGUNDY_IN_LINE)) &&
			 m->sound.run_recorded >= burgundy_rate(&m->sound) / 10;
	mic_want(m->mic, recording || sound7_recording(&m->sound), now);
	if (mic_open(m->mic) != was) {
		printf("mic: %s\n", was ? "the microphone is closed (Mac OS stopped recording)" :
		       "the microphone is open: Mac OS records from it");
		fflush(stdout);
		mic_state(m);
	}
}

/* The host's USB devices, for Settings > USB & Serial, with those on the Mac's ports marked */
static unsigned conf_usb_list(void *arg, struct launcher_usb *out, unsigned max, char *why, size_t why_size)
{
	struct machine *m = arg;
	usb_list(m);
	if (!m->usbhost)
		snprintf(why, why_size, "%s", m->usbhost_why);
	unsigned n = m->usb_listed_count < max ? m->usb_listed_count : max;
	for (unsigned k = 0; k < n; k++) {
		out[k] = (struct launcher_usb){ .info = m->usb_listed[k] };
		for (unsigned p = 0; p < OHCI_PORTS; p++) {
			const struct usbhost_info *on = usb_host_info(ohci_device(&m->ohci, p));
			out[k].connected |= on && !strcmp(on->id, m->usb_listed[k].id);
		}
	}
	return n;
}

/*
 * The menu's Settings: the machine this run is of, to change (launcher.h). It's the saved machine, in the
 * settings file, if that's what the run was started from (the launcher's Start, or `boot` with no
 * options): what's chosen is kept. A run started with options is its own: it changes a copy.
 */
static void settings_start(struct machine *m, const struct nk_boot_options *opt)
{
	if (!opt->apply)                /* (nothing to start again: what's chosen couldn't be applied) */
		return;
	m->conf = calloc(1, sizeof *m->conf);
	if (!m->conf)
		return;
	bool session = !opt->saved_machine || !m->settings_path[0];
	struct settings *file = m->settings;
	if (session) {
		/* the machine as the options made it (without the empty CD-ROM drive a window has of its own) */
		machinecfg_from_options(&m->running, opt, opt->rom_file, opt->share ? share_folder(opt->share) : NULL, true,
					true);
		if (opt->auto_cdrom && m->running.drives)
			m->running.drives--;
		settings_machine_absolute(&m->running);
		m->conf_own = calloc(1, sizeof *m->conf_own);
		if (!m->conf_own) {
			free(m->conf);
			m->conf = NULL;
			return;
		}
		settings_init(m->conf_own);
		m->conf_own->machine = m->running;
		if (m->settings) {              /* (what was used lately isn't the machine's: the file's are shown, and added to) */
			memcpy(m->conf_own->recents, m->settings->recents, sizeof m->settings->recents);
			memcpy(m->conf_own->recent, m->settings->recent, sizeof m->settings->recent);
		}
		file = m->conf_own;
	} else {
		/* the saved machine is what the run was started from: what's changed is changed in it */
		settings_machine_absolute(&m->settings->machine);
		m->running = m->settings->machine;
	}
	launcher_attach(m->conf, file, session ? NULL : m->settings_path, session, &m->running, machinecfg_check, NULL);
	m->conf->running_version = m->conf->early_version = m->early.version;
	launcher_usb_source(m->conf, conf_usb_list, m);
}

/* ... shown in the menu */
static void settings_state(struct machine *m)
{
	if (!m->conf)
		return;
	struct ui_launcher ui;
	m->conf->armed = m->apply_on_off;
	launcher_describe(m->conf, &ui);
	if (m->net.backend && m->net.bridged[0]) {
		ui.net_problem = false;
		snprintf(ui.net_info, sizeof ui.net_info, "Mac OS is on %s's network itself (bridged), with the address "
			 "your network gives it. Since it started: %lu packets sent, %lu received.", m->net.bridged,
			 m->net.sent, m->net.received);
	} else if (m->net.backend) {
		ui.net_problem = false;
		snprintf(ui.net_info, sizeof ui.net_info, "Mac OS has " NET_GUEST_ADDRESS ", and sees your computer as "
			 NET_GATEWAY_ADDRESS " (" NET_DNS_ADDRESS " answers DNS). Since it started: %lu packets sent, %lu received.",
			 m->net.sent, m->net.received);
	} else if (m->net_why[0]) {
		ui.net_problem = true;
		snprintf(ui.net_info, sizeof ui.net_info, "%s", m->net_why);
	}
	if (m->serial_on) {
		if (m->imagewriter_on) {
			say(ui.serial_info, sizeof ui.serial_info, "In use now: ImageWriter to PDF (Faster or Best, Automatic feed).");
		} else if (serial_is_open(&m->serial)) {
			say(ui.serial_info, sizeof ui.serial_info, "In use now: the Mac's serial port is %s%s%s.",
			    m->serial.pty ? "the pseudo-terminal " : "", m->serial.path,
			    m->serial.pty ? " (another program opens it to talk to the Mac)" : "");
		} else if (m->serial_why[0]) {
			ui.serial_problem = true;
			say(ui.serial_info, sizeof ui.serial_info, "The Mac's serial port has no device: %s", m->serial_why);
			if (!m->serial_told) {
				m->serial_told = true;
				say(m->conf->news, sizeof m->conf->news, "%s", ui.serial_info);
				ui.news[0] = '\0';
				say(ui.news, sizeof ui.news, "%s", ui.serial_info);
			}
		}
	}
	if (ui.armed && !ui.pending) {          /* (what was to be applied was taken back: Mac OS's shutting down just ends the run) */
		m->apply_on_off = m->conf->armed = ui.armed = false;
	}
	display_settings_state(m->display, &ui);
}

/*
 * What Settings changed that needs no restart is made so at once: a host USB device the Mac connects at startup
 * is connected, or let go of (`was` are the devices it had), and the ports forwarded to the guest are put in
 * place again. What goes wrong is said in Settings.
 */
static void settings_live(struct machine *m, enum ui_launch_what what, const struct settings_usb *was, unsigned was_usbs)
{
	const struct settings_machine *now = &m->conf->file->machine;
	if (what == UI_LAUNCH_USB_SET) {
		for (unsigned k = 0; k < was_usbs; k++) {
			if (settings_usb_find(now, was[k].spec) >= 0)
				continue;
			for (unsigned p = 0; p < OHCI_PORTS; p++) {
				const struct usbhost_info *on = usb_host_info(ohci_device(&m->ohci, p));
				if (on && usbhost_matches(on, was[k].spec)) {
					m->usb_lost[p][0] = '\0';
					usb_unplug(m, p, "");
				}
			}
		}
		for (unsigned k = 0; k < now->usbs; k++) {
			bool had = false, on = false;
			for (unsigned j = 0; j < was_usbs; j++)
				had |= !strcasecmp(was[j].spec, now->usb[k].spec);
			for (unsigned p = 0; p < OHCI_PORTS; p++) {
				const struct usbhost_info *i = usb_host_info(ohci_device(&m->ohci, p));
				on |= i && usbhost_matches(i, now->usb[k].spec);
			}
			if (had || on)
				continue;
			m->menu_status[0] = '\0';
			if (!usb_take(m, now->usb[k].spec, -1, true, false) && m->menu_status[0])
				say(m->conf->news, sizeof m->conf->news, "%s", m->menu_status);
		}
		usb_list(m);
	} else if ((what == UI_LAUNCH_FORWARD_ADD || what == UI_LAUNCH_FORWARD_REMOVE) && m->net.backend) {
		struct net_forward f[NET_MAX_FORWARDS];
		unsigned n = 0;
		for (unsigned k = 0; k < now->forwards; k++)
			if (machinecfg_forward_net(&now->forward[k], &f[n]))
				n++;
		forwards_set(m, f, n);
		if (m->forward_why[0])
			snprintf(m->conf->news, sizeof m->conf->news, "%s", m->forward_why);
	}
}

/*
 * Something done in Settings: made into the machine (and kept, if it's the saved one's), or the machine
 * restarted with it, which is the end of the run (nk_boot() gives it to its caller to run again).
 */
static void settings_event(struct machine *m, const struct display_event *ev, uint64_t now)
{
	enum ui_launch_what what = (enum ui_launch_what)ev->button;
	if (!m->conf)
		return;
	if (what != UI_LAUNCH_APPLY && what != UI_LAUNCH_APPLY_SHUTDOWN) {
		struct settings_usb was[SETTINGS_USBS];
		const unsigned was_usbs = m->conf->file->machine.usbs;
		memcpy(was, m->conf->file->machine.usb, sizeof was);
		launcher_do(m->conf, what, ev->x, ev->value, ev->path);
		if (what == UI_LAUNCH_SWITCH && ev->x == UI_SWITCH_SWAP_OPTION_COMMAND)
			display_swap_option_command(m->display, launcher_switch(m->conf, UI_SWITCH_SWAP_OPTION_COMMAND));
		settings_live(m, what, was, was_usbs);
		if (m->conf_own && m->settings && memcmp(m->settings->recent, m->conf_own->recent, sizeof m->settings->recent)) {
			char err[1200];         /* (a run of options keeps no machine, but what it used lately is kept) */
			memcpy(m->settings->recents, m->conf_own->recents, sizeof m->settings->recents);
			memcpy(m->settings->recent, m->conf_own->recent, sizeof m->settings->recent);
			if (m->settings_path[0])
				settings_save(m->settings, m->settings_path, err, sizeof err);
		}
		return;
	}
	struct ui_launcher ui;
	launcher_describe(m->conf, &ui);
	if (!ui.can_start || !ui.pending)
		return;
	m->paused = false;
	display_menu(m->display, false);
	follow_cursor(m, now);
	if (what == UI_LAUNCH_APPLY) {
		m->apply = m->quit = true;
		m->quit_why = "restarted to apply the settings";
		printf("settings: restarting to apply what was chosen\n");
	} else {
		m->apply_on_off = true;         /* (as the menu's Shut down...: Mac OS asks, and the run ends when it's off) */
		adb_power_key(&m->cuda.adb, true);
		adb_power_key(&m->cuda.adb, false);
		printf("settings: Mac OS is asked to shut down, and the Mac starts again with what was chosen\n");
	}
	fflush(stdout);
}

/* The window's own, chosen in the menu, kept with the machine's settings (the window has made them) */
static void settings_window(struct machine *m, enum ui_action action)
{
	if (!m->conf)
		return;
	if (action >= UI_SCALE && action <= UI_SCALE_LAST)
		launcher_do(m->conf, UI_LAUNCH_SCALE, 0, (int)(action - UI_SCALE), NULL);
	else if (action == UI_STATUS_BAR)
		launcher_do(m->conf, UI_LAUNCH_SWITCH, UI_SWITCH_STATUS_BAR, !launcher_switch(m->conf, UI_SWITCH_STATUS_BAR),
			    NULL);
	else if (action == UI_INTEGER_SCALE)
		launcher_do(m->conf, UI_LAUNCH_SWITCH, UI_SWITCH_INTEGER_SCALE,
			    !launcher_switch(m->conf, UI_SWITCH_INTEGER_SCALE), NULL);
	else if (action == UI_SEAMLESS)
		launcher_do(m->conf, UI_LAUNCH_SWITCH, UI_SWITCH_SEAMLESS, m->seamless_wanted, NULL);
	m->conf->news[0] = '\0';
}

static const char *seamless_why_not(const struct machine *m)
{
	if (!display_seamless_supported(m->display))
		return "Seamless mode isn't supported on this display backend";
	return NULL;
}

static bool fullscreen_3d_active(const struct machine *m)
{
	if (m->opengl.fs_saved)
		return true;
	for (unsigned i = 0; i < OPENGL_INSTANCES; i++)
		for (unsigned k = 0; k < OPENGL_CONTEXTS; k++)
			if (m->opengl.inst[i].ctx[k].used && m->opengl.inst[i].ctx[k].kind == 3)
				return true;
	int sw = (int)video_width(&m->video), sh = (int)video_height(&m->video);
	for (unsigned k = 0; k < RAVE_MAX_CONTEXTS; k++) {
		const struct rave_context *x = &m->rave.ctx[k];
		if (x->used && x->device_type == 1 && !x->clip &&
		    x->left <= 0 && x->top <= 0 && x->right >= sw && x->bottom >= sh)
			return true;
	}
	return false;
}

static bool seamless_can_engage(struct machine *m)
{
	return m->display && display_seamless_supported(m->display) && m->seamless_wanted && !m->scripted &&
	       m->os_up && m->helper.running && seamless_mbar_height(&m->mem) > 0 && !m->mouse_captured &&
	       !fullscreen_3d_active(m);
}

static void seamless_sync(struct machine *m)
{
	if (!m->display)
		return;
	bool active = seamless_can_engage(m);
	m->helper.seamless = active;
	m->helper.want_front = m->pippin.attached || m->isp_used || active;
	if (active != m->seamless_active) {
		m->seamless_active = active;
		if (!active) {
			seamless_reset(&m->seamless);
			m->seamless_was_active = false;
		} else {
			m->helper.front_known = false;
		}
		if (m->helper.running && m->helper.patched && !m->helper.old) {
			adb_key(&m->cuda.adb, WHEEL_WAKE_KEY, true);
			adb_key(&m->cuda.adb, WHEEL_WAKE_KEY, false);
		}
		printf("seamless: %s\n", active ? "on" :
		       m->seamless_wanted ? "waiting (needs the Finder, Blue Enhancements and the menu bar)" : "off");
		fflush(stdout);
	}
	display_seamless_state(m->display, m->seamless_wanted, m->seamless_active, m->seamless_show_desktop,
			       seamless_why_not(m));
}

/* What the menu shows: whether the mouse will be captured when the guest resumes, and news */
static void menu_state(struct machine *m)
{
	enum ui_mouse mouse = !m->cursor_hidden_ns ? UI_MOUSE_FOLLOWS :
			      m->mouse_released ? UI_MOUSE_RELEASED : UI_MOUSE_CAPTURED;
	display_menu_state(m->display, mouse, m->menu_status, m->throttle_mhz);
	seamless_sync(m);
	drives_state(m);
	pads_state(m);
	mic_state(m);
	display_right_click_state(m->display, !m->right_click_off);
	modem_state(m);
	usb_state(m);
	settings_state(m);
	display_tools_state(m->display, m->tools_offer, install_unofferable(&m->install));
}

/* The screen as a PNG on the Desktop (or here), named for when it was taken */
static void screenshot(struct machine *m)
{
	const char *home = getenv("HOME");
	char dir[256] = ".", stamp[64], path[400];
	struct stat st;
	if (home) {
		snprintf(dir, sizeof dir, "%s/Desktop", home);
		if (stat(dir, &st) != 0 || !S_ISDIR(st.st_mode))
			snprintf(dir, sizeof dir, ".");
	}
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	strftime(stamp, sizeof stamp, "%Y-%m-%d at %H.%M.%S", &tm);
	snprintf(path, sizeof path, "%s/blue %s.png", dir, stamp);
	for (int n = 2; stat(path, &st) == 0 && n < 100; n++)
		snprintf(path, sizeof path, "%s/blue %s (%d).png", dir, stamp, n);
	bool home_dir = home && strncmp(path, home, strlen(home)) == 0;
	if (video_screenshot(&m->video, path)) {
		snprintf(m->menu_status, sizeof m->menu_status, "Couldn't save %s%s", home_dir ? "~" : "",
			 path + (home_dir ? strlen(home) : 0));
		fprintf(stderr, "cannot write %s\n", path);
	} else {
		snprintf(m->menu_status, sizeof m->menu_status, "Saved %s%s", home_dir ? "~" : "",
			 path + (home_dir ? strlen(home) : 0));
		printf("screen saved to %s\n", path);
	}
}

/* A file put in a drive from the menu: among those used lately, as the launcher's choices are (kept in the file) */
static void remember_image(struct machine *m, enum settings_recent_kind kind, const char *path)
{
	char err[1200];
	if (!m->settings)
		return;
	settings_recent_add(m->settings, kind, path);
	if (m->conf_own)                        /* (a run of options has a machine of its own, and these are shown from it) */
		settings_recent_add(m->conf_own, kind, path);
	if (m->settings_path[0])
		settings_save(m->settings, m->settings_path, err, sizeof err);
}

/*
 * An image from the window, dropped on it or chosen with a drive's
 * Insert... in the menu (`want`; NULL `path`: the host has no file
 * chooser), goes in; if it can't, the menu says why (opened if need be).
 */
static void window_image(struct machine *m, const char *path, struct disk *want, uint64_t now)
{
	bool in = false;
	if (path)
		in = drive_insert(m, path, DRIVES_ANY, want);
	if (in)
		remember_image(m, want == &m->floppy ? SETTINGS_RECENT_FLOPPY : SETTINGS_RECENT_CDROM, path);
	else
		snprintf(m->menu_status, sizeof m->menu_status, "Drop an image on the window to put it in the %s",
			 drive_name(m, want));
	if (!in && !m->paused) {
		m->paused = true;
		follow_cursor(m, now);
		menu_state(m);
		display_menu(m->display, true);
		printf("paused (F12 resumes)\n");
	}
	menu_state(m);
}

/*
 * The user asks to quit (DISPLAY_EVENT_CLOSE: the window's close button,
 * Quit Blue in the menu bar or the Dock, logging out of macOS). Once Mac OS
 * has started up (the Finder has run), quitting would be pulling the plug,
 * so Blue asks first, over the screen (the menu closed, for it to be
 * answered): Shut Down presses the power key, as the menu's Shut Down...
 * does (Mac OS asks, applications may ask to save, and Blue quits when the
 * Mac turns itself off); Turn Off quits at once; Cancel (Esc) goes back, to
 * the installer's question or news if this was shown over it. Asked again
 * meanwhile, it just goes on asking: Turn Off is there, and a second click
 * on the close button shouldn't lose anyone's work. Before Mac OS has
 * started up there's nothing to lose but the startup, so Blue quits at
 * once; so it does in scripted runs (the script's input is all there is),
 * and without the menu's SDL (nothing to ask with).
 */
enum { QUIT_OVER_NOTHING, QUIT_OVER_QUESTION, QUIT_OVER_NEWS };

static void quit_asked(struct machine *m, uint64_t now)
{
	static const char question[] =
		"Mac OS is still running. Shut it down before Blue quits?\n\n"
		"Shut Down has Mac OS shut down properly (it asks first, and applications may ask to save "
		"their work), then Blue quits. Turn Off quits now, as if the power went: anything unsaved in "
		"Mac OS is lost.";
	if (m->prompting && m->prompt_quit)
		return;
	int over = !m->prompting ? QUIT_OVER_NOTHING : m->prompt_news ? QUIT_OVER_NEWS : QUIT_OVER_QUESTION;
	if (!m->os_up || m->scripted || !display_prompt(m->display, question, "Shut Down", "Cancel")) {
		m->quit = true;
		m->quit_why = "window closed";
		return;
	}
	display_prompt_alt(m->display, "Turn Off");
	m->prompting = m->prompt_quit = true;
	m->prompt_news = false;
	m->quit_over = over;
	printf("quit: Mac OS is running: asking whether to shut it down first\n");
	if (m->paused) {
		m->paused = false;
		display_menu(m->display, false);
		printf("resumed\n");
	}
	follow_cursor(m, now);          /* (the pointer is the prompt's) */
	fflush(stdout);
}

/* ... and the answer */
static void quit_answered(struct machine *m, enum ui_action action)
{
	int over = m->quit_over;
	m->prompt_quit = false;
	m->quit_over = QUIT_OVER_NOTHING;
	if (action == UI_PROMPT_ALT) {
		m->quit = true;
		m->quit_why = "turned off on quitting";
	} else if (action == UI_PROMPT_YES) {
		adb_power_key(&m->cuda.adb, true);
		adb_power_key(&m->cuda.adb, false);
		printf("quit: the power key pressed: Blue quits when Mac OS has shut down\n");
	} else {
		printf("quit: cancelled\n");
		m->install.ask |= over == QUIT_OVER_QUESTION && m->install.phase == INSTALL_ASKING;
		m->install.news_ready |= over == QUIT_OVER_NEWS;
		tools_show(m);
	}
	fflush(stdout);
}

/* What's chosen in the menu (the rest of it: Resume closes it, and fullscreen is the window's; Insert... has a path) */
static void menu_action(struct machine *m, enum ui_action action, const char *path, uint64_t now)
{
	switch (action) {
	case UI_RESTART:
	case UI_TURN_OFF:
		if (action == UI_RESTART) {
			m->restart = true;
		} else {
			m->quit = true;
			m->quit_why = "turned off from the menu";
		}
		m->paused = false;
		display_menu(m->display, false);
		follow_cursor(m, now);
		break;
	case UI_SHUT_DOWN:      /* the power key: Mac OS asks, and shuts down if told to (the run ends then) */
		adb_power_key(&m->cuda.adb, true);
		adb_power_key(&m->cuda.adb, false);
		m->paused = false;
		display_menu(m->display, false);
		follow_cursor(m, now);
		break;
	case UI_SCREENSHOT:
		screenshot(m);
		break;
	case UI_FULLSCREEN:
		if (m->seamless_wanted) {
			m->seamless_wanted = false;
			m->seamless_show_desktop = false;
			seamless_sync(m);
			settings_window(m, UI_SEAMLESS);
		}
		break;
	case UI_SEAMLESS:
		m->seamless_wanted = !m->seamless_wanted;
		if (!m->seamless_wanted)
			m->seamless_show_desktop = false;
		seamless_sync(m);
		settings_window(m, UI_SEAMLESS);
		break;
	case UI_SHOW_DESKTOP:
		m->seamless_show_desktop = !m->seamless_show_desktop;
		seamless_sync(m);
		break;
	case UI_CAPTURE_MOUSE:
	case UI_RELEASE_MOUSE:
		m->mouse_released = action == UI_RELEASE_MOUSE;
		break;
	case UI_MODEM_HANG_UP:
		if (m->modem_on) {
			update_device_time(m);
			modem_hangup(&m->modem);
			m->dev_dirty = true;
			modem_state(m);
		}
		break;
	case UI_PADS:
		m->pads_off = !m->pads_off;
		printf("pads: %s\n", m->pads_off ? "off (they do nothing in Mac OS)" : "on, as the keyboard and mouse");
		fflush(stdout);
		break;
	case UI_RIGHT_CLICK: {
		char err[1200];
		m->right_click_off = !m->right_click_off;
		m->settings->right_click_off = m->right_click_off;
		printf("mouse: the right button %s\n", m->right_click_off ? "is the Mac's second button" : "is a Control-click");
		if (m->settings_path[0] && settings_save(m->settings, m->settings_path, err, sizeof err))
			printf("mouse: the setting can't be kept: %s\n", err);
		fflush(stdout);
		break;
	}
	case UI_MIC:
		if (m->mic) {
			char err[1200];
			m->mic->off = !m->mic->off;
			m->settings->mic_off = m->mic->off;
			printf("mic: sound input %s\n", m->mic->off ? "off (Mac OS records silence)" : "on");
			if (m->settings_path[0] && settings_save(m->settings, m->settings_path, err, sizeof err))
				printf("mic: the setting can't be kept: %s\n", err);
			fflush(stdout);
		}
		break;
	case UI_PROMPT_YES:
	case UI_PROMPT_NO:
	case UI_PROMPT_ALT:
		m->prompting = false;
		if (m->prompt_quit)
			quit_answered(m, action);
		else if (!m->prompt_news)
			install_answer(&m->install, action == UI_PROMPT_YES ? INSTALL_YES :
				       action == UI_PROMPT_ALT ? INSTALL_NEVER : INSTALL_NOT_NOW, &m->helper);
		follow_cursor(m, now);
		break;
	case UI_SHARE_REFRESH:          /* (Mac OS puts it away as it runs) */
		if (share_refresh(m, true, true)) {
			m->paused = false;
			display_menu(m->display, false);
			follow_cursor(m, now);
		}
		break;
	case UI_INSTALL_TOOLS:          /* the offer, now (Don't Ask Again or not) */
		m->paused = false;
		display_menu(m->display, false);
		install_offer(&m->install);
		tools_show(m);
		follow_cursor(m, now);
		break;
	case UI_USB_REFRESH:
		usb_list(m);
		break;
	default:
		if (action >= UI_THROTTLE && action <= UI_THROTTLE_LAST) {
			m->throttle_mhz = m->realtime ? cpu_presets[action - UI_THROTTLE].mhz : 0;
			m->throttle_due = m->throttle_fraction = 0;
		} else if (action >= UI_USB_DISCONNECT && action <= UI_USB_DISCONNECT_LAST) {
			m->usb_lost[action - UI_USB_DISCONNECT][0] = '\0';
			usb_unplug(m, action - UI_USB_DISCONNECT, "");
		} else if (action >= UI_USB_CONNECT && action <= UI_USB_CONNECT_LAST &&
			   (unsigned)(action - UI_USB_CONNECT) < m->usb_listed_count) {
			m->menu_status[0] = '\0';
			usb_take(m, m->usb_listed[action - UI_USB_CONNECT].id, -1, true, false);
		}
		if (action >= UI_EJECT && action <= UI_EJECT_LAST && m->menu_drives[action - UI_EJECT])
			drive_eject(m, m->menu_drives[action - UI_EJECT]);
		else if (action >= UI_INSERT && action <= UI_INSERT_LAST && m->menu_drives[action - UI_INSERT])
			window_image(m, path, m->menu_drives[action - UI_INSERT], now);
		break;
	}
	menu_state(m);
}

/*
 * The status bar's lights. A device's lights for LED_HOLD_NS whenever it
 * moved data since the last frame (amber if it wrote), so that a single
 * request shows; a CD drive being asked whether there's a disc doesn't
 * count. The processor's is as bright as the share of the time the guest
 * didn't nap (without idle sleep the host never naps, and it's always lit),
 * and softly blue for the rest, while it naps.
 * Its speed is that of the instructions it ran: how many million a second
 * of the time spent running them (not drawing, on devices or napping),
 * timed in a random one of every RUN_SAMPLE runs (a clock read costs as
 * much as a short run) and worked out about once a second, if the guest
 * was busy enough for it to mean something; otherwise it stands. What the
 * devices read and wrote a second is worked out then too. Paused, nothing's
 * lit or moving.
 */
#define LED_HOLD_NS 100000000u
#define SPEED_EVERY_NS 1000000000u
#define SPEED_BUSY_NS 100000000u        /* (busy for less of a second than this: no speed shown) */
#define RUN_SAMPLE 32u

static void status_lights(struct machine *m, uint64_t now, bool paused)
{
	struct ui_status s;
	memset(&s, 0, sizeof s);
	/* bytes each device has read (or received) and written (or sent) */
	uint64_t in[UI_LEDS] = { 0 }, out[UI_LEDS] = { 0 };
	bool present[UI_LEDS] = { [UI_LED_CPU] = true, [UI_LED_NET] = m->net.backend != NULL,
				  [UI_LED_FLOPPY] = m->floppy.media };
	for (unsigned k = 0; k < m->disks; k++) {
		enum ui_led led = m->disk[k].cdrom ? UI_LED_CDROM : UI_LED_DISK;
		in[led] += m->disk[k].bytes_read;
		out[led] += m->disk[k].bytes_written;
		present[led] = true;
	}
	in[UI_LED_FLOPPY] = m->floppy.bytes_read;
	out[UI_LED_FLOPPY] = m->floppy.bytes_written;
	in[UI_LED_NET] = m->net.bytes_received;
	out[UI_LED_NET] = m->net.bytes_sent;
	for (int k = UI_LED_DISK; k < UI_LEDS; k++) {
		if (in[k] + out[k] != m->led_count[k])
			m->led_until[k] = now + LED_HOLD_NS;
		/* (the network's stays green: receiving, it sends all the while too) */
		if (out[k] != m->led_written[k] && k != UI_LED_NET)
			m->led_amber_until[k] = now + LED_HOLD_NS;
		m->led_count[k] = in[k] + out[k];
		m->led_written[k] = out[k];
		s.light[k].level = now < m->led_until[k] && !paused ? 255 : 0;
		s.light[k].write = now < m->led_amber_until[k];
		s.light[k].absent = !present[k];
	}
	s.light[UI_LED_FLOPPY].hidden = !m->has_floppy;         /* (dimmed while it's empty) */
	bool mic = m->mic && mic_open(m->mic);
	s.light[UI_LED_MIC] = (struct ui_light){ .level = mic ? 255 : 0, .write = true, .hidden = !mic };

	if (paused) {
		m->cpu_busy = 0;
		m->led_ns = 0;
	} else if (m->led_ns && now > m->led_ns) {
		uint64_t slept = m->idle_sleep ? m->idle_ns - m->led_idle_ns : 0, d = now - m->led_ns;
		uint64_t busy = slept < d ? d - slept : 0;
		m->busy_ns += busy;
		m->cpu_busy += ((float)busy / (float)d - m->cpu_busy) / 4;
		m->led_ns = now;
	} else {
		m->led_ns = now;
	}
	m->led_idle_ns = m->idle_ns;
	/* (in sixteenths, not to draw the window again for every flicker); the rest of the time, it naps */
	unsigned busy16 = (unsigned)(m->cpu_busy * 16 + 0.5f);
	s.light[UI_LED_CPU].level = (uint8_t)(busy16 * 255 / 16);
	if (m->idle_sleep && !paused)
		s.light[UI_LED_CPU].nap = (uint8_t)((16 - busy16) * 255 / 16);

	if (paused || !m->speed_ns || now - m->speed_ns >= SPEED_EVERY_NS) {
		if (paused) {
			memset(m->rate_in, 0, sizeof m->rate_in);
			memset(m->rate_out, 0, sizeof m->rate_out);
			m->speed_mhz = 0;
		} else if (m->speed_ns) {
			double secs = (double)(now - m->speed_ns) / 1e9;
			for (int k = 0; k < UI_LEDS; k++) {
				uint64_t i = in[k] - m->rate_from_in[k], o = out[k] - m->rate_from_out[k];
				m->rate_in[k] = in[k] >= m->rate_from_in[k] ? (uint64_t)((double)i / secs + 0.5) : 0;
				m->rate_out[k] = out[k] >= m->rate_from_out[k] ? (uint64_t)((double)o / secs + 0.5) : 0;
			}
			if (m->busy_ns < SPEED_BUSY_NS)
				m->speed_mhz = 0;       /* (napping: no speed to show) */
			else if (m->run_ns)
				m->speed_mhz = (uint32_t)(m->run_insns * 1000u / m->run_ns);
		}
		m->speed_ns = paused ? 0 : now;         /* (0: the next frame starts again) */
		m->busy_ns = m->run_ns = m->run_insns = 0;
		memcpy(m->rate_from_in, in, sizeof in);
		memcpy(m->rate_from_out, out, sizeof out);
	}
	memcpy(s.in, m->rate_in, sizeof s.in);
	memcpy(s.out, m->rate_out, sizeof s.out);
	s.mhz = m->speed_mhz;
	display_status(m->display, &s);
}

/*
 * BLUE_WINDOW_PROFILE: every second of host time, how many frames the
 * window was handed and how much of the screen changed in them, and where
 * showing them took the host's time: on this thread, which stops the Mac
 * meanwhile (finding and copying the changes, the rest of the frame's
 * hand-over and the input), and on the window's; in milliseconds a frame,
 * of the host clock and, in brackets, of the thread's processor time.
 */
static void window_profile(struct machine *m, uint64_t now)
{
	if (!m->wp_ns) {
		m->wp_ns = m->wp_start_ns = now;
		m->wp_idle_ns = m->idle_ns;
		m->wp_unwatched = m->mem.unwatched;
		display_times(m->display, &m->wp_display);
		return;
	}
	if (now - m->wp_ns < 1000000000u)
		return;
	struct display_times t;
	display_times(m->display, &t);
	double s = (double)(now - m->wp_ns) * 1e-9, f = m->wp_frames ? (double)m->wp_frames : 1;
	double idle = (double)(m->idle_ns - m->wp_idle_ns) * 1e-9, busy = s - idle > 1e-3 ? s - idle : 1e-3;
	static const char *const names[DISPLAY_TIMES] = { "convert", "upload", "draw", "present", "events" };
	printf("window @%.1f s: %.1f frames/s, %.1f changed (%.0f rows, %.2f MB a frame), %.1f pages seen written a frame; "
	       "the Mac stopped %.3f ms a frame [%.3f], %.2f%% of the time, %.2f%% of its busy time: "
	       "changes %.3f [%.3f], input %.3f [%.3f]; the window's thread",
	       (double)(now - m->wp_start_ns) * 1e-9, (double)m->wp_frames / s, (double)m->wp_changed / s,
	       m->wp_changed ? (double)m->wp_rows / (double)m->wp_changed : 0.0,
	       m->wp_changed ? (double)m->wp_bytes / (double)m->wp_changed * 1e-6 : 0.0,
	       (double)(m->mem.unwatched - m->wp_unwatched) / f, (double)m->wp_ns_in * 1e-6 / f, (double)m->wp_cpu_in * 1e-6 / f, (double)m->wp_ns_in * 1e-7 / s,
	       (double)m->wp_ns_in * 1e-7 / busy, (double)m->wp_changes_ns * 1e-6 / f,
	       (double)m->wp_changes_cpu * 1e-6 / f, (double)m->wp_input_ns * 1e-6 / f,
	       (double)m->wp_input_cpu * 1e-6 / f);
	for (unsigned k = 0; k < DISPLAY_TIMES; k++)
		printf("%s %s %.3f [%.3f]", k ? "," : "", names[k], (double)(t.ns[k] - m->wp_display.ns[k]) * 1e-6 / f,
		       (double)(t.cpu_ns[k] - m->wp_display.cpu_ns[k]) * 1e-6 / f);
	unsigned long taken = t.frames - m->wp_display.frames;
	printf("; %.1f frames taken/s, shown %.3f ms after (at most %.3f), %.1f draws/s\n", (double)taken / s,
	       taken ? (double)(t.latency_ns - m->wp_display.latency_ns) * 1e-6 / (double)taken : 0.0,
	       (double)t.latency_max_ns * 1e-6, (double)(t.draws - m->wp_display.draws) / s);
	m->wp_ns = now;
	m->wp_idle_ns = m->idle_ns;
	m->wp_unwatched = m->mem.unwatched;
	m->wp_display = t;
	m->wp_frames = m->wp_changed = m->wp_rows = m->wp_bytes = 0;
	m->wp_ns_in = m->wp_cpu_in = m->wp_changes_ns = m->wp_changes_cpu = m->wp_input_ns = m->wp_input_cpu = 0;
}

/*
 * Hands the window a frame of the screen: the rows that have changed since
 * the last (all of them when its mode or colours change, and once a second
 * if nothing has changed), and the pointer, if Mac OS has the display
 * driver draw it; then feeds the window's input to the guest. The window
 * converts, draws and presents on its own thread meanwhile. While the menu
 * is open, the guest stays paused here.
 */
static void display_frame(struct machine *m, uint64_t now)
{
	uint64_t cpu0 = m->window_profile ? thread_ns() : 0;
	unsigned w = video_width(&m->video), h = video_height(&m->video), bpp = video_bpp(&m->video);
	size_t rb = video_row_bytes(&m->video);
	unsigned rows = rb * h > m->video.fb_size ? (unsigned)(m->video.fb_size / rb) : h;
	status_lights(m, now, false);   /* (drawn with the screen, if that's drawn) */
	if (m->opengl.prof)
		fprintf(m->opengl.prof, "d %llu\n", (unsigned long long)now);
	const struct video_cursor *c = &m->video.cursor;
	struct display_cursor pointer = {
		.visible = m->video.hw_cursor && c->set && c->visible,
		.x = c->x,
		.y = c->y,
		.width = c->width,
		.height = c->height,
		.pixels = c->pixels,
		.image = c->images,
	};
	display_cursor(m->display, &pointer);
	bool follows = m->helper.running && helper_can_resize(&m->helper) && !m->scripted;   /* see follow_window() */
	if (follows != m->window_follows) {
		m->window_follows = follows;
		display_follow(m->display, follows);
	}
	seamless_sync(m);
	struct display_frame *f = display_frame_begin(m->display, w, h, bpp, rb);
	if (f) {
		bool all = !f->kept || now - m->shown_ns >= 1000000000u ||
			   memcmp(m->shown_clut, m->video.clut, sizeof m->shown_clut) != 0 ||
			   m->shown_gamma != m->video.gamma_serial;
		if (all) {
			memcpy(m->shown_clut, m->video.clut, sizeof m->shown_clut);
			m->shown_gamma = m->video.gamma_serial;
			video_palette(&m->video, &f->palette);
		}
		unsigned n = video_copy_changes(&m->video, f->pixels, f->changed, rows, all, !m->window_compare);
		if (m->seamless_active) {
			bool btn = (m->cuda.adb.button_count ? m->cuda.adb.buttons[m->cuda.adb.button_count - 1]
							     : m->cuda.adb.button) ||
				   usbmouse_buttons(m->usbmouse) != 0;
			seamless_update(&m->seamless, &m->mem, f->pixels, f->changed, all, w, rows, bpp, rb,
					m->host_focused, btn, m->seamless_show_desktop);
			display_frame_mask(m->display, m->seamless.mask, m->seamless.row_words, m->seamless.rects,
					   m->seamless.nrects, m->seamless.generation, m->seamless_show_desktop);
		} else {
			display_frame_mask(m->display, NULL, 0, NULL, 0, 0, false);
		}
		display_frame_end(m->display);
		if (m->seamless_active && m->seamless.has_valid && m->helper.finder_known && m->helper.front_known) {
			bool finder = helper_finder_front(&m->helper);
			bool edge = !m->seamless_was_active || (m->host_focused && !m->seamless_was_focused) ||
				    (finder && !m->seamless_was_finder);
			if (edge && !m->seamless_show_desktop && finder && m->seamless.windows == 0 &&
			    m->helper.running && m->helper.patched && !m->helper.old &&
			    m->helper.open_kind == HELPER_OPEN_NONE)
				m->helper.open_kind = HELPER_OPEN_STARTUP;
			m->seamless_was_active = true;
			m->seamless_was_focused = m->host_focused;
			m->seamless_was_finder = finder;
		}
		if (n) {
			m->shown_ns = now;
			m->wp_changed++;
			m->wp_rows += n;
			m->wp_bytes += n * rb;
		}
	}
	m->wp_frames++;
	uint64_t t0 = 0, c0 = 0;
	if (m->window_profile) {
		t0 = host_ns();
		c0 = thread_ns();
		m->wp_changes_ns += t0 - now;
		m->wp_changes_cpu += c0 - cpu0;
	}
	display_input(m, now);
	if (m->clip.enabled && !m->scripted) {          /* what Mac OS copied, to the host */
		const char *text = clip_take(&m->clip);
		uint8_t key;
		bool down;
		if (text)
			display_set_clipboard(m->display, text);
		while (clip_held_key(&m->clip, now, &key, &down)) {
			adb_key(&m->cuda.adb, key, down);
			fast_start_input(m, key & 0x7F, down);
		}
	}
	if (m->window_profile) {
		uint64_t t1 = host_ns(), c1 = thread_ns();
		m->wp_input_ns += t1 - t0;
		m->wp_input_cpu += c1 - c0;
		m->wp_ns_in += t1 - now;
		m->wp_cpu_in += c1 - cpu0;
		window_profile(m, now);
	}
	if (m->paused)
		stay_paused(m);
}

/*
 * The menu (F12) pauses the guest: nothing but the menu runs until it's
 * closed. In real time, guest time doesn't count the pause (so the Mac's
 * clock is that much behind afterwards).
 */
static void stay_paused(struct machine *m)
{
	uint64_t from = host_ns();
	status_lights(m, from, true);
	while (m->paused && !m->quit) {
		display_wait(m->display, 1000000000u / 60);
		display_input(m, host_ns());
		usb_helper_poll(m);
	}
	m->start_ns += host_ns() - from;
}

/* ADB key codes, for the secondary button and the scroll wheel */
#define ADB_CONTROL 0x36
#define ADB_LEFT 0x3B
#define ADB_RIGHT 0x3C
#define ADB_DOWN 0x3D
#define ADB_UP 0x3E
#define WHEEL_WAIT (TIMEBASE_HZ / 4)           /* (how long the wheel's lines wait for the program in front) */

/*
 * The scroll wheel (wheel.h): its lines for Blue Enhancements to scroll the
 * window under the pointer by, as the program in front next looks for an
 * event; those it doesn't scroll by (or doesn't take: a program that
 * doesn't look), and all of them without it, as the arrow keys, a press a
 * line
 */
static void wheel_keys_now(struct machine *m)
{
	int32_t d[2];
	if (!wheel_keys(&m->wheel, &d[0], &d[1]))
		return;
	for (unsigned k = 0; k < 2; k++) {
		uint8_t key = k ? (d[k] > 0 ? ADB_UP : ADB_DOWN) : (d[k] > 0 ? ADB_RIGHT : ADB_LEFT);
		for (int32_t n = d[k] < 0 ? -d[k] : d[k]; n > 0; n--) {
			adb_key(&m->cuda.adb, key, true);
			adb_key(&m->cuda.adb, key, false);
		}
	}
}

static void wheel_in(struct machine *m, int32_t dx, int32_t dy)
{
	bool scroll = m->wheel.enabled && m->helper.running && m->helper.patched && !m->helper.old;
	wheel_turn(&m->wheel, dx, dy, m->cpu.tb, scroll);
	if (wheel_wake(&m->wheel)) {
		adb_key(&m->cuda.adb, WHEEL_WAKE_KEY, true);
		adb_key(&m->cuda.adb, WHEEL_WAKE_KEY, false);
	}
	wheel_keys_now(m);
}

static void wheel_sync(struct machine *m)
{
	if (!m->helper.running || !m->helper.patched)
		wheel_expire(&m->wheel, m->cpu.tb, 0);
	else
		wheel_expire(&m->wheel, m->cpu.tb, WHEEL_WAIT);
	wheel_in(m, 0, 0);
}

/* The window's input, for the guest (or the menu) */
static void display_input(struct machine *m, uint64_t now)
{
	struct display_event ev;
	follow_cursor(m, now);
	if (!m->os_up && finder_current(m))     /* (quitting asks first from now on: see quit_asked()) */
		m->os_up = true;
	while (display_poll(m->display, &ev)) {
		switch (ev.type) {
		case DISPLAY_EVENT_QUIT:
			m->quit = true;
			m->quit_why = "told to quit (SIGINT or SIGTERM)";
			break;
		case DISPLAY_EVENT_CLOSE:
			quit_asked(m, now);
			break;
		case DISPLAY_EVENT_MENU:
			m->paused = !m->paused;
			follow_cursor(m, now);          /* (paused: the pointer goes) */
			m->menu_status[0] = '\0';
			if (m->conf)
				m->conf->news[0] = '\0';
			if (m->paused && m->usb_allowed)
				usb_list(m);
			menu_state(m);
			display_menu(m->display, m->paused);
			printf("%s\n", m->paused ? "paused (F12 resumes)" : "resumed");
			fflush(stdout);
			follow_cursor(m, now);          /* (resumed: it may be captured again) */
			break;
		case DISPLAY_EVENT_MENU_ACTION:
			if (ev.action == UI_PAD_EDIT)
				pad_edit(m, &ev);
			else if (ev.action == UI_LAUNCH) {
				settings_event(m, &ev, now);
				menu_state(m);
			} else if (ev.action == UI_STATUS_BAR || ev.action == UI_INTEGER_SCALE ||
				   (ev.action >= UI_SCALE && ev.action <= UI_SCALE_LAST)) {
				settings_window(m, ev.action);
				menu_state(m);
			} else {
				menu_action(m, ev.action, ev.path, now);
			}
			break;
		/* (a script drives scripted runs: the host's input would change what they do) */
		case DISPLAY_EVENT_KEY:
			/* (held a moment while Mac OS hears of the host's new clipboard: see clip_hold_key()) */
			if (!m->scripted && !clip_hold_key(&m->clip, ev.adb_key, ev.down, now)) {
				adb_key(&m->cuda.adb, ev.adb_key, ev.down);
				fast_start_input(m, ev.adb_key & 0x7F, ev.down);
			}
			break;
		case DISPLAY_EVENT_MOUSE_MOVE:
			if (m->scripted)
				break;
			if (m->mouse_captured) {
				if (usbmouse_active(m->usbmouse)) {
					if (usbmouse_move(m->usbmouse, ev.dx, ev.dy)) {
						ohci_wake(&m->ohci);
						m->dev_dirty = true;
					}
				} else {
					adb_mouse_move(&m->cuda.adb, ev.dx, ev.dy);
				}
			} else {
				move_mouse_to(m, ev.x, ev.y);
			}
			break;
		case DISPLAY_EVENT_MOUSE_BUTTON:
			if (ev.button < 0 || ev.button > 2 || m->scripted)
				break;
			if (m->mouse_released && ev.down) {
				/* a click takes the pointer back (and isn't the guest's, if that captures it) */
				m->mouse_released = false;
				follow_cursor(m, now);
				if (m->mouse_captured)
					break;
			}
			if (ev.button == 2) {
				/* the secondary button: a Control-click on the desktop when enabled, else a real USB right-click
				 * (a press that began as a Control-click still releases Control cleanly) */
				if (right_click_acts(m->right_click_off, m->control_click, ev.down, m->mouse_captured)) {
					m->control_click = ev.down;
					if (!m->mouse_captured)
						move_mouse_to(m, ev.x, ev.y);
					if (ev.down)
						adb_key(&m->cuda.adb, ADB_CONTROL, true);
					adb_mouse_button(&m->cuda.adb, ev.down);
					if (!ev.down)
						adb_key(&m->cuda.adb, ADB_CONTROL, false);
					fast_start_input(m, -1, ev.down);
					break;
				}
				if ((m->right_click_off || m->mouse_captured || (usbmouse_buttons(m->usbmouse) & 2)) &&
				    usbmouse_active(m->usbmouse)) {
					if (!m->mouse_captured)
						move_mouse_to(m, ev.x, ev.y);
					if (usbmouse_button(m->usbmouse, 1, ev.down)) {
						ohci_wake(&m->ohci);
						m->dev_dirty = true;
					}
					fast_start_input(m, -1, ev.down);
				}
				break;
			}
			if (ev.button == 1) {
				if (usbmouse_active(m->usbmouse) || (usbmouse_buttons(m->usbmouse) & 4)) {
					if (!m->mouse_captured)
						move_mouse_to(m, ev.x, ev.y);
					if (usbmouse_button(m->usbmouse, 2, ev.down)) {
						ohci_wake(&m->ohci);
						m->dev_dirty = true;
					}
					fast_start_input(m, -1, ev.down);
				}
				break;
			}
			if (!m->mouse_captured)
				move_mouse_to(m, ev.x, ev.y);
			if (usbmouse_active(m->usbmouse) || (usbmouse_buttons(m->usbmouse) & 1)) {
				if (usbmouse_button(m->usbmouse, 0, ev.down)) {
					ohci_wake(&m->ohci);
					m->dev_dirty = true;
				}
			} else {
				adb_mouse_button(&m->cuda.adb, ev.down);
			}
			fast_start_input(m, -1, ev.down);
			break;
		case DISPLAY_EVENT_WHEEL:
			if (m->scripted || m->paused)
				break;
			if (m->mouse_captured) {
				m->usb_wheel_rem += ev.dy;
				int ticks = m->usb_wheel_rem / WHEEL_LINE;
				m->usb_wheel_rem -= ticks * WHEEL_LINE;
				if (ticks && usbmouse_active(m->usbmouse) && usbmouse_wheel(m->usbmouse, ticks)) {
					ohci_wake(&m->ohci);
					m->dev_dirty = true;
				}
				break;
			}
			wheel_in(m, ev.dx, ev.dy);
			break;
		case DISPLAY_EVENT_PAD_ADDED:   /* (a scripted run's are the script's own virtual ones: see pad_script()) */
			if (!m->scripted || ev.value)
				pad_plugged(m, ev.pad, ev.path, ev.guid, true);
			break;
		case DISPLAY_EVENT_PAD_REMOVED:
			if (ev.pad >= 0 && ev.pad < PAD_MAX && m->pad_window[ev.pad])
				pad_unplugged(m, (unsigned)ev.pad);
			break;
		case DISPLAY_EVENT_PAD_BUTTON:
		case DISPLAY_EVENT_PAD_AXIS:
			if (ev.pad >= 0 && ev.pad < PAD_MAX && m->pad_window[ev.pad])
				pad_changed(m, (unsigned)ev.pad, ev.type == DISPLAY_EVENT_PAD_AXIS, (unsigned)ev.button,
					    ev.type == DISPLAY_EVENT_PAD_AXIS ? ev.value : ev.down);
			break;
		case DISPLAY_EVENT_RELEASE_MOUSE:
			if (m->mouse_captured) {
				m->mouse_released = true;
				follow_cursor(m, now);
			}
			break;
		case DISPLAY_EVENT_CLIPBOARD:
			if (m->clip.enabled && !m->scripted) {
				char *text = display_clipboard(m->display);
				clip_host_text(&m->clip, text);
				free(text);
			}
			break;
		case DISPLAY_EVENT_FOCUS:
			m->host_focused = ev.down;
			break;
		case DISPLAY_EVENT_EJECT:
			if (!m->scripted)
				eject_key(m);
			break;
		case DISPLAY_EVENT_RESIZE:      /* see follow_window(); scripted runs keep their screen */
			if (ev.x > 0 && ev.y > 0 && !m->scripted) {
				m->want_w = (unsigned)ev.x;
				m->want_h = (unsigned)ev.y;
				m->want_ns = ev.value ? 0 : host_ns();
			}
			break;
		case DISPLAY_EVENT_DROP_FILE:   /* into a drive */
			if (!m->scripted)
				window_image(m, ev.path, NULL, now);
			break;
		default:
			break;
		}
	}
}

/* A script's change to the shared folder, as if made on the host: "NAME TEXT", NAME (in the folder) holding TEXT */
static void share_host_file(struct machine *m, const char *arg)
{
	const char *space = strchr(arg, ' ');
	char path[1400];
	if (!m->drives.folder || !space || space == arg || strstr(arg, "..") == arg || strstr(arg, "/..")) {
		fprintf(stderr, "input script: share file NAME TEXT (with a shared folder)\n");
		return;
	}
	snprintf(path, sizeof path, "%s/%.*s", share_folder(m->drives.folder), (int)(space - arg), arg);
	FILE *f = fopen(path, "w");
	bool ok = f && fputs(space + 1, f) >= 0;
	if (f && fclose(f))
		ok = false;
	if (ok)
		printf("share: %s written as if on the host, at instruction %llu\n", path,
		       (unsigned long long)m->cpu.icount);
	else
		fprintf(stderr, "input script: cannot write %s\n", path);
}

/* Scripted input (for headless runs and tests) */
struct script_event {
	uint64_t at;                    /* instruction count, or host ns for a timed script */
	char cmd[16];
	int a, b;
	char arg[256];
};

struct script {
	struct script_event *ev;
	size_t count, next;
	bool timed;                     /* times are host seconds ("12.5s"), for real-time runs */
};

static int script_cmp(const void *x, const void *y)
{
	const struct script_event *a = x, *b = y;
	return a->at < b->at ? -1 : a->at > b->at;
}

/* The text after a command (and a space): \n, \r and \\ stand for a newline, a CR and a backslash */
static void script_text(const char *rest, char *out, size_t size)
{
	size_t n = 0;
	if (*rest == ' ')
		rest++;
	for (; *rest && *rest != '\n' && n + 1 < size; rest++) {
		char ch = *rest;
		if (ch == '\\' && (rest[1] == 'n' || rest[1] == 'r' || rest[1] == '\\')) {
			rest++;
			ch = *rest == 'n' ? '\n' : *rest == 'r' ? '\r' : '\\';
		}
		out[n++] = ch;
	}
	out[n] = '\0';
}

static int script_load(struct script *s, const char *path)
{
	FILE *f = fopen(path, "r");
	if (!f) {
		perror(path);
		return -1;
	}
	char line[512];
	size_t cap = 0;
	bool counted = false;
	while (fgets(line, sizeof line, f)) {
		struct script_event e = { 0 };
		double at;
		char unit[2] = "";
		if (line[0] == '#')
			continue;
		if (sscanf(line, "%lfs %15s", &at, e.cmd) == 2) {
			unit[0] = 's';
			e.at = (uint64_t)(at * 1e9);
		} else if (sscanf(line, "%lf %15s", &at, e.cmd) == 2) {
			e.at = (uint64_t)at;
		} else {
			continue;
		}
		if (unit[0])
			s->timed = true;
		else
			counted = true;
		const char *rest = strstr(line, e.cmd) + strlen(e.cmd);
		if (strcmp(e.cmd, "screenshot") == 0 || strcmp(e.cmd, "tools") == 0) {
			sscanf(rest, " %255s", e.arg);
		} else if (strcmp(e.cmd, "clipboard") == 0) {
			script_text(rest, e.arg, sizeof e.arg);
		} else if (strcmp(e.cmd, "key") == 0) {
			sscanf(rest, " %x %255s", (unsigned *)&e.a, e.arg);
		} else if (strcmp(e.cmd, "floppy") == 0 || strcmp(e.cmd, "cdrom") == 0) {
			/* floppy insert FILE (the rest of the line), floppy eject; cdrom insert FILE, cdrom eject */
			e.a = sscanf(rest, " insert %255[^\n]", e.arg) == 1 ? 1 : strstr(rest, "eject") ? 2 : 0;
			for (size_t n = strlen(e.arg); n && (e.arg[n - 1] == ' ' || e.arg[n - 1] == '\r'); n--)
				e.arg[n - 1] = '\0';
		} else if (strcmp(e.cmd, "mic") == 0) {
			/* mic play FILE (the rest of the line), mic stop */
			e.a = sscanf(rest, " play %255[^\n]", e.arg) == 1 ? 1 : strstr(rest, "stop") ? 2 : 0;
			for (size_t n = strlen(e.arg); n && (e.arg[n - 1] == ' ' || e.arg[n - 1] == '\r'); n--)
				e.arg[n - 1] = '\0';
		} else if (strcmp(e.cmd, "share") == 0) {
			/* share eject, share refresh; share file NAME TEXT (the rest of the line, as for clipboard) */
			char what[16] = "";
			int n = 0;
			sscanf(rest, " %15s%n", what, &n);
			e.a = !strcmp(what, "eject") ? 1 : !strcmp(what, "refresh") ? 2 : !strcmp(what, "file") ? 3 : 0;
			if (e.a == 3)
				script_text(rest + n, e.arg, sizeof e.arg);
		} else if (strcmp(e.cmd, "modem") == 0) {
			/* modem ring, modem pickup, modem hangup; modem recv TEXT (the rest of the line, with \xHH too) */
			char what[16] = "";
			int n = 0;
			sscanf(rest, " %15s%n", what, &n);
			e.a = !strcmp(what, "ring") ? 1 : !strcmp(what, "pickup") ? 2 : !strcmp(what, "recv") ? 3 :
			      !strcmp(what, "hangup") ? 4 : 0;
			if (e.a == 3) {
				const char *t = rest + n + (rest[n] == ' ');
				snprintf(e.arg, sizeof e.arg, "%.*s", (int)strcspn(t, "\r\n"), t);
			}
		} else if (strcmp(e.cmd, "usb") == 0) {
			/* usb connect FILE (the test disk: the rest of the line), usb disconnect [PORT] */
			e.a = sscanf(rest, " connect %255[^\n]", e.arg) == 1 ? 1 : strstr(rest, "disconnect") ? 2 : 0;
			if (e.a == 2)
				sscanf(rest, " disconnect %d", &e.b);
			for (size_t n = strlen(e.arg); n && (e.arg[n - 1] == ' ' || e.arg[n - 1] == '\r'); n--)
				e.arg[n - 1] = '\0';
		} else if (strcmp(e.cmd, "wheel") == 0) {
			/* wheel DX DY: lines (or parts of one) right and up, in the host's units */
			double dx = 0, dy = 0;
			sscanf(rest, " %lf %lf", &dx, &dy);
			e.a = (int)lround(dx * WHEEL_LINE);
			e.b = (int)lround(dy * WHEEL_LINE);
		} else if (strcmp(e.cmd, "usbbutton") == 0) {
			sscanf(rest, " %d %15s", &e.a, e.arg);
		} else if (strcmp(e.cmd, "pad") == 0) {
			/* pad N plug [NAME], pad N unplug, pad N button NAME down|up, pad N axis NAME VALUE */
			e.a = -1;
			sscanf(rest, " %d %255[^\n#]", &e.a, e.arg);
			for (size_t n = strlen(e.arg); n && (e.arg[n - 1] == ' ' || e.arg[n - 1] == '\r'); n--)
				e.arg[n - 1] = '\0';
		} else {
			sscanf(rest, " %d %d", &e.a, &e.b);
		}
		if (strcmp(e.cmd, "click") == 0 || strcmp(e.cmd, "dblclick") == 0) {
			/* move, then press once the cursor has followed (a few VBLs); presses are
			 * 0.2 s and 0.1 s apart in instruction time (16.6 million per second) */
			bool dbl = strcmp(e.cmd, "dblclick") == 0;
			static const uint64_t insns[4] = { 5000000u, 8000000u, 10000000u, 13000000u };
			uint64_t times[4];
			for (unsigned k = 0; k < 4; k++)       /* (in seconds: the same, at 16.6 million per second) */
				times[k] = unit[0] ? insns[k] * 1000000000u / TIMEBASE_HZ : insns[k];
			if (s->count + 5 > cap) {
				cap = cap ? 2 * cap + 5 : 16;
				s->ev = realloc(s->ev, cap * sizeof *s->ev);
			}
			strcpy(e.cmd, "move");
			s->ev[s->count++] = e;
			for (unsigned k = 0; k < (dbl ? 4u : 2u); k++) {
				struct script_event b = { .at = e.at + times[k] };
				strcpy(b.cmd, k % 2 ? "up" : "down");
				s->ev[s->count++] = b;
			}
			continue;
		}
		if (s->count + 1 > cap) {
			cap = cap ? 2 * cap : 16;
			s->ev = realloc(s->ev, cap * sizeof *s->ev);
		}
		s->ev[s->count++] = e;
	}
	fclose(f);
	if (counted && s->timed) {
		fprintf(stderr, "%s: times are either all instruction counts or all seconds\n", path);
		return -1;
	}
	if (s->count)
		qsort(s->ev, s->count, sizeof *s->ev, script_cmp);
	return 0;
}

/*
 * The script's pads: in a window, virtual ones of SDL's, which come to the
 * machine as a real one's would (see display_pad_virtual()); otherwise put
 * in directly. (A button's down and up have to be separate commands.)
 */
static void pad_script_change(struct machine *m, unsigned n, enum display_pad_op op, unsigned which, int value)
{
	if (m->display && display_pad_virtual(m->display, op, n, which, value))
		return;
	pad_changed(m, n, op == DISPLAY_PAD_AXIS, which, value);
}

static void pad_script(struct machine *m, int n, const char *arg)
{
	char what[16] = "", name[32] = "", dir[16] = "";
	double v = 0;
	if (n >= 0 && n < PAD_MAX && sscanf(arg, "%15s", what) == 1) {
		if (!strcmp(what, "plug") || !strcmp(what, "unplug")) {
			bool in = what[0] == 'p';
			if (m->display && display_pad_virtual(m->display, DISPLAY_PAD_PLUG, (unsigned)n, 0, in))
				return;
			const char *label = arg + strlen(what);
			while (*label == ' ')
				label++;
			if (in)
				pad_plugged(m, n, *label ? label : "Scripted controller", NULL, false);
			else if (!m->pad_window[n])
				pad_unplugged(m, (unsigned)n);
			return;
		}
		int k;
		if (!strcmp(what, "button") && sscanf(arg, "%*s %31s %15s", name, dir) == 2 &&
		    (k = pad_button_named(name)) >= 0 && (!strcmp(dir, "down") || !strcmp(dir, "up"))) {
			pad_script_change(m, (unsigned)n, DISPLAY_PAD_BUTTON, (unsigned)k, !strcmp(dir, "down"));
			return;
		}
		if (!strcmp(what, "axis") && sscanf(arg, "%*s %31s %lf", name, &v) == 2 && (k = pad_axis_named(name)) >= 0) {
			v = v < -1 ? -1 : v > 1 ? 1 : v;
			pad_script_change(m, (unsigned)n, DISPLAY_PAD_AXIS, (unsigned)k, (int)lround(v * 32767));
			return;
		}
	}
	fprintf(stderr, "input script: pad %d %s: pad N (0 to %d) plug [NAME], unplug, button NAME down|up, or axis "
		"NAME VALUE (-1 to 1), with SDL's names (a, dpup, leftshoulder; leftx, righttrigger)\n", n, arg,
		PAD_MAX - 1);
}

static void script_run(struct machine *m, struct script *s)
{
	uint64_t now = s->timed ? host_ns() - m->start_ns : m->cpu.icount;
	while (s->next < s->count && s->ev[s->next].at <= now) {
		const struct script_event *e = &s->ev[s->next++];
		if (strcmp(e->cmd, "move") == 0) {
			move_mouse_to(m, e->a, e->b);
		} else if (strcmp(e->cmd, "motion") == 0) {    /* as the mouse moved, captured (see follow_cursor()) */
			adb_mouse_move(&m->cuda.adb, e->a, e->b);
		} else if (strcmp(e->cmd, "wheel") == 0) {     /* the scroll wheel turned: lines right and up */
			wheel_in(m, e->a, e->b);
		} else if (strcmp(e->cmd, "press") == 0) {
			move_mouse_to(m, e->a, e->b);
			adb_mouse_button(&m->cuda.adb, true);
			fast_start_input(m, -1, true);
		} else if (strcmp(e->cmd, "down") == 0) {
			adb_mouse_button(&m->cuda.adb, true);
			fast_start_input(m, -1, true);
		} else if (strcmp(e->cmd, "up") == 0) {
			adb_mouse_button(&m->cuda.adb, false);
			fast_start_input(m, -1, false);
		} else if (strcmp(e->cmd, "usbbutton") == 0) {
			bool down = strcmp(e->arg, "up") != 0;
			if (usbmouse_button(m->usbmouse, (unsigned)e->a, down)) {
				ohci_wake(&m->ohci);
				m->dev_dirty = true;
			}
			if (!e->arg[0] && usbmouse_button(m->usbmouse, (unsigned)e->a, false)) {
				ohci_wake(&m->ohci);
				m->dev_dirty = true;
			}
			fast_start_input(m, -1, down);
		} else if (strcmp(e->cmd, "usbmotion") == 0) {
			if (usbmouse_move(m->usbmouse, e->a, e->b)) {
				ohci_wake(&m->ohci);
				m->dev_dirty = true;
			}
		} else if (strcmp(e->cmd, "usbwheel") == 0) {
			if (usbmouse_wheel(m->usbmouse, e->a)) {
				ohci_wake(&m->ohci);
				m->dev_dirty = true;
			}
		} else if (strcmp(e->cmd, "key") == 0) {
			bool down = strcmp(e->arg, "up") != 0;
			adb_key(&m->cuda.adb, (uint8_t)e->a, down);
			fast_start_input(m, e->a & 0x7F, down);
			if (!e->arg[0]) {       /* no direction: press and release */
				adb_key(&m->cuda.adb, (uint8_t)e->a, false);
				fast_start_input(m, e->a & 0x7F, false);
			}
		} else if (strcmp(e->cmd, "eject") == 0) {     /* the eject key */
			eject_key(m);
		} else if (strcmp(e->cmd, "power") == 0) {     /* the power key, pressed and released */
			adb_power_key(&m->cuda.adb, true);
			adb_power_key(&m->cuda.adb, false);
		} else if (strcmp(e->cmd, "clock") == 0) {
			/*
			 * From here on, guest time passes at a guest processor speed of
			 * this many million instructions per second (instead of one
			 * timebase tick each), so that what guest time paces (sound,
			 * timer tasks, a game's frame timing) costs what it does in real
			 * time at that speed, while runs stay exactly reproducible.
			 */
			if (!m->realtime && e->a > 0) {
				m->clock_mips = (unsigned)e->a;
				m->clock_tb = m->cpu.tb;
				m->clock_icount = m->cpu.icount;
				m->cpu.tb_step = 0;
			}
		} else if (strcmp(e->cmd, "resize") == 0) {    /* as if the window were resized */
			if (e->a > 0 && e->b > 0) {
				m->want_w = (unsigned)e->a;
				m->want_h = (unsigned)e->b;
				m->want_ns = 0;
			}
		} else if (strcmp(e->cmd, "clipboard") == 0) {         /* as if copied on the host */
			clip_host_text(&m->clip, e->arg);
		} else if (strcmp(e->cmd, "print-clipboard") == 0) {   /* what the host would have */
			clip_take(&m->clip);
			printf("clipboard at instruction %llu: \"", (unsigned long long)m->cpu.icount);
			for (const char *p = m->clip.host ? m->clip.host : ""; *p; p++) {
				if (*p == '\n' || *p == '\\')
					fputs(*p == '\n' ? "\\n" : "\\\\", stdout);
				else
					putchar(*p);
			}
			printf("\"\n");
		} else if (strcmp(e->cmd, "screenshot") == 0) {
			if (video_screenshot(&m->video, e->arg))
				fprintf(stderr, "cannot write %s\n", e->arg);
			else
				printf("screen saved to %s at instruction %llu\n", e->arg,
				       (unsigned long long)m->cpu.icount);
		} else if (strcmp(e->cmd, "tools") == 0 && !strcmp(e->arg, "offer")) {
			install_offer(&m->install);     /* (as the window's menu does: Install Guest Tools...) */
			tools_show(m);
		} else if (strcmp(e->cmd, "tools") == 0 && (!strcmp(e->arg, "install") || !strcmp(e->arg, "later") ||
							     !strcmp(e->arg, "never"))) {
			/* answers the window's offer to install the guest tools (see tools_startup()) */
			if (m->prompting) {
				m->prompting = false;
				display_prompt(m->display, NULL, NULL, NULL);
			}
			install_answer(&m->install, !strcmp(e->arg, "install") ? INSTALL_YES :
				       !strcmp(e->arg, "never") ? INSTALL_NEVER : INSTALL_NOT_NOW, &m->helper);
		} else if (strcmp(e->cmd, "floppy") == 0) {
			if (e->a == 1)
				drive_insert(m, e->arg, DRIVES_FLOPPY, NULL);
			else if (e->a == 2 && m->has_floppy)
				drive_eject(m, &m->floppy);
			else if (e->a != 2)
				fprintf(stderr, "input script: floppy insert FILE, or floppy eject\n");
		} else if (strcmp(e->cmd, "cdrom") == 0) {
			if (e->a == 1)
				drive_insert(m, e->arg, DRIVES_CD, NULL);
			else if (e->a == 2)
				cd_eject(m);
			else
				fprintf(stderr, "input script: cdrom insert FILE, or cdrom eject\n");
		} else if (strcmp(e->cmd, "share") == 0) {
			if (e->a == 1 || e->a == 2)     /* as Mac OS would put it away, or as the menu's Refresh */
				share_refresh(m, e->a == 2, false);
			else if (e->a == 3)
				share_host_file(m, e->arg);
			else
				fprintf(stderr, "input script: share eject, share refresh, or share file NAME TEXT\n");
		} else if (strcmp(e->cmd, "usb") == 0) {
			if (e->a == 1)
				usb_test_disk(m, e->arg);
			else if (e->a == 2 && e->b >= 1 && e->b <= OHCI_PORTS)
				usb_unplug(m, (unsigned)e->b - 1, "");
			else if (e->a == 2)
				usb_unplug_test_disks(m);
			else
				fprintf(stderr, "input script: usb connect FILE, or usb disconnect [PORT]\n");
		} else if (strcmp(e->cmd, "mic") == 0) {
			if (e->a == 1 && !mic_play(m, e->arg, false))
				printf("mic: %s plays as the microphone, at instruction %llu\n", e->arg,
				       (unsigned long long)m->cpu.icount);
			else if (e->a == 2)
				mic_stop(m);
			else if (e->a != 1)
				fprintf(stderr, "input script: mic play FILE, or mic stop\n");
		} else if (strcmp(e->cmd, "modem") == 0) {
			if (m->modem_on)
				modem_script(m, e->a, e->arg);
		} else if (strcmp(e->cmd, "pad") == 0) {
			pad_script(m, e->a, e->arg);
		} else {
			fprintf(stderr, "input script: unknown command '%s'\n", e->cmd);
		}
	}
}

/*
 * The screen follows the window's size when the guest tools' helper runs
 * (it switches modes when it next looks): the window asks for its size in
 * the display's pixels over its scale (display.h), and is told whether the
 * screen follows, for a new scale. Otherwise the window scales the screen.
 * A size is asked for once the window has kept it for a moment: while it's
 * being dragged, the window scales the screen (a mode switch, with the
 * Finder laying out the desktop again, is no quick thing). Each size is
 * asked for once, so a mode chosen in Mac OS afterwards stands (and the
 * window follows it).
 *
 * The screen starts over at Mac OS's own size at a restart, and the window's
 * has been asked for by then, so the size it had while the helper ran is
 * kept (follow_w and follow_h, not while a size is waiting to be asked for
 * or switched to), and asked for again once the helper runs again
 * (restart_machine()). The helper may have quit by then (Mac OS asks it to,
 * shutting down), which is why it isn't asked.
 */
#define RESIZE_SETTLE_NS 300000000u

static void follow_window(struct machine *m)
{
	if (!helper_can_resize(&m->helper))
		return;
	if (m->helper.running && !m->want_w && m->video.request < 0 && m->video.switching < 0) {
		m->follow_w = video_width(&m->video);
		m->follow_h = video_height(&m->video);
	}
	if (!m->want_w || !m->helper.running || m->video.switching >= 0 ||
	    (m->want_ns && host_ns() - m->want_ns < RESIZE_SETTLE_NS))
		return;
	video_request_size(&m->video, m->want_w, m->want_h);
	m->want_w = m->want_h = 0;
}

/* Device time: VIA ticks from the timebase, the serial port's characters; DMA channels that had more to do continue. */
static void update_device_time(struct machine *m)
{
	via_set_time(&m->via, m->cpu.tb * VIA_HZ / TIMEBASE_HZ);
	ohci_set_time(&m->ohci, m->cpu.tb / TIMEBASE_HZ * OHCI_BIT_HZ + m->cpu.tb % TIMEBASE_HZ * OHCI_BIT_HZ / TIMEBASE_HZ);
	video_set_time(&m->video, m->cpu.tb);
	scc_set_time(&m->scc, m->cpu.tb);
	if (m->modem_on)
		modem_set_time(&m->modem, m->cpu.tb);
	if (m->dbdma.poll)
		dbdma_poll(&m->dbdma);
	burgundy_set_time(&m->sound, m->cpu.tb);
}

/*
 * The first timebase at which devices change by themselves: an enabled VIA
 * timer runs out, a USB frame with an enabled interrupt starts, the
 * display's vertical blank interrupts, a character goes out or comes in on
 * the serial port, or the modem's timers (an escape's guard time, a ring,
 * dialling's timeout) run out, or now if sound DMA moves or a DMA channel
 * is to continue.
 * Until then, and unless something touched them, updating the devices and
 * interrupts would change nothing, so exits skip it.
 */
static uint64_t device_next_tb(const struct machine *m)
{
	if (m->dbdma.poll || burgundy_moving(&m->sound))
		return 0;
	uint64_t next = video_next_vbl(&m->video), ev = via_next_event(&m->via), usb = ohci_next_event(&m->ohci);
	if (ev < UINT64_MAX / TIMEBASE_HZ) {
		ev = (ev * TIMEBASE_HZ + VIA_HZ - 1) / VIA_HZ;  /* (the first whose VIA time reaches it) */
		if (ev < next)
			next = ev;
	}
	if (usb != UINT64_MAX) {
		usb = usb / OHCI_BIT_HZ * TIMEBASE_HZ + (usb % OHCI_BIT_HZ * TIMEBASE_HZ + OHCI_BIT_HZ - 1) / OHCI_BIT_HZ;
		if (usb < next)
			next = usb;
	}
	uint64_t serial = scc_next_event(&m->scc);
	if (m->modem_on && modem_next_event(&m->modem) < serial)
		serial = modem_next_event(&m->modem);
	return serial < next ? serial : next;
}

/*
 * Multiprocessing Services' tasks (mp_kernel) take turns on the processor:
 * the current one's registers are in m->cpu, the others' saved in m->mp
 * (see switch_task()). The blue task's NanoKernel 1 state (its running
 * context, flags and enables) stays in m while another task runs, and
 * nothing changes it then but interrupts posted to its System context.
 */
static bool blue_running(const struct machine *m)
{
	return !m->mp_kernel || m->mp.current == m->mp.blue_task;
}

/* Where the System context's CR is while it runs (NULL: in its context block) */
static uint32_t *system_cr(struct machine *m)
{
	if (!m->system)
		return NULL;
	return blue_running(m) ? &m->cpu.cr : &mp_regs(&m->mp, m->mp.blue_task)->cr;
}

/*
 * The priority NanoKernel 2 gives the blue task, while it runs, for its 68k
 * interrupt mask, which the emulator keeps in its context's r25
 * (SchFiddlePriorityShifty): critical with all interrupts masked (7),
 * latency-protected at or above the emulator's level (the low bits of its
 * context block's PriorityShifty word; 2 if they're 0), else as it is.
 * Boosted, or interrupted (update_interrupts(), post_software_interrupt()),
 * the word gets SHIFTY_YIELD, which has the emulator yield (MPYieldWithHint,
 * hint 1) when it next unmasks all interrupts; once it has yielded or napped
 * (SHIFTY_YIELDED), the next evaluation leaves its priority as it is.
 */
#define SHIFTY_YIELD 0x100u
#define SHIFTY_YIELDED 0x80000000u
#define SHIFTY_CLEARED 0x300u           /* (when it yields or naps) */

static void set_shifty(struct machine *m, uint32_t set, uint32_t clear)
{
	uint32_t at = m->system_cb + CB_PRIORITY_SHIFTY;
	mem_w32(&m->mem, at, (mem_r32(&m->mem, at) & ~clear) | set);
}

static unsigned blue_boost(struct machine *m)
{
	if (!blue_running(m))
		return MP_AS_IS;
	uint32_t shifty = mem_r32(&m->mem, m->system_cb + CB_PRIORITY_SHIFTY);
	if (shifty & SHIFTY_YIELDED) {
		set_shifty(m, 0, SHIFTY_YIELDED);
		return MP_AS_IS;
	}
	uint32_t r25 = m->system ? m->cpu.gpr[25] : mem_r32(&m->mem, m->system_cb + CB_GPR + 8 * 25 + 4);
	unsigned mask = r25 & 7, level = shifty & 0xF, boost;
	if (mask == 7)
		boost = MP_CRITICAL;
	else if (mask >= (level ? level : 2))
		boost = MP_LATENCY_PROTECTED;
	else
		return MP_AS_IS;
	set_shifty(m, SHIFTY_YIELD, 0);
	return boost;
}

/*
 * Delivers external interrupts the way the NanoKernel's Heathrow handler
 * does: pending = mask & levels per bank, reported in HWInfo.PendingInts,
 * where latched pulses (DMA channels) are acknowledged once posted and stay
 * until a PrioritizeInterrupts after Mac OS has handled them (Mac OS 9's
 * interrupt sets never clear them in the controller themselves; see
 * macio_release());
 * the 68k level is the highest whose sources are pending; it is posted as
 * 0x8000 | level at EmulatorData+IplValueOffset, with ConfigInfo's Post mask
 * ORed into the System context's CR (Clear mask ANDed when nothing is left).
 *
 * Posting is edge-like: only when the level changes, new sources become
 * pending, or `force` (PrioritizeInterrupts). The emulator clears the CR bits
 * itself while the 68k interrupt mask blocks the level, and asks again later.
 *
 * Posting while native code (the alternate context) runs sets `preempt`:
 * the NanoKernel then ends that context with exception 0 so the emulator can
 * take the interrupt, and the emulator resumes it afterwards. (While a task
 * other than the blue one runs, that waits until the blue task is back,
 * which with Multiprocessing Services is next: see mp_interrupt(), and
 * blue_boost() for how it gives up being critical.)
 *
 * Returns whether anything changed (what's reported pending, or posted).
 *
 * While the blue task's MSR has EE off (the skeleton key: see priv.h),
 * nothing is taken, as the NanoKernel's interrupt handler wouldn't run:
 * the sources stay pending and PendingInts as it was, and posting,
 * preemption, software interrupts, Multiprocessing Services' tick and
 * task switches wait (blue_interruptible()).
 */
static bool blue_interruptible(const struct machine *m)
{
	return m->priv.msr & MSR_EE;
}

static bool update_interrupts(struct machine *m, bool force)
{
	if (!blue_interruptible(m))
		return false;
	macio_set_line(&m->macio, IRQ_VIA1, via_irq(&m->via));
	macio_set_line(&m->macio, IRQ_USB, ohci_irq(&m->ohci));
	macio_set_line(&m->macio, IRQ_DISPLAY, video_irq(&m->video));
	macio_set_line(&m->macio, IRQ_SCC_A, scc_irq(&m->scc, SCC_A));
	macio_set_line(&m->macio, IRQ_SCC_B, scc_irq(&m->scc, SCC_B));
	if (force)
		macio_release(&m->macio);

	uint32_t p0 = macio_pending(&m->macio, 0), p1 = macio_pending(&m->macio, 1);
	bool new_sources = (p0 & ~m->pending[0]) || (p1 & ~m->pending[1]);
	bool changed = p0 != m->pending[0] || p1 != m->pending[1];
	if (changed) {
		m->pending[0] = p0;
		m->pending[1] = p1;
		put_be32(m->kdp + m->hw_info + 0x28, p0);       /* PendingInts */
		put_be32(m->kdp + m->hw_info + 0x2C, p1);
		kdp_sync(m);
	}

	unsigned level = 0;
	for (unsigned l = 7; l >= 1 && !level && (p0 | p1); l--)
		if ((p0 & m->level_mask[0][l]) || (p1 & m->level_mask[1][l]))
			level = l;

	bool post = level && (force || new_sources || level != m->ipl);
	bool clear = !level && m->ipl;
	m->ipl = level;
	if (!post && !clear)
		return changed;
	if (post)
		macio_take(&m->macio);

	mem_w16(&m->mem, m->ci.la_emulator_data + m->ci.ipl_value_offset, (uint16_t)(0x8000u | level));
	uint32_t *live = system_cr(m);
	uint32_t cr = live ? *live : mem_r32(&m->mem, m->system_cb + CB_CR);
	if (post)
		cr |= ci32(m->rom, CI_POST_INT_MASK);
	else
		cr &= ci32(m->rom, CI_CLEAR_INT_MASK);
	if (live)
		*live = cr;
	else
		mem_w32(&m->mem, m->system_cb + CB_CR, cr);
	if (post && !m->system)
		m->preempt = true;
	if (post && m->mp_kernel) {
		mp_interrupt(&m->mp, m->cpu.tb);
		set_shifty(m, SHIFTY_YIELD, 0);
	}
	return true;
}

/*
 * A device register access: the load or store that faulted (decoded in
 * `a`) is emulated, with device time brought up to date for it, and
 * interrupts after it. Returns whether those changed.
 */
static bool device_access(struct machine *m, const struct mmio_access *a)
{
	update_device_time(m);
	mmio_perform(a, &m->cpu);
	bool changed = update_interrupts(m, false);
	m->dev_next_tb = device_next_tb(m);     /* (all brought up to date) */
	m->dev_accesses++;
	return changed;
}

/* Why a run stops after a device register access, if it does */
static const char *device_stop(const struct machine *m)
{
	return m->cuda.power_off ? "guest powered off (Cuda)" : m->cuda.reset ? "guest restarted (Cuda)" : NULL;
}

/*
 * Device registers without leaving ppc_run() (the processor's mmio hook):
 * the hook does what the loop in nk_boot() does at a device register's DSI
 * exit, the same way (devices brought up to date as at any exit, then as
 * for the access), so long as that's all the loop would do. Should there be
 * more (interrupts that change, a Multiprocessing Services timer due, a
 * preemption, a stop), the run stops right after the access for the loop
 * to do the rest (PPC_EXIT_MMIO), as it would after the access at that exit.
 *
 * Not on the last instruction before the loop's next stop (mmio_until):
 * that access exits, as it always has (the loop then services the sync
 * point it ends at); nor while the loop sets guest time at every exit
 * (the script's "clock"). What the engines may do in place is worked out
 * again after the access (as the loop would before its next run), device
 * time having changed.
 */
static void in_place(struct machine *m, bool on);

/*
 * A store to the info records (see kdp_sync()) the way the main loop makes
 * it at its exit: with the page writable, the change pulled into the
 * kernel's copy, and the devices then to be brought up to date (that exit
 * marks them dirty, and brings them up to date only at a sync point, which
 * the run doesn't reach here). Not with a software interrupt, task switch
 * or preemption waiting, which the loop would see to after it; nor for
 * other forms of store (multiple, FP, string) or one running into the next
 * page, which exit.
 */
static int info_store(struct machine *m, struct ppc_cpu *cpu)
{
	struct mmio_access a;
	uint32_t ea = cpu->fault_addr;
	if (m->mp.swi || m->mp.yield || m->preempt || !mmio_decode_insn(cpu->exit_insn, &a) || !a.store ||
	    (ea ^ (ea + a.size - 1)) >> MEM_PAGE_SHIFT)
		return PPC_MMIO_NO;
	uint32_t v = cpu->gpr[a.rt];
	if (a.reverse)
		v = a.size == 4 ? __builtin_bswap32(v) : __builtin_bswap16((uint16_t)v);
	if (a.size == 1)
		mem_w8(&m->mem, ea, (uint8_t)v);
	else if (a.size == 2)
		mem_w16(&m->mem, ea, (uint16_t)v);
	else
		mem_w32(&m->mem, ea, v);
	if (a.update)
		cpu->gpr[a.ra] = ea;
	cpu->pc += 4;
	cpu->icount++;
	cpu->tb += cpu->tb_step;
	kdp_pull(m);
	m->dev_dirty = true;
	in_place(m, m->in_place_on);                    /* (as for the run the loop would start next) */
	return PPC_MMIO_DONE;
}

static int device_hook(void *ctx, struct ppc_cpu *cpu)
{
	struct machine *m = ctx;
	struct mmio_access a;
	if (cpu->icount + 1 >= m->mmio_until)
		return PPC_MMIO_NO;
	if (cpu->fault_write && cpu->fault_addr >> MEM_PAGE_SHIFT == m->ci.la_info_record >> MEM_PAGE_SHIFT)
		return info_store(m, cpu);
	if (!mmio_decode(&m->bus, cpu, &a))
		return PPC_MMIO_NO;
	/*
	 * A read that changes nothing, with the devices not due to change by
	 * themselves (as at an exit that skips them): updating interrupts after
	 * it, and the next device event, would find them as they were, and so
	 * would in_place()
	 */
	const struct mmio_region *r = a.region;
	if (!a.store && !m->dev_dirty && cpu->tb < m->dev_next_tb && r->pure_read && r->pure_read(r->ctx, cpu->fault_addr - r->base)) {
		update_device_time(m);
		mmio_perform(&a, cpu);
		m->dev_accesses++;
		m->dev_inline++;
		return m->preempt || device_stop(m) || m->mp.swi || m->mp.yield || (m->mp_kernel && mp_due(&m->mp, cpu->tb)) ?
		       PPC_MMIO_STOP : PPC_MMIO_DONE;
	}
	bool changed = false;
	if (m->dev_dirty || cpu->tb >= m->dev_next_tb) {        /* (as at every exit) */
		update_device_time(m);
		changed = update_interrupts(m, false);
		m->dev_dirty = false;
		m->dev_next_tb = device_next_tb(m);
	}
	changed |= device_access(m, &a);
	m->dev_inline++;
	if (changed || m->preempt || device_stop(m) || m->mp.swi || m->mp.yield ||
	    (m->mp_kernel && mp_due(&m->mp, cpu->tb)))
		return PPC_MMIO_STOP;
	in_place(m, m->in_place_on);            /* (as for the run the loop would start next) */
	return PPC_MMIO_DONE;
}

/*
 * A software interrupt from Multiprocessing Services (see mp.c's
 * raise_swi()) is posted to the blue task's emulator as NanoKernel 2 posts
 * it when the task next runs: ConfigInfo's Post mask, less the bits its
 * Clear mask clears (those that say an external interrupt is pending), is
 * ORed into the System context's CR, and native code running is ended as
 * for an external interrupt. The emulator then takes the highest level
 * waiting above its 68k interrupt mask (vector 0x58, the event group
 * pushed), and looks again whenever its mask is set.
 */
static void post_software_interrupt(struct machine *m)
{
	m->mp.swi = false;
	uint32_t bits = ci32(m->rom, CI_POST_INT_MASK) & ci32(m->rom, CI_CLEAR_INT_MASK);
	uint32_t *live = system_cr(m);
	if (live)
		*live |= bits;
	else
		mem_w32(&m->mem, m->system_cb + CB_CR, mem_r32(&m->mem, m->system_cb + CB_CR) | bits);
	if (!m->system)
		m->preempt = true;
	set_shifty(m, SHIFTY_YIELD, 0);
}

static uint32_t trap_table(const struct machine *m)
{
	return m->ci.la_emulator_code + m->ci.kernel_trap_table_offset;
}

/*
 * The context block holds GPRs in the low words of big-endian doublewords
 * and FPRs as big-endian doublewords. On AArch64 they're copied four GPRs
 * or two FPRs at a time (NEON: byte-reversed lanes; a GPR's doubleword is
 * written back whole, its high word as it was), a third of the
 * instructions; on x86-64 with AVX2 (x86-64-v3, as the JIT needs) four of
 * either. x86's baseline has no byte swap for vectors (SSSE3's PSHUFB),
 * and GCC keeps the copies loops there, at twice the instructions of a
 * straight run (as clang has them).
 */
#if defined(__aarch64__)
#include <arm_neon.h>

static void put_gprs(uint8_t *p, const uint32_t *g)
{
	for (unsigned r = 0; r < 32; r += 4) {
		uint32x4x2_t d = vld2q_u32((const uint32_t *)(const void *)(p + 8 * r));
		d.val[1] = vreinterpretq_u32_u8(vrev32q_u8(vreinterpretq_u8_u32(vld1q_u32(g + r))));
		vst2q_u32((uint32_t *)(void *)(p + 8 * r), d);
	}
}

static void get_gprs(uint32_t *g, const uint8_t *p)
{
	for (unsigned r = 0; r < 32; r += 4) {
		uint32x4x2_t d = vld2q_u32((const uint32_t *)(const void *)(p + 8 * r));
		vst1q_u32(g + r, vreinterpretq_u32_u8(vrev32q_u8(vreinterpretq_u8_u32(d.val[1]))));
	}
}

static void put_fprs(uint8_t *p, const uint64_t *f)
{
	for (unsigned r = 0; r < 32; r += 2)
		vst1q_u8(p + 8 * r, vrev64q_u8(vreinterpretq_u8_u64(vld1q_u64(f + r))));
}

static void get_fprs(uint64_t *f, const uint8_t *p)
{
	for (unsigned r = 0; r < 32; r += 2)
		vst1q_u64(f + r, vreinterpretq_u64_u8(vrev64q_u8(vld1q_u8(p + 8 * r))));
}
#else
#if defined(__x86_64__)
#define UNROLL_SWAPS _Pragma("GCC unroll 32")
#else
#define UNROLL_SWAPS
#endif

static void put_gprs(uint8_t *p, const uint32_t *g)
{
	UNROLL_SWAPS
	for (int r = 0; r < 32; r++)
		put_be32(p + 8 * r + 4, g[r]);
}

static void get_gprs(uint32_t *g, const uint8_t *p)
{
	UNROLL_SWAPS
	for (int r = 0; r < 32; r++)
		g[r] = be32(p + 8 * r + 4);
}

static void put_fprs(uint8_t *p, const uint64_t *f)
{
	UNROLL_SWAPS
	for (int r = 0; r < 32; r++)
		put_be64(p + 8 * r, f[r]);
}

static void get_fprs(uint64_t *f, const uint8_t *p)
{
	UNROLL_SWAPS
	for (int r = 0; r < 32; r++)
		f[r] = be64(p + 8 * r);
}

#if defined(__x86_64__)
#include <immintrin.h>

#define SWAP32 _mm256_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12, \
				3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12)
#define SWAP64 _mm256_setr_epi8(7, 6, 5, 4, 3, 2, 1, 0, 15, 14, 13, 12, 11, 10, 9, 8, \
				7, 6, 5, 4, 3, 2, 1, 0, 15, 14, 13, 12, 11, 10, 9, 8)

__attribute__((target("avx2"))) static void put_gprs_avx2(uint8_t *p, const uint32_t *g)
{
	for (unsigned r = 0; r < 32; r += 4) {
		__m128i v = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i *)(const void *)(g + r)),
					     _mm256_castsi256_si128(SWAP32));
		__m256i d = _mm256_slli_epi64(_mm256_cvtepu32_epi64(v), 32);    /* (each doubleword's second word) */
		__m256i *at = (__m256i *)(void *)(p + 8 * r);
		_mm256_storeu_si256(at, _mm256_blend_epi32(_mm256_loadu_si256(at), d, 0xAA));
	}
}

__attribute__((target("avx2"))) static void get_gprs_avx2(uint32_t *g, const uint8_t *p)
{
	const __m256i odd = _mm256_setr_epi32(1, 3, 5, 7, 1, 3, 5, 7);
	for (unsigned r = 0; r < 32; r += 4) {
		__m256i d = _mm256_permutevar8x32_epi32(_mm256_loadu_si256((const __m256i *)(const void *)(p + 8 * r)), odd);
		_mm_storeu_si128((__m128i *)(void *)(g + r),
				 _mm_shuffle_epi8(_mm256_castsi256_si128(d), _mm256_castsi256_si128(SWAP32)));
	}
}

__attribute__((target("avx2"))) static void put_fprs_avx2(uint8_t *p, const uint64_t *f)
{
	for (unsigned r = 0; r < 32; r += 4)
		_mm256_storeu_si256((__m256i *)(void *)(p + 8 * r),
				    _mm256_shuffle_epi8(_mm256_loadu_si256((const __m256i *)(const void *)(f + r)), SWAP64));
}

__attribute__((target("avx2"))) static void get_fprs_avx2(uint64_t *f, const uint8_t *p)
{
	for (unsigned r = 0; r < 32; r += 4)
		_mm256_storeu_si256((__m256i *)(void *)(f + r),
				    _mm256_shuffle_epi8(_mm256_loadu_si256((const __m256i *)(const void *)(p + 8 * r)), SWAP64));
}

static bool have_avx2(void)
{
	static int have = -1;
	if (have < 0)
		have = __builtin_cpu_supports("avx2") != 0;
	return have;
}
#endif
#endif

static void save_context(struct machine *m, uint32_t cb, uint32_t pc)
{
	const struct ppc_cpu *cpu = &m->cpu;
	uint8_t *p = mem_ptr(&m->mem, cb);      /* (one base pointer for all) */

	put_be32(p + CB_INTER_FLAGS, m->flags);
	put_be32(p + CB_INTER_ENABLES, m->enables);
	put_be32(p + CB_PC, pc);
	put_be32(p + CB_LR, cpu->lr);
	put_be32(p + CB_CR, cpu->cr);
	put_be32(p + CB_XER, cpu->xer);
	put_be32(p + CB_CTR, cpu->ctr);
	put_be32(p + CB_FPSCR, cpu->fpscr);
#if defined(__x86_64__)
	if (have_avx2()) {
		put_gprs_avx2(p + CB_GPR, cpu->gpr);
		put_fprs_avx2(p + CB_FPR, cpu->fpr);
		return;
	}
#endif
	put_gprs(p + CB_GPR, cpu->gpr);
	put_fprs(p + CB_FPR, cpu->fpr);
}

static void load_context(struct machine *m, uint32_t cb)
{
	struct ppc_cpu *cpu = &m->cpu;
	const uint8_t *p = mem_ptr(&m->mem, cb);

	m->flags = be32(p + CB_INTER_FLAGS);
	if (cpu->altivec)
		m->flags |= NK_FLAG_VEC;
	m->enables = be32(p + CB_INTER_ENABLES);
	cpu->pc = be32(p + CB_PC);
	cpu->lr = be32(p + CB_LR);
	cpu->cr = be32(p + CB_CR);
	cpu->xer = be32(p + CB_XER);
	cpu->ctr = be32(p + CB_CTR);
	ppc_fp_set_fpscr(cpu, be32(p + CB_FPSCR));      /* (as by mtfsf) */
	cpu->resv_valid = false;
#if defined(__x86_64__)
	if (have_avx2()) {
		get_gprs_avx2(cpu->gpr, p + CB_GPR);
		get_fprs_avx2(cpu->fpr, p + CB_FPR);
		return;
	}
#endif
	get_gprs(cpu->gpr, p + CB_GPR);
	get_fprs(cpu->fpr, p + CB_FPR);
}

/* The first visit to a native context goes through the outer loop so
 * allocation failure can be reported. Keep the last one at the front. */
static struct vector_context *vector_context(struct machine *m, uint32_t cb)
{
	if (cb == m->system_cb)
		return &m->system_vectors;
	struct vector_context **link = &m->alternate_vectors;
	while (*link && (*link)->cb != cb)
		link = &(*link)->next;
	struct vector_context *v = *link;
	if (v) {
		*link = v->next;
	} else {
		/* Bound host allocations even if the guest keeps requesting new addresses. */
		if (m->vector_contexts >= 4096 || !(v = calloc(1, sizeof *v)))
			return NULL;
		m->vector_contexts++;
		v->cb = cb;
	}
	v->next = m->alternate_vectors;
	m->alternate_vectors = v;
	return v;
}

/* Saves the running context (to resume at resume_pc) and runs the one at `to`. */
static const char *switch_context(struct machine *m, uint32_t to, uint32_t resume_pc)
{
	if (!mem_ok(&m->mem, to, CB_SIZE, MEM_RW))
		return "context block not in writable memory";
	if (m->cpu.altivec) {
		struct vector_context *next = vector_context(m, to);
		if (!next)
			return "no space for a vector context";
		vmx_save(&m->vectors->saved, &m->cpu);
		vmx_load(&m->cpu, &next->saved);
		m->vectors = next;
	}
	save_context(m, m->context, resume_pc);
	load_context(m, to);
	m->context = to;
	m->system = to == m->system_cb;
	return NULL;
}

/*
 * Raises NanoKernel exception `code` for the instruction at `pc`. A context
 * that has the exception enabled handles it itself; otherwise the alternate
 * context ends and the System context resumes.
 */
static const char *raise_exception(struct machine *m, unsigned code, uint32_t pc)
{
	struct ppc_cpu *cpu = &m->cpu;
	uint32_t cb = m->context;

	m->exceptions[code & 31]++;
	if ((m->enables << code) & 0x80000000u) {
		mem_w32(&m->mem, cb + CB_FAULT_SRC_PC, pc);
		mem_w32(&m->mem, cb + CB_FAULT_SRC_LR, cpu->lr);
		mem_w32(&m->mem, cb + CB_FAULT_SRC_R3, cpu->gpr[3]);
		mem_w32(&m->mem, cb + CB_FAULT_SRC_R4, cpu->gpr[4]);
		m->flags = (uint32_t)code << 24 | (m->flags & 0x00FFFFFFu);
		mem_w32(&m->mem, cb + CB_INTRA_FLAGS, m->flags);
		mem_w32(&m->mem, cb + CB_INTRA_ENABLES, m->enables);
		m->enables = 0;         /* exceptions in the handler go to the System context */
		m->flags &= 0xFFFF0007u;
		cpu->pc = mem_r32(&m->mem, cb + CB_INTRA_HANDLER);
		cpu->gpr[4] = mem_r32(&m->mem, cb + CB_INTRA_HANDLER_ARG);
		cpu->gpr[3] = m->system ? m->system_cb : m->native_cb;
		cpu->lr = trap_table(m);
		return NULL;
	}
	if (m->system)
		return "exception in the System context with exceptions disabled";
	m->flags = (uint32_t)code << 24 | (m->flags & 0x00FFFFFFu);
	return switch_context(m, m->system_cb, pc);
}

/* Trap logging stops at the dispatch table's A-line entries, and at the recompiler's trap entry */
static void cpu_set_trap_break(struct machine *m)
{
	m->cpu.break_lo = m->ci.la_dispatch_table + 0xA000u * 8;
	m->cpu.break_hi = m->cpu.break_lo + 0x1000u * 8;
	if (m->recompiled_traps)
		m->cpu.break_pc = m->recompiled_traps;
}

static void print_pstring(const struct mem *mem, uint32_t addr)
{
	if (!addr || !mem_ok(mem, addr, 1, MEM_R))
		return;
	unsigned len = mem_r8(mem, addr);
	printf(" \"");
	for (unsigned k = 1; k <= len && mem_ok(mem, addr + k, 1, MEM_R); k++) {
		uint8_t ch = mem_r8(mem, addr + k);
		putchar(ch >= 0x20 && ch < 0x7F ? ch : '?');
	}
	printf("\"");
}

/*
 * --watch: guest stores to the watched page exit while guest code runs, but
 * the kernel's own writes there (disk reads, saved contexts) must still go
 * through, so that watching doesn't change what the guest does.
 */
static void watch_protect(struct machine *m, uint32_t addr, bool on)
{
	uint32_t page = addr & ~(MEM_PAGE_SIZE - 1);
	uint8_t flags = m->mem.pageflags[page >> MEM_PAGE_SHIFT];
	if (on) {
		m->watch_writable = (flags & MEM_W) != 0;
		if (m->watch_writable)
			mem_map(&m->mem, page, MEM_PAGE_SIZE, flags & ~MEM_W);
	} else if (m->watch_writable) {
		mem_map(&m->mem, page, MEM_PAGE_SIZE, flags | MEM_W);
	}
}

/* Logs a 68k A-line trap; the emulator holds d0-d7 in r8-r15 and a0-a6 in r16-r22. */
/* `pc` is the 68k pc after the trap word */
static void log_trap(const struct machine *m, uint16_t trap, uint32_t pc)
{
	const struct ppc_cpu *cpu = &m->cpu;
	printf("trap %04X  68k pc %08X  d0 %08X d1 %08X a0 %08X a1 %08X  @%llu",
	       trap, pc, cpu->gpr[8], cpu->gpr[9], cpu->gpr[16], cpu->gpr[17],
	       (unsigned long long)cpu->icount);
	if ((trap & 0xF8FF) == 0xA000 && mem_ok(&m->mem, cpu->gpr[16] + 18, 4, MEM_R))  /* _Open */
		print_pstring(&m->mem, mem_r32(&m->mem, cpu->gpr[16] + 18));
	printf("\n");
}

/* Logs the first few exceptions of each kind, then raises it. */
static const char *exception(struct machine *m, unsigned code, uint32_t pc)
{
	if (m->hw_super) {
		printf("exception %u in the guest's handler (supervisor mode) at pc 0x%08X (insn 0x%08X, addr 0x%08X, "
		       "lr 0x%08X, MSR 0x%08X, SRR0 0x%08X) @%llu\n", code, m->cpu.pc, m->cpu.exit_insn, m->cpu.fault_addr,
		       m->cpu.lr, m->priv.msr, m->priv.spr[SPR_SRR0], (unsigned long long)m->cpu.icount);
		return "exception in supervisor mode, in a handler of the guest's (the processor's own exceptions aren't emulated)";
	}
	if (!blue_running(m)) {
		printf("exception %u in task 0x%08X at pc 0x%08X (insn 0x%08X, addr 0x%08X, lr 0x%08X) @%llu\n",
		       code, m->mp.current, m->cpu.pc, m->cpu.exit_insn, m->cpu.fault_addr, m->cpu.lr,
		       (unsigned long long)m->cpu.icount);
		return "exception in a task other than the blue one (not handled yet)";
	}
	if (m->exceptions[code & 31] < 4)
		printf("exception %u in %s context at pc 0x%08X (insn 0x%08X, addr 0x%08X, r24 0x%08X, lr 0x%08X, "
		       "ctr 0x%08X, r12 0x%08X) @%llu\n",
		       code, m->system ? "system" : "native", m->cpu.pc, m->cpu.exit_insn, m->cpu.fault_addr,
		       m->cpu.gpr[24], m->cpu.lr, m->cpu.ctr, m->cpu.gpr[12], (unsigned long long)m->cpu.icount);
	return raise_exception(m, code, pc);
}

/* Whether stores to addr are dropped (see quiet_attr()); BATs come first among the regions, as in translation. */
static bool quiet_page(struct machine *m, uint32_t addr)
{
	if ((m->mem.pageflags[addr >> MEM_PAGE_SHIFT] & (MEM_R | MEM_W)) != MEM_R)
		return false;
	struct nk_region regions[NK_MAX_REGIONS];
	int n = nk_user_regions(m->rom, &m->ci, regions, NK_MAX_REGIONS);
	for (int k = 0; k < n; k++)
		if (addr - regions[k].logical < regions[k].size)
			return regions[k].quiet;
	return false;
}

/*
 * Makes the store that faulted on a quiet page with its pages writable, then
 * puts them back as they were: the instruction does all else it does (its
 * base register, bytes on other pages) as under the NanoKernel's MemRetry,
 * which skips the accesses to quiet pages. False if it faulted otherwise.
 */
static bool quiet_store(struct machine *m)
{
	struct ppc_cpu *cpu = &m->cpu;
	uint32_t page[2] = { cpu->fault_addr & ~(MEM_PAGE_SIZE - 1) };
	page[1] = page[0] + MEM_PAGE_SIZE;      /* (a store is 128 bytes at most) */
	bool quiet[2];
	uint8_t saved[2][MEM_PAGE_SIZE];
	for (int k = 0; k < 2; k++) {
		quiet[k] = quiet_page(m, page[k]);
		if (quiet[k]) {
			memcpy(saved[k], mem_ptr(&m->mem, page[k]), MEM_PAGE_SIZE);
			m->mem.pageflags[page[k] >> MEM_PAGE_SHIFT] |= MEM_W;
		}
	}
	enum ppc_exit e = ppc_interp(cpu, 1);
	for (int k = 0; k < 2; k++) {
		if (quiet[k]) {
			m->mem.pageflags[page[k] >> MEM_PAGE_SHIFT] &= (uint8_t)~MEM_W;
			memcpy(mem_ptr(&m->mem, page[k]), saved[k], MEM_PAGE_SIZE);
		}
	}
	if (e != PPC_EXIT_BUDGET)
		return false;
	uint8_t *count = m->kdp + KDP_NK_INFO + NKI_QUIET_WRITES;
	put_be32(count, be32(count) + 1);
	kdp_sync(m);
	return true;
}

static bool is_mfmsr(uint32_t insn)
{
	return (insn & 0xFC0007FEu) == 0x7C0000A6u;
}

static const char *hw_check(struct machine *m, uint32_t pc);

/*
 * A privileged instruction: the blue task's mfmsr, and in supervisor mode
 * what the 750 has, are priv.c's; other tasks' mfmsr reads the user MSR.
 * Else an exception: a privileged instruction in user mode, an illegal one
 * in supervisor mode.
 */
static const char *privileged(struct machine *m)
{
	struct ppc_cpu *cpu = &m->cpu;
	bool blue = blue_running(m);
	uint32_t pc = cpu->pc;
	if (blue && priv_insn(&m->priv, cpu))
		return m->hw_super ? hw_check(m, pc) : NULL;
	if (!blue && is_mfmsr(cpu->exit_insn)) {
		cpu->gpr[(cpu->exit_insn >> 21) & 31] = USER_MSR | (cpu->altivec ? MSR_VEC : 0);
		cpu->pc += 4;
		return NULL;
	}
	return exception(m, blue && priv_supervisor(&m->priv) ? EC_INVALID_INSTR : EC_PRIVILEGED_INSTR, cpu->pc);
}

/*
 * The registers the kernel gives Mac OS (see priv.h): the BATs of
 * ConfigInfo's user BAT map (ConfigInfo-relative ones in the ROM's physical
 * copy; instruction BATs without G), its user segment registers, and SDR1
 * for SystemInfo's 1 MB hash table at the top of RAM.
 */
static void init_priv(struct machine *m)
{
	const struct nk_config *ci = &m->ci;
	uint32_t bat[16] = { 0 }, sr[16];
	for (int k = 0; k < 8 && ci->batmap_usr; k++) {
		unsigned idx = (ci->batmap_usr >> (28 - 4 * k)) & 0xF;
		uint32_t l = ci->bat_range[idx][1];
		if (l & PATTR_PTE_REL)
			l = (l & ~PATTR_PTE_REL) + ROM_PHYS_BASE + NK_CONFIGINFO_OFFSET;
		bat[2 * k] = ci->bat_range[idx][0];
		bat[2 * k + 1] = k < 4 ? l & ~0x8u : l;
	}
	for (int s = 0; s < 16; s++)
		sr[s] = ci->segmap_usr[s][1];
	priv_init(&m->priv, m->pvr, (m->ram_size - 0x00100000u) | 0x000Fu, bat, sr);
}

/*
 * KCall 0. r3 is the handler's verdict: 0 resumes the interrupted code with
 * PC, LR, r3 and r4 restored from the context block; 1 propagates the
 * exception to the System context; 32-255 ends the alternate context with that
 * code (this is how native code returns to the 68k emulator).
 */
static const char *kcall_return_from_exception(struct machine *m)
{
	struct ppc_cpu *cpu = &m->cpu;
	uint32_t cb = m->context;
	uint32_t verdict = cpu->gpr[3];

	if (verdict >= 2 && !(verdict >= 32 && verdict < 256))
		return raise_exception(m, EC_TRAP_INSTR, cpu->pc);
	if (verdict >= 1 && m->system)
		return "ReturnFromException: System context cannot leave itself";

	if (verdict >= 32) {
		m->flags = verdict << 24 | (m->flags & 0x00FFFFFFu);
		return switch_context(m, m->system_cb, cpu->lr);
	}

	m->flags = (m->flags & 0x00FF0000u) | (mem_r32(&m->mem, cb + CB_INTRA_FLAGS) & 0xFF00FFFFu);
	m->enables = mem_r32(&m->mem, cb + CB_INTRA_ENABLES);
	cpu->pc = mem_r32(&m->mem, cb + CB_FAULT_SRC_PC);
	cpu->lr = mem_r32(&m->mem, cb + CB_FAULT_SRC_LR);
	cpu->gpr[3] = mem_r32(&m->mem, cb + CB_FAULT_SRC_R3);
	cpu->gpr[4] = mem_r32(&m->mem, cb + CB_FAULT_SRC_R4);
	if (verdict == 1)       /* propagate: the System context sees the original exception */
		return switch_context(m, m->system_cb, cpu->pc);
	return NULL;
}

/*
 * 68k Page Descriptor bits (68040 format; bit 0 = least significant)
 * as the NanoKernel's VM interface reports them.
 */
#define M68PD_RESIDENT 0x001u
#define M68PD_INITED 0x002u

#define VM_SEGMENT_PAGES 0x10000u
#define VM_MAX_VIRTUAL_PAGES (4 * VM_SEGMENT_PAGES)     /* VM lives in segments 0-3 */

static void set_logical_ram(struct machine *m, uint32_t pages)
{
	m->logical_pages = pages;
	put_be32(m->kdp + KDP_SYS_INFO + 0x04, pages << MEM_PAGE_SHIFT);   /* usable */
	put_be32(m->kdp + KDP_SYS_INFO + 0x08, pages << MEM_PAGE_SHIFT);   /* logical */
	kdp_sync(m);
}

/*
 * Physical memory, as the VM Manager calls see it (see physmap.h): RAM is
 * where it's logical; the Kernel Data Page (and its InfoRecord alias) is
 * the kernel's copy; other pages are what's mapped at that address, if
 * anything.
 */
static bool kdp_phys(const struct machine *m, uint32_t phys)
{
	return phys == m->ci.la_kernel_data >> MEM_PAGE_SHIFT || phys == m->ci.la_info_record >> MEM_PAGE_SHIFT;
}

static void phys_read(void *ctx, uint32_t phys, uint8_t *page)
{
	struct machine *m = ctx;
	uint32_t addr = phys << MEM_PAGE_SHIFT;
	if (kdp_phys(m, phys))
		memcpy(page, m->kdp, MEM_PAGE_SIZE);
	else if (phys < m->ram_size >> MEM_PAGE_SHIFT || mem_ok(&m->mem, addr, MEM_PAGE_SIZE, MEM_R))
		memcpy(page, mem_ptr(&m->mem, addr), MEM_PAGE_SIZE);
	else
		memset(page, 0, MEM_PAGE_SIZE);
}

static void phys_write(void *ctx, uint32_t phys, uint32_t offset, const uint8_t *data, uint32_t len)
{
	struct machine *m = ctx;
	uint32_t addr = phys << MEM_PAGE_SHIFT | offset;
	if (kdp_phys(m, phys)) {
		if (m->hw_log && offset < KDP_VEC_MEMRETRY + KDP_VEC_COUNT * 4 && offset + len > KDP_VEC_SYSTEM)
			printf("hw: vector table entry at KDP+0x%03X set to 0x%08X\n", offset & ~3u,
			       len >= 4 && !(offset & 3) ? be32(data) : 0);
		memcpy(m->kdp + offset, data, len);
		kdp_sync(m);
	} else if (phys < m->ram_size >> MEM_PAGE_SHIFT || mem_ok(&m->mem, addr, len, MEM_W)) {
		mem_load(&m->mem, addr, data, len);
	} else if (m->hw_log) {
		printf("hw: %u bytes written to physical 0x%08X, where there's nothing\n", len, addr);
	}
}

static const struct physmap_ops *phys_ops(struct machine *m)
{
	static struct physmap_ops ops = { phys_read, phys_write, NULL };
	ops.ctx = m;
	return &ops;
}

/* Points logical RAM page `page` at physical page `phys` (see physmap.h); other pages stay as they are */
static void vm_map(struct machine *m, uint32_t page, uint32_t phys)
{
	if (page >= m->logical_pages)
		return;
	if (!physmap_map(&m->physmap, &m->mem, phys_ops(m), page, phys))
		printf("vm: page 0x%05X can't be mapped to physical page 0x%05X: too many are\n", page, phys);
}

/*
 * KCall 3, the 68k VM Manager interface (FE0A trap): selector in r3, args in r4-r6,
 * result in r3. VM is always off here: every RAM page is resident and logical
 * addresses equal physical ones, but for pages pointed elsewhere for a while
 * (MarkResident, SetPTEntryGivenPage: see physmap.h).
 */
static const char *kcall_vm_dispatch(struct machine *m)
{
	struct ppc_cpu *cpu = &m->cpu;
	uint32_t sel = cpu->gpr[3], page = cpu->gpr[4], arg2 = cpu->gpr[5];
	uint32_t *r3 = &cpu->gpr[3];
	if (m->hw_log && sel != 10 && sel != 17 && sel != 18 && sel != 22)
		printf("vm: call %u (r4=0x%08X r5=0x%08X) @%llu\n", sel, page, arg2, (unsigned long long)cpu->icount);

	switch (sel) {
	case 0:                 /* VMInit: turning VM on is not supported */
		*r3 = 0xFFFFFFFFu;
		break;
	case 1: case 2: case 13: case 14: case 15: case 16: case 22:
		break;          /* UnInit, FinalInit, Reload, cache flushes, LRU: nothing to do */
	case 3:                 /* IsResident */
	case 5:                 /* IsInited */
	case 4:                 /* IsUnmodified */
		*r3 = 1;
		break;
	case 6:                 /* ShouldClean */
		*r3 = 0;
		break;
	case 7:                 /* MarkResident(page, physical page) */
		vm_map(m, page, arg2);
		*r3 = 0;
		break;
	case 8:                 /* MarkBacking(page, state): no longer resident (where it was pointed, if anywhere) */
		if (page < m->logical_pages)
			physmap_unmap(&m->physmap, &m->mem, phys_ops(m), page);
		*r3 = 0;
		break;
	case 20:                /* SetPTEntryGivenPage(68k page descriptor, page) */
		vm_map(m, arg2, page >> MEM_PAGE_SHIFT);
		*r3 = 0;
		break;
	case 9: case 23:        /* page-state changes only matter with VM on */
	case 17: case 18: case 24:      /* cacheability */
		*r3 = 0;
		break;
	case 10:                /* GetPhysicalPage */
		*r3 = physmap_phys(&m->physmap, page);
		break;
	case 11:                /* GetPhysicalAddress: unimplemented in the real kernel too */
		*r3 = 0xFFFFFFFFu;
		break;
	case 12: {              /* ExchangePages */
		uint32_t a = page << MEM_PAGE_SHIFT, b = arg2 << MEM_PAGE_SHIFT;
		if (!mem_ok(&m->mem, a, MEM_PAGE_SIZE, MEM_RW) || !mem_ok(&m->mem, b, MEM_PAGE_SIZE, MEM_RW)) {
			*r3 = 0xFFFFFFFFu;
			break;
		}
		uint8_t tmp[MEM_PAGE_SIZE];
		mem_invalidate(&m->mem, a, MEM_PAGE_SIZE);
		mem_invalidate(&m->mem, b, MEM_PAGE_SIZE);
		memcpy(tmp, mem_ptr(&m->mem, a), MEM_PAGE_SIZE);
		memcpy(mem_ptr(&m->mem, a), mem_ptr(&m->mem, b), MEM_PAGE_SIZE);
		memcpy(mem_ptr(&m->mem, b), tmp, MEM_PAGE_SIZE);
		break;
	}
	case 19:                /* GetPTEntryGivenPage */
		*r3 = physmap_phys(&m->physmap, page) << MEM_PAGE_SHIFT | M68PD_INITED | M68PD_RESIDENT;
		break;
	case 21:                /* PTest: why did this page fault? */
		*r3 = (page >> MEM_PAGE_SHIFT) >= m->logical_pages ? 1u << 14 : 1u << 15;
		break;
	case 25: {              /* AllocateMemory(first_page, page_count, align_mask) */
		uint32_t count = arg2;
		if ((int32_t)count <= 0 || page < VM_MAX_VIRTUAL_PAGES || page >= 0x100000u ||
		    count > 0x100000u - page || count >= m->logical_pages / 2) {
			*r3 = 0xFFFFFFFFu;
			break;
		}
		uint32_t addr = page << MEM_PAGE_SHIFT, size = count << MEM_PAGE_SHIFT;
		for (uint32_t a = addr; a - addr < size; a += MEM_PAGE_SIZE)
			if (mem_ok(&m->mem, a, 1, MEM_R)) {
				*r3 = 0xFFFFFFFFu;  /* already in use */
				return NULL;
			}
		memset(mem_ptr(&m->mem, addr), 0, size);
		mem_map(&m->mem, addr, size, MEM_RWX);
		/* the real kernel steals these pages from the top of RAM */
		set_logical_ram(m, m->logical_pages - count);
		*r3 = 1;
		break;
	}
	default:
		*r3 = 0xFFFFFFFFu;
		break;
	}
	return NULL;
}

/*
 * The guest tools, in window runs (and runs whose input script answers for
 * the window): looked for on the startup disk before Mac OS starts, and
 * offered once the Finder is up if they're missing or another version's
 * (see install.h). The startup disk is the partition the ROM file came from, or
 * (with --rom) the first with boot blocks.
 */
static void tools_startup(struct machine *m, const struct nk_boot_options *opt)
{
	bool apple_kept = m->install.check.apple_kept;  /* (across a restart: see restart_machine()) */
	install_init(&m->install);
	m->install.check.apple_kept = apple_kept;
	if (!m->tools_offer || opt->boot_floppy)
		return;
	if (opt->old_world) {
		/* The source image may lack the enabler and guest tools even after
		 * Mac OS has installed both on the writable .old-world.img. */
		m->tools_disk = m->early.drive;
		m->tools_part = 0;
		const struct disk *d = &m->disk[m->tools_disk];
		install_begin_early(&m->install, d->path, d->read_only, m->early.version);
		return;
	}
	bool found = opt->rom_from_disk && opt->rom_disk < opt->disks;
	unsigned disk = found ? opt->rom_disk : 0, part = found ? opt->rom_part : 0;
	for (unsigned k = 0; k < opt->disks && !found; k++)     /* (images: a shared folder isn't a startup disk) */
		for (unsigned p = 0; p < m->disk[k].partitions && !found; p++)
			if (disk_bootable(&m->disk[k], p)) {
				found = true;
				disk = k;
				part = p;
			}
	if (found) {
		m->tools_disk = disk;
		m->tools_part = part;
		install_begin(&m->install, opt->disk[disk], part, m->disk[disk].read_only);
	}
}

/* The installer's question or news, in the window (and the news printed, by install.c); not over the quit prompt */
static void tools_show(struct machine *m)
{
	struct install *in = &m->install;
	bool shown = false, news = false;
	if (m->prompting && m->prompt_quit)
		return;                 /* (shown when it's cancelled: see quit_answered()) */
	if (in->ask) {
		in->ask = false;
		shown = m->display && display_prompt(m->display, in->question, in->yes, "Not Now");
		if (shown)
			display_prompt_alt(m->display, in->never);
	}
	if (in->news_ready) {
		in->news_ready = false;
		char text[sizeof in->news];
		snprintf(text, sizeof text, "%c%s", in->news[0] >= 'a' && in->news[0] <= 'z' ? in->news[0] - 'a' + 'A' :
			 in->news[0], in->news[0] ? in->news + 1 : "");
		shown = news = m->display && display_prompt(m->display, text, "OK", NULL);
	}
	if (shown) {
		m->prompting = true;
		m->prompt_news = news;
		follow_cursor(m, host_ns());    /* (the pointer is the prompt's) */
	}
}

/*
 * At an idle call: true if the guest goes to the installer instead (see
 * install_idle()). `at_trap` at the idle hook, while the trap it watches is
 * being dispatched: _SynchIdleTime before Mac OS 9 (8.6 naps through
 * Multiprocessing Services too); Mac OS 9's Process Manager idles without
 * it, calling its idle routine (TRAP_IDLE_9 with TRAP_IDLE_9_SELECTOR in
 * D0) and napping with MPDelayUntil, so there the hook watches that trap
 * while the installer waits to go in.
 */
static bool tools_idle(struct machine *m, bool at_trap)
{
	if (m->net.mace.classic && mem_r32(&m->mem, 0xB18) == UINT32_MAX && finder_current(m))
		net_classic_finder(&m->net);
	bool diverted = false;
	bool putting_away = m->putaway.phase == PUTAWAY_INJECTED || m->putaway.phase == PUTAWAY_RUNNING;
	if (m->install.phase != INSTALL_OFF && m->install.phase != INSTALL_DONE) {
		struct install_idle w = { .mem = &m->mem, .helper = &m->helper, .finder = finder_current(m),
					  .tb = m->cpu.tb, .tb_hz = TIMEBASE_HZ,
					  .drive = m->disk[m->tools_disk].part[m->tools_part].drive_num,
					  .trap = at_trap && !putting_away ? m->watched_trap : 0 };
		for (unsigned k = 0; k < m->disks; k++)
			w.disk_bytes += m->disk[k].bytes_read + m->disk[k].bytes_written;
		diverted = install_idle(&m->install, &w);
		tools_show(m);
	}
	if (!diverted && m->putaway.phase != PUTAWAY_OFF) {     /* (the shared folder's volume put away: share_refresh()) */
		diverted = putaway_idle(&m->putaway, &m->mem, at_trap ? m->watched_trap : 0, !install_busy(&m->install),
					m->cpu.tb, TIMEBASE_HZ);
		if (m->putaway.phase == PUTAWAY_DONE)
			share_put_away_done(m);
	}
	bool waiting = m->install.phase == INSTALL_INJECT || putaway_waiting(&m->putaway);
	uint16_t trap = waiting && !m->synch_idle_seen ? TRAP_IDLE_9 : TRAP_SYNCH_IDLE_TIME;
	if (trap != m->watched_trap)
		watch_trap(m, trap);
	return diverted;
}

/*
 * The 3D engine's frames for the screen come at most one a vertical blank
 * of the display's (video_frame_shown()), which shows no more, and a real
 * Mac's 3D hardware drew games no faster. The engine draws as fast as the
 * host can, and games of the time go wrong at frame rates they never saw:
 * Unreal Tournament ticks its actors at least 5 ms at a time (its engine
 * clamps each tick's time to 0.005-0.4 s), so at the 400 frames a second
 * it reached, its game ran at twice the speed. The engine call that ended
 * the frame (QARenderEnd, or QASwapBuffers if that came first after
 * QARenderStart) returns once the display shows it: in real time the guest
 * waits in it, taking interrupts meanwhile (it makes the call again, which
 * goes no further until then: see frame_wait()); in instruction time guest
 * time moves on as if it had waited, as for disk transfers. OpenGL's
 * frames for the screen (aglSwapBuffers to a window's or the screen's port)
 * are paced the same way, each context its own source after RAVE's. In
 * real time the window shows each such frame when it's due, so they come
 * at an even pace there (rather than as the window's own updates happen to
 * fall, which run a little slower than 60 a second: now and then one would
 * show a frame twice and the next skip one).
 */
#define RAVE_DEVICE_GDEVICE 1u          /* (kQADeviceGDevice: a context drawing to a screen) */
#define RAVE_RENDER_START 13u           /* (kQARenderStart: the draw method) */
#define GL_FRAME_SOURCES (VIDEO_FRAME_SOURCES - RAVE_MAX_CONTEXTS)
_Static_assert(RAVE_MAX_CONTEXTS < VIDEO_FRAME_SOURCES, "a source for each 3D context, and OpenGL's");

static void blue_naps(struct machine *m, uint64_t until, bool idle);

/* Guest time now: in real time, what the host clock says it is (see nk_boot()) */
static uint64_t guest_now(const struct machine *m)
{
	if (!m->realtime)
		return m->cpu.tb;
	uint64_t tb = ns_to_tb(host_ns() - m->start_ns) + m->lead_tb;
	return tb > m->cpu.tb ? tb : m->cpu.tb;
}

/* A frame for the screen from a source (a 3D context), just ended by the call: true if the guest waits now */
static bool frame_paced(struct machine *m, unsigned source, uint32_t id)
{
	uint64_t now = guest_now(m), shown = video_frame_shown(&m->video, source, id, now);
	if (m->realtime && m->display)
		m->next_frame_ns = host_ns_at(m, shown, TIMEBASE_HZ);
	if (shown == now)
		return false;
	if (!m->realtime) {
		pass_guest_time(m, shown - now);
		return false;
	}
	m->frame_due = shown;
	m->frame_pc = m->cpu.pc;
	m->frame_sp = m->cpu.gpr[1];
	return true;
}

/* After an engine call, with each context's frame count before it: true if the guest waits now */
static bool frame_shown(struct machine *m, const struct ndrv_call *c, const unsigned long *frames)
{
	bool wait = false;
	for (unsigned k = 0; k < RAVE_MAX_CONTEXTS; k++) {
		const struct rave_context *x = &m->rave.ctx[k];
		if (c->entry == RAVE_ENTRY_DRAW + RAVE_RENDER_START && x->used && x->guest == c->arg[0])
			m->frame_started[k] = true;
		if (!c->done || !x->used || x->frames == frames[k] || !m->frame_started[k] ||
		    x->device_type != RAVE_DEVICE_GDEVICE)
			continue;
		m->frame_started[k] = false;
		wait |= frame_paced(m, k, x->guest);
	}
	return wait;
}

/* The guest made the call it waits in again (see frame_shown()) */
static const char *frame_wait(struct machine *m)
{
	if (opengl_frame_pending(&m->opengl)) {
		/*
		 * OpenGL's frame is being drawn and read back by the GPU meanwhile, and goes into
		 * guest memory a little before it's due (the window shows it then)
		 */
		uint64_t lead = ns_to_tb(opengl_frame_lead_ns(&m->opengl));
		if (guest_now(m) + lead < m->frame_due) {
			uint64_t t0 = host_ns();
			blue_naps(m, m->frame_due - lead, false);
			m->opengl.prof_pace += host_ns() - t0;
			return NULL;
		}
		opengl_frame_end(&m->opengl);
	}
	if (guest_now(m) >= m->frame_due) {
		m->frame_due = 0;
		m->cpu.pc += 4;         /* (its results have been in place since it ended the frame) */
	} else {
		uint64_t t0 = host_ns();
		blue_naps(m, m->frame_due, false);
		m->opengl.prof_pace += host_ns() - t0;
	}
	return NULL;
}

/*
 * Disk transfers take guest time, at the speeds of the drives of the day.
 * Without it, a program's launch or a file copy takes no time at all, and
 * Mac OS, which counts a process's processor time in whole ticks, can see a
 * busy process as never having run: the Mac OS 9 installer then waits
 * forever for its engine to start. A transfer moves guest time on by at most
 * a tick, so that a big one doesn't jump past what interrupts keep going,
 * such as sound.
 *
 * In real time, that puts guest time ahead of the host clock until
 * idle_wait() makes it up, which it doesn't while sound plays; and while
 * sound plays, guest time ahead is sound played ahead, which the host's
 * sound output can only drop: a movie streaming from disk ran guest time
 * 1.1 to 2.3 times as fast as the host clock, its sound in pieces
 * (docs/findings.md). So while sound plays, a transfer takes host
 * time instead, all of it, as a real drive's DMA does while the processor
 * goes on: the guest waits in the driver's call until it's over, taking
 * interrupts meanwhile (it makes the call again, which goes no further
 * until then, as for the 3D engine's frames), and guest time keeps the
 * host clock's pace. (A call made while another waits, from an interrupt,
 * or by another task than Mac OS's, moves guest time on as before.)
 */
#define HD_BYTES_PER_SECOND 20000000u   /* a hard disk around 2000 */
#define CD_BYTES_PER_SECOND 4000000u    /* a 24x to 32x CD-ROM drive */

/* A disk driver's step, whose transfers take guest time: true if the guest waits now */
static bool drive_call(struct machine *m, struct disk *d, struct ndrv_call *c)
{
	uint64_t moved = d->bytes_read + d->bytes_written;
	disk_driver_call(d, c, TIMEBASE_HZ);
	moved = d->bytes_read + d->bytes_written - moved;
	if (!moved)
		return false;
	uint64_t ticks = moved * TIMEBASE_HZ / (d->cdrom ? CD_BYTES_PER_SECOND : HD_BYTES_PER_SECOND);
	if (m->realtime && burgundy_playing(&m->sound) && !m->transfer_due && blue_running(m)) {
		m->disk_charged_tb += ticks;
		m->transfer_waits++;
		m->transfer_wait_tb += ticks;
		m->transfer_due = guest_now(m) + ticks;
		m->transfer_pc = m->cpu.pc;
		m->transfer_sp = m->cpu.gpr[1];
		return true;
	}
	ticks = ticks < TIMEBASE_HZ / 60 ? ticks : TIMEBASE_HZ / 60;
	m->disk_charged_tb += ticks;
	pass_guest_time(m, ticks);
	return false;
}

/* The guest made the disk driver's call it waits in again */
static const char *transfer_wait(struct machine *m)
{
	if (guest_now(m) >= m->transfer_due) {
		m->transfer_due = 0;
		m->cpu.pc += 4;         /* (its results have been in place since the transfer) */
	} else {
		blue_naps(m, m->transfer_due, false);
	}
	return NULL;
}

/*
 * A host call from a generated driver (see ndrv.h): run the native driver
 * one step, then either finish (CR0[EQ] set, result in r3) or have the stub
 * call a Mac OS routine (TVector in r12, arguments in r3..r10).
 */
static const char *host_call(struct machine *m, uint32_t selector)
{
	struct ppc_cpu *cpu = &m->cpu;
	if (m->net.mace.enabled && !m->net.mace.installed) {
		net_install_enet(&m->net);
		/* After PRAM initialization: route the default built-in Ethernet
		 * selection to .ENET0 (EtherTalk Alternative, atlk resource 10). */
		uint8_t *port = m->rtas.nvram + 0x1400 + 0xE0;
		if (m->net.mace.installed && m->net.mace.ethertalk && be32(port) == 0x0001000A)
			put_be32(port, 0xFFFF000A);
	}
	struct ndrv_call c = {
		.mem = &m->mem,
		.entry = cpu->gpr[11],
		.toc = cpu->gpr[2],
		.frame = cpu->gpr[1],
		.tb = cpu->tb,
	};
	memcpy(c.arg, &cpu->gpr[3], sizeof c.arg);
	memcpy(c.f, &cpu->fpr[1], sizeof c.f);
	if (!mem_ok(&m->mem, c.frame, 80, MEM_RW))
		return "driver stack frame not in writable memory";

	unsigned long frames[RAVE_MAX_CONTEXTS] = { 0 };       /* (the 3D engine's contexts', before the call) */
	bool transfer = false;          /* (a disk driver's call that the guest waits in) */
	switch (selector) {
	case HOSTCALL_VIDEO_DRIVER:
		video_driver_call(&m->video, &c);
		break;
	case HOSTCALL_TOOLS_HELPER:
		helper_call(&m->helper, &c, &m->video, &m->clip, &m->wheel);
		break;
	case HOSTCALL_TOOLS_RAVE:
		if (m->frame_due && cpu->pc == m->frame_pc && cpu->gpr[1] == m->frame_sp)
			return frame_wait(m);
		for (unsigned k = 0; k < RAVE_MAX_CONTEXTS; k++)
			frames[k] = m->rave.ctx[k].frames;
		rave_call(&m->rave, &c);
		break;
	case HOSTCALL_TOOLS_GL:
		if (m->frame_due && cpu->pc == m->frame_pc && cpu->gpr[1] == m->frame_sp)
			return frame_wait(m);
		m->opengl.defer_present = m->realtime;  /* (the guest waits for its frames: see frame_wait()) */
		opengl_library_call(&m->opengl, &c);
		break;
	case HOSTCALL_TOOLS_GLM:
		opengl_memory_call(&m->opengl, &c);
		break;
	case HOSTCALL_TOOLS_GLU:
		opengl_utility_call(&m->opengl, &c);
		break;
	case HOSTCALL_TOOLS_GL_TEST:
		gltest_call(&m->gltest, &c);
		break;
	case HOSTCALL_TOOLS_INSTALL:
		install_call(&m->install, &c);
		tools_show(m);
		break;
	case HOSTCALL_TOOLS_PIPPIN:
		pippin_call(m, &c);
		break;
	case HOSTCALL_TOOLS_ISP:
		isp_call(&m->isp, &c, &m->pad);
		isp_watch(m);
		break;
	case HOSTCALL_PUTAWAY:
		putaway_call(&m->putaway, &c);
		if (m->putaway.phase == PUTAWAY_DONE)
			share_put_away_done(m);
		break;
	case HOSTCALL_LANLIB:
		net_call(&m->net, &c);
		break;
	case HOSTCALL_FLOPPY_DRIVER: {
		if (!m->has_floppy)
			return "unknown host call";
		if (m->transfer_due && cpu->pc == m->transfer_pc && cpu->gpr[1] == m->transfer_sp)
			return transfer_wait(m);
		bool had = m->floppy.media;
		transfer = drive_call(m, &m->floppy, &c);
		if (had && !m->floppy.media)
			floppy_next(m);         /* (Mac OS ejected it) */
		break;
	}
	default: {
		if (selector - HOSTCALL_DISK_DRIVER >= m->disks)
			return "unknown host call";
		if (m->transfer_due && cpu->pc == m->transfer_pc && cpu->gpr[1] == m->transfer_sp)
			return transfer_wait(m);
		struct disk *d = &m->disk[selector - HOSTCALL_DISK_DRIVER];
		bool had = d->media;
		transfer = drive_call(m, d, &c);
		if (had && !d->media && d == m->drives.share)
			share_ejected(m);       /* (Mac OS ejected it) */
		break;
	}
	}

	if (c.done) {
		cpu->gpr[3] = c.result;
		if (c.set_f1)
			cpu->fpr[1] = c.f1_out;
		cpu->cr = (cpu->cr & 0x0FFFFFFFu) | 0x20000000u;
	} else {
		memcpy(&cpu->gpr[3], c.out, sizeof c.out);
		if (c.set_out_f)
			memcpy(&cpu->fpr[1], c.out_f, sizeof c.out_f);
		cpu->gpr[12] = c.tvector;
		cpu->cr &= 0x0FFFFFFFu;
	}
	if (selector == HOSTCALL_TOOLS_RAVE && frame_shown(m, &c, frames))
		return NULL;            /* (the guest makes the call again, until frame_wait() lets it return) */
	if (selector == HOSTCALL_TOOLS_GL && c.done && m->opengl.shown &&
	    frame_paced(m, RAVE_MAX_CONTEXTS + (m->opengl.shown - 1) % GL_FRAME_SOURCES, m->opengl.shown_id))
		return NULL;
	if (selector == HOSTCALL_TOOLS_GL)
		opengl_frame_end(&m->opengl);   /* (the guest doesn't wait for its turn: it goes in now) */
	if (transfer)
		return NULL;            /* (... until transfer_wait() does) */
	cpu->pc += 4;
	return NULL;
}

/* Returns NULL to keep running, or a reason to stop. */
/* BLUE_PERF: every second of host time, how fast the guest ran and how the host spent this thread's time */
static void perf_report(struct machine *m)
{
	uint64_t now = host_ns(), cycles, insns;
	if (now - m->perf_ns < 1000000000u || !perf_read(&m->perf, &cycles, &insns))
		return;
	uint64_t disk_read = 0, disk_written = 0;
	for (unsigned k = 0; k < m->disks; k++) {
		disk_read += m->disk[k].bytes_read;
		disk_written += m->disk[k].bytes_written;
	}
	if (m->perf_ns) {
		double s = (double)(now - m->perf_ns) * 1e-9, guest = (double)(m->cpu.icount - m->perf_icount);
		double c = (double)(cycles - m->perf_cycles), i = (double)(insns - m->perf_insns);
		printf("perf: %.0f million guest instructions/s; host: %.2f GHz, %.2f instructions/cycle, "
		       "%.1f instructions and %.1f cycles per guest instruction", guest / s * 1e-6, c / s * 1e-9,
		       i / (c ? c : 1), i / (guest ? guest : 1), c / (guest ? guest : 1));
		if (m->idle_ns != m->perf_idle_ns)
			printf("; idle %.0f%%", (double)(m->idle_ns - m->perf_idle_ns) * 1e-9 / s * 100);
		if (disk_read != m->perf_disk_read || disk_written != m->perf_disk_written)
			printf("; disks: %.1f MB/s read, %.1f MB/s written", (double)(disk_read - m->perf_disk_read) / s * 1e-6,
			       (double)(disk_written - m->perf_disk_written) / s * 1e-6);
		printf("\n");
		fflush(stdout);
	}
	m->perf_ns = now;
	m->perf_cycles = cycles;
	m->perf_insns = insns;
	m->perf_icount = m->cpu.icount;
	m->perf_idle_ns = m->idle_ns;
	m->perf_disk_read = disk_read;
	m->perf_disk_written = disk_written;
}

/*
 * BLUE_LOG_AUDIO: every second of host time while sound plays (or played
 * since the last report), how the host's sound queue fared (its depth
 * before each chunk was queued, chunks dropped when it was full, silence
 * added when it ran dry), and what paces it: the frames the guest's sound
 * DMA played, how far guest time is ahead of the host clock, the disk
 * transfers and the guest time they took, and how much longer than asked
 * the host's sleeps took.
 */
static void audio_report(struct machine *m)
{
	uint64_t now = host_ns();
	if (now - m->audio_log_ns < 1000000000u)
		return;
	uint64_t disk = 0;
	for (unsigned k = 0; k < m->disks; k++)
		disk += m->disk[k].bytes_read + m->disk[k].bytes_written;
	struct audio_stats a = { 0 };
	if (m->audio)
		audio_take_stats(m->audio, &a);
	uint64_t frames = m->sound.frames_played;
	if (m->audio_log_ns && (frames != m->log_frames || burgundy_playing(&m->sound))) {
		double s = (double)(now - m->audio_log_ns) * 1e-9, ms = a.rate ? 1000.0 / a.rate : 0;
		uint64_t naps = m->naps - m->log_naps;
		printf("audio @%.1f s: %.0f frames/s from the guest (%.1f ms apart at most); queue %.0f-%.0f ms, "
		       "played %+.2f%% to %+.2f%% fast, %lu chunks dropped, silence added %lu times; guest time %.1f ms "
		       "ahead; disks %.1f MB/s, taking %.0f ms/s; %llu sleeps, %.2f ms longer on average, %.1f ms at most\n",
		       (double)(now - m->start_ns) * 1e-9, (double)(frames - m->log_frames) / s,
		       (double)m->sound_gap_ns * 1e-6, a.queued_min * ms, a.queued_max * ms, a.skew_min * 1e-4,
		       a.skew_max * 1e-4, a.drops, a.pads,
		       (double)tb_to_ns(m->lead_tb) * 1e-6, (double)(disk - m->log_disk) / s * 1e-6,
		       (double)tb_to_ns(m->disk_charged_tb - m->log_charged_tb) * 1e-6 / s, (unsigned long long)naps,
		       naps ? (double)m->nap_over_ns / (double)naps * 1e-6 : 0.0, (double)m->nap_over_max_ns * 1e-6);
		fflush(stdout);
	}
	m->audio_log_ns = now;
	m->log_disk = disk;
	m->log_charged_tb = m->disk_charged_tb;
	m->log_frames = frames;
	m->log_naps = m->naps;
	m->nap_over_ns = m->nap_over_max_ns = 0;
	m->sound_gap_ns = 0;
}

/*
 * MPDispatch: the calls Multiprocessing Services make to NanoKernel 2 (call
 * number in r0), through `sc` or kernel call 8. As Blue's kernel reports
 * itself as 2.28 (see NK_INFO_VERSION), Mac OS 8.6 and later make some;
 * ROM files with parcels, for which Blue's kernel reports a blue task too
 * (mp_kernel), make more (see mp.h). Call 55 is the one 8.6's Process
 * Manager (its ProcessMgrSupport fragment) makes when nothing needs to
 * run, to sleep until the next process wake time (r3:r4, an AbsoluteTime;
 * the result is ignored). The processor naps until then, or until an
 * interrupt, as for PowerDispatch (see blue_naps()). With a NanoKernel 2's
 * blue task (mp_kernel), MPYieldWithHint (13), and a nap with no interrupt
 * pending, mark the emulator's PriorityShifty word as having yielded (see
 * blue_boost()).
 */
#define MP_YIELD_WITH_HINT 13u
#define MP_DELAY_UNTIL 55u

/* Their names, after the reverse-engineered NanoKernel 2 (github.com/elliotnunn/powermac-rom) */
static const char *mp_call_name(unsigned n)
{
	static const char *const names[134] = {
		[2] = "MPRegisterCpuPlugin", [3] = "MPProcessors", [4] = "MPCreateProcess",
		[5] = "MPTerminateProcess", [6] = "MPDeleteProcess", [11] = "MPIsTaskBlue",
		[13] = "MPYieldWithHint", [14] = "MPSetTaskWeight", [15] = "MPCreateQueue",
		[16] = "MPDeleteQueue", [17] = "MPNotifyQueue", [18] = "MPWaitOnQueue", [19] = "MPQueryQueue",
		[20] = "MPCreateSemaphore", [21] = "MPDeleteSemaphore", [22] = "MPSignalSemaphore",
		[23] = "MPWaitOnSemaphore", [24] = "MPQuerySemaphore", [25] = "MPCreateCriticalRegion",
		[26] = "MPDeleteCriticalRegion", [27] = "MPEnterCriticalRegion", [28] = "MPExitCriticalRegion",
		[29] = "MPQueryCriticalRegion", [30] = "NKSetTimerNotify", [31] = "MPArmTimer",
		[32] = "MPCancelTimer", [33] = "MPDelayUntil", [37] = "MPGetNextID", [38] = "MPGetNextTaskID",
		[39] = "MPSetQueueReserve",
		[40] = "NKCreateTimer", [41] = "NKDeleteTimer", [42] = "MPCreateProcessor",
		[43] = "MPDeleteProcessor", [44] = "MPStartScheduling", [45] = "MPStopScheduling",
		[46] = "MPCpuPlugin", [49] = "MPCreateEvent", [50] = "MPDeleteEvent", [51] = "MPSetEvent",
		[52] = "MPWaitForEvent", [53] = "MPQueryEvent", [54] = "MPSetSWIEvent", [55] = "MPDelayUntilSys",
		[56] = "MPSetExceptionHandler", [57] = "MPThrowException", [62] = "MPGetNextCpuID",
		[64] = "MPCreateNotification", [65] = "MPDeleteNotification",
		[66] = "MPModifyNotification", [67] = "MPCauseNotification", [68] = "MPGetPageSizeClasses",
		[69] = "MPGetPageSize", [70] = "MPCreateAddressSpace", [71] = "MPDeleteAddressSpace",
		[72] = "MPCreateArea", [73] = "MPCreateAliasArea", [74] = "MPDeleteArea", [75] = "MPSetAreaSize",
		[76] = "MPSetAreaAccess", [77] = "MPSetAreaBackingProvider", [79] = "MPGetNextAreaID",
		[80] = "MPGetAreaFromAddress", [81] = "MPGetPhysicalAddress", [82] = "MPRegisterAger",
		[83] = "MPGetFreePage", [84] = "MPPutFreePage", [85] = "MPMapPage", [86] = "MPUnmapPages",
		[87] = "MPLockPages", [88] = "MPUnlockPages", [89] = "MPHoldPages", [90] = "MPUnholdPages",
		[91] = "MPGetPageAttributes", [92] = "MPSetPageAttributes", [93] = "MPGetPageAge",
		[94] = "MPSetPageAge", [95] = "MPFindVictimPage", [96] = "MPDebugPutString",
		[97] = "MPDebugPutHex", [98] = "MPGetPhysicalExtent", [99] = "MPSetBlueProcessID",
		[100] = "MPGetFreePageCount", [101] = "MPGetUnheldPageCount", [102] = "MPGetKernelStateSize",
		[103] = "MPGetKernelState", [104] = "MPRegisterThermalHandler", [105] = "MPRegisterPMFHandler",
		[106] = "MPMarkPMFTask", [107] = "NKLocateInfoRecord", [108] = "NKSetPrInfoClockRates",
		[114] = "MPSetTaskCPU", [116] = "MPGetNextIDOwnedByProcess", [117] = "MPCurrentAddressSpace",
		[118] = "MPHomeAddressSpace", [119] = "MPSetTaskAddressSpace", [121] = "MPRegisterExternalHandler",
		[122] = "KCPropogateExternalInterrupt", [123] = "MPGetAreaAccess", [124] = "MPDebugPutDec",
		[125] = "MPGetNextAreaFromAddress", [126] = "KCSetTaskType", [127] = "MPMakePhysicallyContiguous",
		[129] = "MPGetPageHoldLockCounts", [130] = "MPSetSubPageAccess", [131] = "NKSetClockStep",
		[132] = "NKSetClockDriftCorrection",
	};
	return n < 134 && names[n] ? names[n] : "unnamed";
}

/*
 * Puts task `to` (mp_next()'s) on the processor in place of the current
 * one: their registers change places (the blue task's NanoKernel 1 state
 * stays where it is: see blue_running()). If it's the blue task, napping
 * with nothing else to run, the rest of its nap is idle.
 */
static void switch_task(struct machine *m, uint32_t to)
{
	struct ppc_cpu *cpu = &m->cpu;
	if (to == m->mp.blue_task && mp_napping(&m->mp))
		idle_wait(m, mp_lookup(&m->mp, to, MP_TASK)->task.deadline);
	if (to == m->mp.current) {
		mp_switch(&m->mp, to, cpu->tb);
		return;
	}
	struct mp_regs *out = mp_regs(&m->mp, m->mp.current), *in = mp_regs(&m->mp, to);
	if (m->mp.log)
		printf("mp: task 0x%08X -> 0x%08X (pc 0x%08X -> 0x%08X) @%llu\n", m->mp.current, to, cpu->pc, in->pc,
		       (unsigned long long)cpu->icount);
	if (out) {
		memcpy(out->gpr, cpu->gpr, sizeof out->gpr);
		memcpy(out->fpr, cpu->fpr, sizeof out->fpr);
		out->cr = cpu->cr;
		out->xer = cpu->xer;
		out->lr = cpu->lr;
		out->ctr = cpu->ctr;
		out->pc = cpu->pc;
		out->fpscr = cpu->fpscr;
		if (cpu->altivec)
			vmx_save(&out->vectors, cpu);
	}
	memcpy(cpu->gpr, in->gpr, sizeof cpu->gpr);
	memcpy(cpu->fpr, in->fpr, sizeof cpu->fpr);
	cpu->cr = in->cr;
	cpu->xer = in->xer;
	cpu->lr = in->lr;
	cpu->ctr = in->ctr;
	cpu->pc = in->pc;
	ppc_fp_set_fpscr(cpu, in->fpscr);
	if (cpu->altivec)
		vmx_load(cpu, &in->vectors);
	cpu->resv_valid = false;
	mp_switch(&m->mp, to, cpu->tb);
}

/*
 * The blue task naps until guest time `until` (UINT64_MAX: an interrupt):
 * Multiprocessing Services' tasks that are ready run meanwhile (see
 * mp_nap()), else the processor idles (`idle`; otherwise it waits for its
 * 3D engine: see nap()). Not while an interrupt waits for it.
 */
static void blue_naps(struct machine *m, uint64_t until, bool idle)
{
	if (m->mp_kernel && blue_running(m) && !m->ipl && blue_interruptible(m) && mp_nap(&m->mp, until) != MP_NAP_IDLE)
		return;
	if (idle)
		idle_wait(m, until);
	else
		nap(m, until, false);
}

/*
 * The CPU plugin, for the machine's processors (starting others, their
 * clocks, power and temperature): Mac OS registers one with
 * MPRegisterCpuPlugin (call 2: coherence group r3, 0 the machine's; the
 * plugin's page-aligned code r4 and size r5; its descriptor r6, in it: a
 * table of stacks by processor +0, its routine count +0x1C, their
 * transition vectors +0x20), and calls its routines with MPCpuPlugin
 * (call 46: selector r3, arguments r4-r10). NanoKernel 2 runs one there and
 * then (SIGP), in supervisor mode with interrupts off, on the processor's
 * stack with r3 its index (0), returning to the emulator's
 * ReturnFromException trap; its r3 and r4 are the call's results, the
 * caller's other registers stay. An exception in it ends it with
 * MP_CPU_PLUGIN_FAULT_ERR (here: anything but a trap, a device register's
 * access or mfmsr, so supervisor-only registers too).
 */
#define MP_REGISTER_CPU_PLUGIN 2u
#define MP_CPU_PLUGIN 46u
#define CPU_PLUGIN_ROUTINES 64u                 /* (at most) */
#define CPU_PLUGIN_INSNS 10000000u              /* (a routine that runs longer has hung) */
#define SUPERVISOR_MSR (USER_MSR & ~0xC000u)    /* (EE and PR off) */

static int32_t cpu_plugin_register(struct machine *m)
{
	const uint32_t *r = m->cpu.gpr;
	struct mp *mp = &m->mp;
	if ((r[4] | r[5]) & (MEM_PAGE_SIZE - 1) || !r[5])
		return MP_INSUFFICIENT_RESOURCES_ERR;
	if (r[3] && r[3] != mp->coherence_group)        /* (0: the machine's, the only one) */
		return MP_INVALID_ID_ERR;
	if (!r[6]) {
		mp->plugin.desc = 0;
		return MP_INVALID_ID_ERR;
	}
	if (r[6] - r[4] >= r[5] || !mem_ok(&m->mem, r[6], 0x20, MEM_R))
		return MP_INSUFFICIENT_RESOURCES_ERR;
	if (mp->plugin.desc)
		return MP_INVALID_ID_ERR;
	mp->plugin.base = r[4];
	mp->plugin.size = r[5];
	mp->plugin.desc = r[6];
	mp->plugin.routines = mem_r32(&m->mem, r[6] + 0x1C);
	return mp->plugin.routines > CPU_PLUGIN_ROUTINES ? MP_INSUFFICIENT_RESOURCES_ERR : MP_NO_ERR;
}

/* Runs the plugin's routine `selector` to its end; returns its r3 (r4 in *r4), or MP_CPU_PLUGIN_FAULT_ERR. */
static int32_t cpu_plugin_run(struct machine *m, uint32_t selector, uint32_t *r4)
{
	struct ppc_cpu *cpu = &m->cpu;
	struct mem *mem = &m->mem;
	uint32_t desc = m->mp.plugin.desc, tv = desc + 0x20 + 4 * selector;
	if (!mem_ok(mem, tv, 4, MEM_R) || !mem_ok(mem, desc, 4, MEM_R) || !mem_ok(mem, mem_r32(mem, desc), 4, MEM_R))
		return MP_CPU_PLUGIN_FAULT_ERR;
	tv = mem_r32(mem, tv);
	if (!mem_ok(mem, tv, 8, MEM_R))
		return MP_CPU_PLUGIN_FAULT_ERR;
	cpu->pc = mem_r32(mem, tv);
	cpu->gpr[2] = mem_r32(mem, tv + 4);
	cpu->gpr[1] = mem_r32(mem, mem_r32(mem, desc));
	cpu->gpr[3] = 0;
	cpu->lr = trap_table(m);
	for (uint64_t end = cpu->icount + CPU_PLUGIN_INSNS; cpu->icount < end;) {
		enum ppc_exit e = ppc_run(cpu, end - cpu->icount);
		if (e == PPC_EXIT_TRAP) {
			*r4 = cpu->gpr[4];
			return (int32_t)cpu->gpr[3];
		} else if (e == PPC_EXIT_PRIV && is_mfmsr(cpu->exit_insn)) {
			cpu->gpr[(cpu->exit_insn >> 21) & 31] = SUPERVISOR_MSR | (cpu->altivec ? MSR_VEC : 0);
			cpu->pc += 4;
		} else if (e == PPC_EXIT_DSI && mmio_find(&m->bus, cpu->fault_addr)) {
			update_device_time(m);
			if (mmio_emulate(&m->bus, cpu) != MMIO_DONE)
				break;
		} else if (e == PPC_EXIT_BREAK) {
			cpu->break_skip = true;
		} else if (e != PPC_EXIT_BUDGET) {
			if (m->mp.log)
				printf("mp: CPU plugin routine %u: exit %s at pc 0x%08X (insn 0x%08X)\n", selector,
				       ppc_exit_name(e), cpu->pc, cpu->exit_insn);
			break;
		}
	}
	*r4 = cpu->gpr[4];
	return MP_CPU_PLUGIN_FAULT_ERR;
}

static int32_t cpu_plugin_call(struct machine *m)
{
	struct ppc_cpu *cpu = &m->cpu;
	uint32_t selector = cpu->gpr[3], r4 = cpu->gpr[4];
	if (!m->mp.plugin.desc)
		return MP_NO_CPU_PLUGIN_ERR;
	if (selector >= m->mp.plugin.routines)
		return MP_CPU_PLUGIN_SELECTOR_ERR;
	struct mp_regs caller;
	memcpy(caller.gpr, cpu->gpr, sizeof caller.gpr);
	memcpy(caller.fpr, cpu->fpr, sizeof caller.fpr);
	caller.cr = cpu->cr;
	caller.xer = cpu->xer;
	caller.lr = cpu->lr;
	caller.ctr = cpu->ctr;
	caller.fpscr = cpu->fpscr;
	if (cpu->altivec)
		vmx_save(&caller.vectors, cpu);
	int32_t result = cpu_plugin_run(m, selector, &r4);
	memcpy(cpu->gpr, caller.gpr, sizeof cpu->gpr);
	memcpy(cpu->fpr, caller.fpr, sizeof cpu->fpr);
	cpu->cr = caller.cr;
	cpu->xer = caller.xer;
	cpu->lr = caller.lr;
	cpu->ctr = caller.ctr;
	ppc_fp_set_fpscr(cpu, caller.fpscr);
	if (cpu->altivec)
		vmx_load(cpu, &caller.vectors);
	cpu->resv_valid = false;
	cpu->gpr[4] = r4;
	return result;
}

/* Makes call r0; the caller resumes at next_pc once it's done (a task that blocks in it makes it again). */
static const char *kcall_mp_dispatch(struct machine *m, uint32_t next_pc)
{
	struct ppc_cpu *cpu = &m->cpu;
	bool yields = cpu->gpr[0] == MP_YIELD_WITH_HINT || (cpu->gpr[0] == MP_DELAY_UNTIL && !m->ipl);
	if (m->mp_kernel && yields && blue_running(m))
		set_shifty(m, SHIFTY_YIELDED, SHIFTY_CLEARED);
	if (cpu->gpr[0] == MP_DELAY_UNTIL && blue_running(m)) {
		tools_idle(m, false);
		blue_naps(m, (uint64_t)cpu->gpr[3] << 32 | cpu->gpr[4], true);
		cpu->gpr[3] = 0;                /* noErr */
		cpu->pc = next_pc;
		return NULL;
	}
	if (m->mp_kernel && (cpu->gpr[0] == MP_REGISTER_CPU_PLUGIN || cpu->gpr[0] == MP_CPU_PLUGIN)) {
		uint32_t r3 = cpu->gpr[3], r4 = cpu->gpr[4], r5 = cpu->gpr[5];
		int32_t status = cpu->gpr[0] == MP_CPU_PLUGIN ? cpu_plugin_call(m) : cpu_plugin_register(m);
		if (m->mp.log)
			printf("mp: call %u (r3=0x%08X r4=0x%08X r5=0x%08X) -> %d\n", cpu->gpr[0], r3, r4, r5, status);
		cpu->gpr[3] = (uint32_t)status;
		cpu->pc = next_pc;
		return NULL;
	}
	if (!m->mp_kernel || !mp_call(&m->mp, cpu, &m->mem)) {
		printf("MPDispatch: call %u (%s; r3=0x%08X r4=0x%08X r5=0x%08X r6=0x%08X) at pc 0x%08X, lr 0x%08X\n",
		       cpu->gpr[0], mp_call_name(cpu->gpr[0]), cpu->gpr[3], cpu->gpr[4], cpu->gpr[5], cpu->gpr[6],
		       cpu->pc, cpu->lr);
		return "unimplemented Multiprocessing Services call";
	}
	uint8_t *count = m->kdp + KDP_NK_INFO + NKI_TASK_COUNT;
	if (be32(count) != m->mp.tasks) {
		put_be32(count, m->mp.tasks);
		kdp_sync(m);
	}
	if (mp_lookup(&m->mp, m->mp.current, MP_TASK)->task.state != MP_TASK_BLOCKED)
		cpu->pc = next_pc;
	return NULL;
}

/*
 * `sc` under NanoKernel 2: r0 -1 tests quickly whether the current task is
 * the blue one (r0 its flag, 0x00200000, or 0; CR0 EQ if it isn't); -2
 * too, with the task's word for Multiprocessing Services (call 12's) in r0.
 * The rest are Multiprocessing Services calls.
 */
#define NK2_FLAG_BLUE 0x00200000u

/*
 * The guest's handlers in the kernel's vector tables (see KDP_VEC_SYSTEM).
 * Whether table `table` (0-2) has one of its own for vector `vec`:
 */
static bool hw_hooked(const struct machine *m, unsigned table, unsigned vec)
{
	return be32(m->kdp + KDP_VEC_SYSTEM + (table * KDP_VEC_COUNT + vec) * 4) != hw_stub(m, table, vec);
}

/* The page before the Kernel Data Page, once it's needed: the kernel's handlers' stand-ins, and the EWA's start */
static bool hw_map(struct machine *m)
{
	if (m->hw_mapped)
		return true;
	uint32_t page = hw_page(m);
	uint8_t flags = m->mem.pageflags[page >> MEM_PAGE_SHIFT];
	static const uint8_t zero[MEM_PAGE_SIZE];
	/* (free, or one of the zeros fill_page_holes() puts beside mapped pages) */
	if ((flags & (MEM_W | MEM_X)) || ((flags & MEM_R) && memcmp(mem_ptr(&m->mem, page), zero, MEM_PAGE_SIZE))) {
		if (m->hw_log)
			printf("hw: 0x%08X is in use (flags 0x%02X)\n", page, flags);
		return false;
	}
	mem_map(&m->mem, page, MEM_PAGE_SIZE, MEM_RWX);
	uint8_t buf[MEM_PAGE_SIZE] = { 0 };     /* (the stand-ins are invalid instructions, 0: see hw_pass()) */
	for (unsigned v = 0; v < KDP_VEC_COUNT; v++)
		put_be32(buf + HW_MARKER + v * 4, v << 8);
	put_be32(buf + EWA_PA_IRP, m->ci.la_info_record);
	put_be32(buf + EWA_PA_KDP, m->ci.la_kernel_data);
	if (m->cpu.altivec)
		put_be32(buf + 0x698, NK_FLAG_VEC);     /* PSA.FlagsTemplate, KDP - 0x968 */
	mem_load(&m->mem, page, buf, MEM_PAGE_SIZE);
	m->hw_mapped = true;
	return true;
}

/*
 * Calls the guest's handler for vector `vec` from table `table`, as the
 * NanoKernel's exception stubs do: in supervisor mode with translation
 * off, SRR0 the address to return to and SRR1 the MSR, SPRG1 r1, SPRG2 LR,
 * SPRG0 the EWA and SPRG3 the table, r1 the handler and LR the vector
 * number after the stub's blrl. (The handler runs in Blue's memory as it
 * is: with logical addresses physical ones, its own code and data are where
 * it thinks.)
 */
static const char *hw_vector(struct machine *m, unsigned table, unsigned vec, uint32_t srr0)
{
	struct ppc_cpu *cpu = &m->cpu;
	struct priv *p = &m->priv;
	if (!hw_map(m))
		return "a handler in the kernel's vector table, but the page before the Kernel Data Page is in use";
	uint32_t ewa = hw_page(m), handler = be32(m->kdp + KDP_VEC_SYSTEM + (table * KDP_VEC_COUNT + vec) * 4);
	mem_w32(&m->mem, ewa + EWA_PA_CONTEXT_BLOCK, m->system ? m->system_cb : m->native_cb);
	mem_w32(&m->mem, ewa + EWA_FLAGS, m->flags);
	mem_w32(&m->mem, ewa + EWA_ENABLES, m->enables);
	p->spr[SPR_SRR0] = srr0;
	p->spr[SPR_SRR1] = p->msr;
	p->spr[SPR_SPRG0] = m->ci.la_kernel_data;
	p->spr[SPR_SPRG0 + 1] = cpu->gpr[1];
	p->spr[SPR_SPRG0 + 2] = cpu->lr;
	p->spr[SPR_SPRG0 + 3] = m->ci.la_kernel_data + KDP_VEC_SYSTEM + table * KDP_VEC_COUNT * 4;
	if (!m->hw_super) {
		m->hw_sdr1 = p->spr[SPR_SDR1];
		memcpy(m->hw_bat, &p->spr[SPR_IBAT0U], sizeof m->hw_bat);
		memcpy(m->hw_sr, p->sr, sizeof m->hw_sr);
	}
	p->msr = HW_SUPERVISOR_MSR;
	m->hw_super = true;
	m->hw_calls++;
	if (m->hw_log && m->hw_calls <= 64)
		printf("hw: vector 0x%X (table %u) -> handler 0x%08X from pc 0x%08X (r3=0x%08X r4=0x%08X r5=0x%08X) @%llu\n",
		       vec << 8, table, handler, srr0 - 4, cpu->gpr[3], cpu->gpr[4], cpu->gpr[5],
		       (unsigned long long)cpu->icount);
	cpu->gpr[1] = handler;
	cpu->lr = ewa + HW_MARKER + vec * 4;
	cpu->pc = handler;
	cpu->resv_valid = false;
	return NULL;
}

static const char *kernel_system_call(struct machine *m);

/*
 * The guest's handler went on to the kernel's (the stand-in for it in the
 * table it replaced): the kernel takes the exception back as it was, with
 * r1, LR and the MSR from SPRG1, SPRG2 and SRR1, and handles it itself.
 */
static const char *hw_pass(struct machine *m)
{
	struct ppc_cpu *cpu = &m->cpu;
	struct priv *p = &m->priv;
	uint32_t off = cpu->pc - hw_page(m) - HW_STUB;
	unsigned table = off / 0x100, vec = off % 0x100 / 4;
	cpu->gpr[1] = p->spr[SPR_SPRG0 + 1];
	cpu->lr = p->spr[SPR_SPRG0 + 2];
	p->msr = p->spr[SPR_SRR1];
	m->hw_super = false;
	m->hw_passes++;
	if (m->hw_log && m->hw_passes <= 64)
		printf("hw: vector 0x%X (table %u) passed on to the kernel, for pc 0x%08X\n", vec << 8, table,
		       p->spr[SPR_SRR0] - 4);
	if (vec != VEC_SYSTEM_CALL)
		return "an exception the guest's handler passed back to the kernel, which it doesn't take that way yet";
	cpu->pc = p->spr[SPR_SRR0] - 4;
	return kernel_system_call(m);
}

/* Whether the translation (SDR1, the BATs, the segment registers) is still what it was when a guest's handler was called */
static bool hw_translation_kept(const struct machine *m)
{
	const struct priv *p = &m->priv;
	return p->spr[SPR_SDR1] == m->hw_sdr1 && !memcmp(m->hw_bat, &p->spr[SPR_IBAT0U], sizeof m->hw_bat) &&
	       !memcmp(m->hw_sr, p->sr, sizeof m->hw_sr);
}

/*
 * After a privileged instruction in a guest's handler: back in user mode
 * (rfi), or with translation on, it goes on only if the translation is still
 * Mac OS's; other page tables need the processor's MMU, which Blue doesn't have.
 */
static const char *hw_check(struct machine *m, uint32_t pc)
{
	const struct priv *p = &m->priv;
	bool user = !priv_supervisor(p);
	if (!user && !(p->msr & (MSR_IR | MSR_DR)))
		return NULL;
	if (!hw_translation_kept(m)) {
		printf("hw: at pc 0x%08X the guest's handler turned translation on (MSR 0x%08X, SRR0 0x%08X) with its own:"
		       " SDR1 0x%08X (was 0x%08X)\n", pc, p->msr, p->spr[SPR_SRR0], p->spr[SPR_SDR1], m->hw_sdr1);
		for (unsigned k = 0; k < 16; k++)
			if (p->spr[SPR_IBAT0U + k] != m->hw_bat[k])
				printf("hw:   %cBAT%u%c 0x%08X (was 0x%08X)\n", k < 8 ? 'I' : 'D', k % 8 / 2,
				       k % 2 ? 'L' : 'U', p->spr[SPR_IBAT0U + k], m->hw_bat[k]);
		for (unsigned k = 0; k < 16; k++)
			if (p->sr[k] != m->hw_sr[k])
				printf("hw:   SR%u 0x%08X (was 0x%08X)\n", k, p->sr[k], m->hw_sr[k]);
		return "the guest switched to its own page tables, which need the PowerPC's MMU (not emulated)";
	}
	if (user) {
		if (m->hw_log && m->hw_calls <= 64)
			printf("hw: back in user mode at pc 0x%08X (MSR 0x%08X)\n", m->cpu.pc, p->msr);
		m->hw_super = false;
	}
	return NULL;
}

static const char *system_call(struct machine *m)
{
	struct ppc_cpu *cpu = &m->cpu;
	if (blue_running(m) && !m->system && hw_hooked(m, 1, VEC_SYSTEM_CALL))
		return hw_vector(m, 1, VEC_SYSTEM_CALL, cpu->pc + 4);
	return kernel_system_call(m);
}

/* The kernel's own `sc`: Multiprocessing Services, and the quick calls (r0 -1 and -2) */
static const char *kernel_system_call(struct machine *m)
{
	struct ppc_cpu *cpu = &m->cpu;
	int32_t n = (int32_t)cpu->gpr[0];
	if (n != -1 && n != -2)
		return kcall_mp_dispatch(m, cpu->pc + 4);
	bool blue = blue_running(m);
	if (n == -1)
		cpu->gpr[0] = blue ? NK2_FLAG_BLUE : 0;
	else
		cpu->gpr[0] = mp_lookup(&m->mp, m->mp.current, MP_TASK)->task.label;
	cpu->cr = (cpu->cr & 0x0FFFFFFFu) | (blue ? CR_GT : CR_EQ) << 28 | (cpu->xer & XER_SO ? CR_SO : 0) << 28;
	cpu->pc += 4;
	return NULL;
}

/* Calls made through the emulator's trap table return to LR; others to the next instruction. */
static uint32_t kcall_return_pc(const struct machine *m)
{
	return m->cpu.pc - trap_table(m) < 16 * 4 ? m->cpu.lr : m->cpu.pc + 4;
}

static const char *kernel_call(struct machine *m, unsigned n)
{
	struct ppc_cpu *cpu = &m->cpu;
	uint32_t table = trap_table(m);
	const char *why;

	if (n != 8 && !blue_running(m))
		return "kernel call from a task other than the blue one";

	if (n == 0)
		return kcall_return_from_exception(m);

	if (n == 1) {   /* RunAlternateContext(cb r3, interrupt test mask r4) */
		uint32_t cb = cpu->gpr[3];
		if (cpu->gpr[4] & cpu->cr) {    /* an interrupt is pending: let the emulator take it first */
			cpu->pc = cpu->lr;
			return NULL;
		}
		m->native_cb = cb;
		mem_w32(&m->mem, cb + CB_INTRA_HANDLER_RETURN, table);
		m->flags &= 0x00FFFFFFu;
		return switch_context(m, cb, cpu->lr);
	}

	switch (n) {
	case 2:     /* ResetSystem (68k RESET): the kernel re-initializes itself and resumes (with the skeleton key, see priv.h) */
		if (priv_skeleton_key(&m->priv, cpu->gpr) && m->priv.keys <= 4)
			printf("kernel: skeleton key inserted at pc 0x%08X: MSR 0x%08X @%llu\n", cpu->pc, m->priv.msr,
			       (unsigned long long)cpu->icount);
		break;
	case 4:     /* PrioritizeInterrupts: re-evaluate pending interrupts */
		update_device_time(m);
		update_interrupts(m, true);
		break;
	case 3:     /* VMDispatch (68k FE0A) */
		why = kcall_vm_dispatch(m);
		if (why)
			return why;
		break;
	case 5:     /* PowerDispatch(selector r3, CR interrupt mask r4): 0-7 doze/nap/sleep, 8 suspend, 9 ICCR */
		if (cpu->gpr[3] > 11) {
			cpu->gpr[3] = 0xFFFFFFFFu;
			break;
		}
		if (cpu->gpr[3] <= 7 && !(cpu->gpr[4] & cpu->cr)) {
			cuda_doze(&m->cuda, cpu->tb / (TIMEBASE_HZ / 1000));   /* (Mac OS 9.2.2's power manager dozing) */
			tools_idle(m, false);
			blue_naps(m, UINT64_MAX, true); /* until an interrupt: there's no processor state to lose */
		}
		cpu->gpr[3] = 0;
		break;
	case 6:     /* RTASDispatch: r3 = argument block; returns 0, or -1 if unusable */
		cpu->gpr[3] = rtas_call(&m->rtas, &m->mem, cpu->gpr[3]) ? 0 : 0xFFFFFFFFu;
		if (m->rtas.power_off)
			return "guest powered off";
		if (m->rtas.reboot)
			return "guest restarted";
		break;
	case 7:     /* CacheDispatch(flags << 16 | cache r3: 1 L1, 2 L2) */
		if ((cpu->gpr[3] & 0xFFFFu) <= 2)
			return "unimplemented kernel call";
		/*
		 * A selector above 2 (Mac OS 9.2.2's Power Manager asks for 4 as it
		 * dozes): both NanoKernels answer -2, in the low half; the high
		 * half is the caller's r23's, which their return path ANDs in.
		 */
		cpu->gpr[3] = (cpu->gpr[23] & 0xFFFF0000u) | 0xFFFEu;
		break;
	case 8:     /* MPDispatch: Multiprocessing Services, NanoKernel 2's (call r0) */
		return kcall_mp_dispatch(m, kcall_return_pc(m));
	default:
		return "unimplemented kernel call";
	}

	cpu->pc = kcall_return_pc(m);
	return NULL;
}

/*
 * Kernel calls the engines have made in place (see ppc.h): 0 and 1 in
 * their common cases, RunAlternateContext with no interrupt pending, and
 * ReturnFromException resuming (verdict 0) or ending the alternate
 * context (32-255), which can't fail; anything else exits.
 *
 * With the devices to be brought up to date (after an exit that may have
 * touched them, such as the idle hook's, or at a sync point), the exit
 * would do that first, at this instruction; so that's done here, at the
 * instruction count and time base the exit would have (`done` added),
 * and the call goes on in place if that changed no interrupt and nothing
 * else is waiting for the main loop; otherwise it exits, the devices now
 * up to date, as the exit would have had them (and not due again: their
 * next event is later). Not while a DMA channel or sound moves (the next
 * device event is then now: the exit would bring them up to date again).
 */
static bool kcall_common(struct machine *m, unsigned n)
{
	struct ppc_cpu *cpu = &m->cpu;
	uint32_t r3 = cpu->gpr[3];
	bool common;
	if (n == 1)
		common = !(cpu->gpr[4] & cpu->cr) && mem_ok(&m->mem, r3, CB_SIZE, MEM_RW) &&
			 (!cpu->altivec || (m->alternate_vectors && m->alternate_vectors->cb == r3));
	else
		common = n == 0 && (r3 == 0 || (r3 >= 32 && r3 < 256 && !m->system &&
						 mem_ok(&m->mem, m->system_cb, CB_SIZE, MEM_RW)));
	if (!common)
		return false;
	kernel_call(m, n);
	cpu->exit_insn = TWI_KCALL | n;         /* (as the exit would leave it) */
	m->kcalls_in_place[n]++;
	return true;
}

__attribute__((noinline)) static bool kcall_dirty(struct machine *m, unsigned n, uint64_t done)
{
	struct ppc_cpu *cpu = &m->cpu;
	if (m->dbdma.poll || burgundy_moving(&m->sound))
		return false;
	uint64_t icount = cpu->icount, tb = cpu->tb;
	cpu->icount += done;
	cpu->tb += done * cpu->tb_step;
	update_device_time(m);
	bool changed = update_interrupts(m, false);
	m->dev_dirty = false;
	m->dev_next_tb = device_next_tb(m);
	bool other = changed || m->preempt || device_stop(m) || m->mp.swi || m->mp.yield ||
		     (m->mp_kernel && blue_interruptible(m) && mp_due(&m->mp, cpu->tb));
	cpu->icount = icount;
	cpu->tb = tb;
	if (other)
		return false;
	in_place(m, m->in_place_on);                    /* (as for the run the loop would start next) */
	return kcall_common(m, n);
}

static bool kcall_in_place(struct ppc_cpu *cpu, unsigned n, uint64_t done)
{
	struct machine *m = (struct machine *)((char *)cpu - offsetof(struct machine, cpu));
	return m->dev_dirty ? kcall_dirty(m, n, done) : kcall_common(m, n);
}

/*
 * What the engines may do in place (see ppc.h) in the main loop's runs
 * (`on`): what changes nothing else the kernel would do at the exit, so
 * not once devices are due to change by themselves or Multiprocessing
 * Services' tick is due, nor with a task switch, a software interrupt or
 * a preemption waiting, nor with `clock` (each exit sets the time base
 * then). Kernel calls only while the blue task runs (the others' stop the
 * run); with the devices to be brought up to date, kernel calls only
 * (kcall_in_place() does that first).
 */
static void in_place(struct machine *m, bool on)
{
	struct ppc_cpu *cpu = &m->cpu;
	const struct mp_object *task = m->mp_kernel ? mp_lookup(&m->mp, m->mp.current, MP_TASK) : NULL;
	m->in_place_on = on;
	cpu->sc_until = cpu->kcall_until = 0;
	if (!on || m->clock_mips || m->mp.swi || m->mp.yield || m->preempt)
		return;
	uint64_t until = m->dev_dirty ? UINT64_MAX : m->dev_next_tb;
	if (m->mp_kernel && m->mp.next_tb < until)
		until = m->mp.next_tb;
	if (task && !m->dev_dirty && !(blue_running(m) && !m->system && hw_hooked(m, 1, VEC_SYSTEM_CALL))) {
		cpu->sc_until = until;
		cpu->sc_blue = blue_running(m) ? NK2_FLAG_BLUE : 0;
		cpu->sc_word = task->task.label;
	}
	/* Native code and the 68k emulator share the same throttle budget. */
	if (blue_running(m)) {
		cpu->kcall_until = until;
		cpu->kcall = kcall_in_place;
	}
}

/*
 * Builds the machine (m holds only the ROM, the RAM size and the host-side
 * state of a restart) and leaves the 68k emulator about to start at the ROM's
 * entry.
 */
static int start_machine(struct machine *m, const struct nk_boot_options *opt)
{
	char err[256];

	m->logical_pages = m->ram_size >> MEM_PAGE_SHIFT;
	m->hw_log = getenv("BLUE_LOG_HW") != NULL;
	m->physmap.log = m->hw_log;
	if (nk_config_parse(m->rom, &m->ci, err, sizeof err)) {
		fprintf(stderr, "%s\n", err);
		return -1;
	}
	if (setup_machine(m, opt))
		return -1;
	init_priv(m);
	{
		uint32_t irp = m->ci.la_info_record & ~(MEM_PAGE_SIZE - 1);     /* see kdp_pull() */
		mem_map(&m->mem, irp, MEM_PAGE_SIZE, m->mem.pageflags[irp >> MEM_PAGE_SHIFT] & ~MEM_W);
	}
	if (m->realtime || m->clock_mips)
		m->cpu.tb_step = 0;     /* the host clock or the instruction count sets the timebase between chunks */
	/* the emulator dispatches 68k opcode X through dispatch_table + 8 * X; see also recompiled_trap_entry() */
	m->cpu.mmio = getenv("BLUE_DEVICE_EXITS") ? NULL : device_hook;       /* (for comparisons: each access exits) */
	m->cpu.mmio_ctx = m;
	uint32_t entry = recompiled_trap_entry(m);
	m->recompiled_traps = entry;
	if (entry) {
		m->cpu.hook_match_pc = entry;
		m->cpu.hook_match_reg = 24;
	}
	watch_trap(m, TRAP_SYNCH_IDLE_TIME);
	return 0;
}

/* Frees what start_machine() set up (not the window, sound output or WAV file). */
/* A PDF the virtual printer has made, for the host's print dialog on the window (the window's thread shows it) */
static bool printer_show(void *display, const char *pdf, const char *title)
{
	return display_print(display, pdf, title);
}

/* What the virtual printer couldn't make into a PDF, in an alert on the window */
static void printer_notify(void *display, const char *text)
{
	display_notice(display, text);
}

static void stop_machine(struct machine *m)
{
	while (m->alternate_vectors) {
		struct vector_context *v = m->alternate_vectors;
		m->alternate_vectors = v->next;
		free(v);
	}
	for (unsigned k = 0; k < m->disks; k++)
		disk_close(&m->disk[k]);
	if (m->has_floppy)
		disk_close(&m->floppy);
	rave_free(&m->rave);
	opengl_free(&m->opengl);
	printer_detach(&m->printer);
	imagewriter_reset(&m->imagewriter);
	net_free(&m->net);
	if (m->modem_on)
		modemnet_free(&m->modemnet);
	serial_free(&m->serial);
	ohci_free(&m->ohci);
	jit_free(m->cpu.jit);
	mem_free(&m->mem);
}

#define C_WAIT_NS (4u * 1000000000u)    /* how long after a start C is looked for: as the chime comes, not as a Finder window opens */

/*
 * The drives' images, in drive order (NULL: none): all of them, and the CDs
 * alone, as `src` has them now (a CD-ROM drive's disc is the one in it).
 */
static void drive_paths(const struct machine *src, const struct nk_boot_options *opt, const char *all[NK_MAX_DISKS],
			const char *cds[NK_MAX_DISKS])
{
	for (unsigned k = 0; k < NK_MAX_DISKS; k++)
		all[k] = cds[k] = NULL;
	for (unsigned k = 0; k < opt->disks && k < NK_MAX_DISKS; k++) {
		if (!src->disk[k].removable)
			all[k] = opt->disk[k];
		else if (src->disk[k].media && src->disk[k].media_path[0])
			all[k] = cds[k] = src->disk[k].media_path;
	}
}

/*
 * Whether C is held: on the window's keyboard (even if it was down before the
 * window had it), or on the ADB keyboard (an input script's, or the guest has
 * been sent it). A scripted run has the script's only.
 */
static bool c_held(struct machine *m)
{
	return adb_key_held(&m->cuda.adb, ADB_KEY_C) || (!m->scripted && display_key_held(m->display, ADB_KEY_C));
}

#define C_NO_CD "no CD in the Mac's CD-ROM drives has a System Folder with a Mac OS ROM file"
#define C_ROM_FILE "this Mac starts from a ROM file you chose (--rom, or Mac & Startup in the launcher), not from a disk"

/* C was held and couldn't start the Mac up from a CD: said in the terminal, and in the window (it may be all the user sees) */
static void c_failed(struct machine *m, const char *why)
{
	printf("rom: C is held, but %s: starting up as usual\n", why);
	if (m->display && !m->scripted) {
		char text[400];
		snprintf(text, sizeof text, "You held C to start up from a CD, but %s, so the Mac started up as usual.", why);
		display_notice(m->display, text);
	}
}

/*
 * C held would start Mac OS up from a CD: 1 if that's another drive (or
 * partition) than the one the ROM file came from, 0 if it's the same, -1 if no
 * CD has a System Folder with a Mac OS ROM file.
 */
static int c_would_change(const struct machine *m, const struct nk_boot_options *opt)
{
	static struct rom probe;
	const char *paths[NK_MAX_DISKS], *cds[NK_MAX_DISKS];
	struct startup start;
	char note[HFSREAD_PATH_MAX + 512];
	drive_paths(m, opt, paths, cds);
	if (startup_rom(cds, opt->disks, NULL, 0, &probe, &start, note, sizeof note))
		return -1;
	rom_free(&probe);
	return start.drive != opt->rom_disk || start.part != opt->rom_part;
}

/*
 * What a restart starts up from, with its own ROM file (not with --rom):
 *
 *   - with C held, the first CD with a System Folder, as a Mac's firmware does;
 *   - else, if the last start was by C, where a start would take it (the disk
 *     Open Firmware's boot-device names, else the first drive with one);
 *   - else the disk boot-device names (the Startup Disk control panel's choice:
 *     see startup.h), if that's another one and it's there;
 *   - otherwise, where it did.
 */
static void restart_from(struct machine *m, struct nk_boot_options *opt, const struct machine *old, bool hold_c)
{
	static struct rom roms[2];
	static int current = -1;        /* (which of them is m->rom: its own ROM file came from main.c) */
	unsigned drive = 0, entry = 0;
	const bool named = startup_choice(old->rtas.nvram, RTAS_NVRAM_SIZE, &drive, &entry);
	if (hold_c && !opt->rom_from_disk)
		c_failed(m, C_ROM_FILE);
	if (!opt->rom_from_disk || (!hold_c && !opt->rom_cd && !named))
		return;
	const char *paths[NK_MAX_DISKS], *cds[NK_MAX_DISKS];
	drive_paths(old, opt, paths, cds);
	struct rom *rom = &roms[current == 0];
	struct startup start;
	char note[HFSREAD_PATH_MAX + 512], version[64];
	int found = 1;
	bool by_c = false;
	if (hold_c) {
		found = startup_rom(cds, opt->disks, NULL, 0, rom, &start, note, sizeof note);
		by_c = !found;
		if (found)
			c_failed(m, C_NO_CD);
	}
	if (!by_c) {
		if (!opt->rom_cd && !named)
			return;
		if (!opt->rom_cd) {
			const struct disk *now = &old->disk[opt->rom_disk];
			if (drive == opt->rom_disk && opt->rom_part < now->partitions &&
			    now->part[opt->rom_part].map_entry == entry)
				return;
		}
		found = startup_rom(paths, opt->disks, old->rtas.nvram, RTAS_NVRAM_SIZE, rom, &start, note, sizeof note);
	}
	const bool take = by_c || (!found && (start.chosen || opt->rom_cd));
	if (!found && !take)
		rom_free(rom);
	if (!take) {
		printf("rom: %s: starting up from where it did\n", note[0] ? note : "boot-device");
		return;
	}
	if (start.drive == opt->rom_disk && start.part == opt->rom_part) {
		rom_free(rom);          /* (the same disk: a start without C would take it too) */
		if (!by_c)
			opt->rom_cd = false;
		return;
	}
	const char *because = by_c ? ", the first CD with one, as C held starts up" :
			      opt->rom_cd ? ", as a start without C does" : ", which boot-device names";
	if (rom_file_version(rom, version, sizeof version))
		printf("rom: %s (Mac OS ROM %s, %zu bytes)%s\n", start.from, version, rom->file_size, because);
	else
		printf("rom: %s (Toolbox release 0x%04X, %zu bytes)%s\n", start.from, rom_release(rom), rom->file_size,
		       because);
	if (current >= 0)
		rom_free(&roms[current]);
	current = current == 0;
	m->rom = rom;
	opt->rom_disk = start.drive;
	opt->rom_part = start.part;
	opt->rom_chosen = by_c || start.chosen;
	opt->rom_cd = by_c;
}

/*
 * The guest asked to restart (RTAS system-reboot, or Cuda's reset): start
 * over from the ROM with memory and devices reset, as a real Mac does,
 * keeping what survives a restart there (NVRAM) and what the host side
 * counts across it: guest time, the instruction count (which input scripts
 * and --max go by), statistics, and the window and sound output.
 */
static int restart_machine(struct machine *m, struct nk_boot_options *opt)
{
	static struct machine old;
	struct usb_device *usb[OHCI_MAX_PORTS]; /* (USB devices stay plugged in) */

	for (unsigned k = 0; k < OHCI_MAX_PORTS; k++)
		usb[k] = ohci_disconnect(&m->ohci, k);
	printer_detach(&m->printer);    /* (its jobs and converters go on; the next machine puts it on the network again) */
	old = *m;
	serial_init(&m->serial);        /* (the host's serial device stays open: it's `old`'s, then the next machine's) */
	stop_machine(m);
	memset(m, 0, sizeof *m);
	m->rom = old.rom;
	m->ram_size = old.ram_size;
	m->audio = old.audio;
	m->mic = old.mic;
	m->mic_file = old.mic_file;
	m->wav = old.wav;
	m->wav_frames = old.wav_frames;
	m->wav_rate = old.wav_rate;
	m->in_wav = old.in_wav;
	m->in_wav_frames = old.in_wav_frames;
	m->in_wav_rate = old.in_wav_rate;
	m->perf_on = old.perf_on;
	m->perf = old.perf;
	m->clock_mips = old.clock_mips;
	m->clock_tb = old.clock_tb;
	m->clock_icount = old.clock_icount;
	m->perf_ns = old.perf_ns;
	m->perf_cycles = old.perf_cycles;
	m->perf_insns = old.perf_insns;
	m->perf_icount = old.perf_icount;
	m->perf_idle_ns = old.perf_idle_ns;
	m->want_w = old.want_w;
	m->want_h = old.want_h;
	m->want_ns = old.want_ns;
	m->follow_w = old.follow_w;
	m->follow_h = old.follow_h;
	if (!m->want_w && m->follow_w) {        /* (a size waiting is the window's latest) */
		m->want_w = m->follow_w;        /* (the screen starts over: the window's size, once the helper runs) */
		m->want_h = m->follow_h;
		m->want_ns = 0;
	}
	m->display = old.display;
	m->window_follows = old.window_follows;
	seamless_free(&old.seamless);
	m->seamless_wanted = old.seamless_wanted;
	m->host_focused = old.host_focused;
	seamless_sync(m);
	m->gpu = old.gpu;
	m->quit = old.quit;
	m->quit_why = old.quit_why;
	m->mouse_captured = old.mouse_captured;
	m->mouse_released = old.mouse_released;
	m->clip = old.clip;             /* (the host's side: start_machine() starts Mac OS's again) */
	m->wheel.enabled = old.wheel.enabled;
	m->helper.seamless_enabled = old.helper.seamless_enabled;
	m->right_click_off = old.right_click_off;
	m->scripted = old.scripted;
	m->pad = old.pad;               /* (the pads stay; what they held went with the keyboard and mouse) */
	pad_forget(&m->pad);
	m->pads_off = old.pads_off;
	memcpy(m->pad_window, old.pad_window, sizeof m->pad_window);
	memcpy(m->pad_guid, old.pad_guid, sizeof m->pad_guid);
	m->settings = old.settings;
	memcpy(m->settings_path, old.settings_path, sizeof m->settings_path);
	m->tools_offer = old.tools_offer;
	m->conf = old.conf;             /* (it points at `running`, which is in this machine as it was in the last) */
	m->conf_own = old.conf_own;
	m->running = old.running;
	m->apply_on_off = old.apply_on_off;
	if (old.prompting && old.prompt_news)   /* (the installer's news stays: Mac OS restarting is in it) */
		m->prompting = m->prompt_news = true;
	else if (old.prompting)
		display_prompt(m->display, NULL, NULL, NULL);
	m->realtime = old.realtime;
	m->idle_sleep = old.idle_sleep;
	m->start_ns = old.start_ns;
	m->next_frame_ns = old.next_frame_ns;
	m->idle_calls = old.idle_calls;
	m->idle_ns = old.idle_ns;
	m->transfer_waits = old.transfer_waits;
	m->transfer_wait_tb = old.transfer_wait_tb;
	m->dev_accesses = old.dev_accesses;
	m->dev_inline = old.dev_inline;
	m->net_poll_ns = old.net_poll_ns;
	m->usbhost = old.usbhost;
	memcpy(m->usbhost_why, old.usbhost_why, sizeof m->usbhost_why);
	m->usb_helper = old.usb_helper;
	memcpy(m->usb_waiting, old.usb_waiting, sizeof m->usb_waiting);
	m->usb_waiting_count = old.usb_waiting_count;
	memcpy(m->usb_listed, old.usb_listed, sizeof m->usb_listed);
	m->usb_listed_count = old.usb_listed_count;
	memcpy(m->usb_lost, old.usb_lost, sizeof m->usb_lost);
	m->modem_on = old.modem_on;
	m->printer = old.printer;
	m->serial_on = old.serial_on;
	m->serial = old.serial;
	memcpy(m->serial_spec, old.serial_spec, sizeof m->serial_spec);
	m->serial_poll_ns = old.serial_poll_ns;
	m->phonebook = old.phonebook;
	/* (discs stay in their drives) */
	snprintf(m->floppy_path, sizeof m->floppy_path, "%s", old.floppy.media ? old.floppy.media_path : "");
	memcpy(m->floppy_queue, old.floppy_queue, sizeof m->floppy_queue);
	m->floppy_queued = old.floppy_queued;
	m->cd_swap = old.cd_swap;
	m->share_swap = old.share_swap;
	for (unsigned k = 0; k < NK_MAX_DISKS; k++)
		snprintf(m->cd_path[k], sizeof m->cd_path[k], "%s", !old.disk[k].removable ? old.cd_path[k] :
			 old.disk[k].media ? old.disk[k].media_path : "");
	memcpy(m->exceptions, old.exceptions, sizeof m->exceptions);
	m->kept_nvram = old.rtas.nvram;
	const bool hold_c = c_held(&old);
	restart_from(m, opt, &old, hold_c);
	if (!opt->old_world) {
		/* A new installation or a swapped CD can change the System
		 * Folder even when the same external ROM is still selected. */
		struct nk_boot_options current = *opt;
		const char *cds[NK_MAX_DISKS];
		drive_paths(&old, opt, current.disk, cds);
		struct startup selected = { .drive = opt->rom_disk, .part = opt->rom_part };
		char why[256];
		if (oldworld_required(&current, opt->rom_chosen ? &selected : NULL, why, sizeof why)) {
			fprintf(stderr, "%s\n", why);
			return -1;
		}
	}
	if (start_machine(m, opt))
		return -1;
	/* A restart can switch startup systems. Never carry a host device
	 * or a pending connection from 8.1 into System 7. */
	if (!m->usb_allowed && old.usb_allowed) {
		for (unsigned k = 0; k < OHCI_PORTS; k++) {
			if (usb_host_info(usb[k])) {
				usb[k]->ops->destroy(usb[k]);
				usb[k] = NULL;
			}
		}
		usbremote_stop(m->usb_helper);
		m->usb_helper = NULL;
		usbhost_stop(m->usbhost);
		m->usbhost = NULL;
		m->usb_waiting_count = m->usb_listed_count = 0;
		memset(m->usb_lost, 0, sizeof m->usb_lost);
	}
	if (m->conf && old.early.version != m->early.version) {
		m->conf->running_version = m->early.version;
		m->conf->check_due = true;
	}
	m->boot_ns = host_ns();
	m->boot_keys_seen = hold_c;     /* (C held as it restarted was dealt with there: only one pressed after is looked for) */
	for (unsigned k = 0; k < OHCI_MAX_PORTS; k++)
		if (usb[k])
			ohci_connect(&m->ohci, k, usb[k]);
	m->usbmouse = usb[OHCI_MOUSE_PORT];
	m->install.check.apple_kept = old.install.check.apple_kept;
	tools_startup(m, opt);
	m->cpu.icount = old.cpu.icount;
	m->cpu.tb = old.cpu.tb;
	if (m->realtime)        /* (the guest reads the clock again: the lead guest time had is moot) */
		m->cpu.tb = ns_to_tb(host_ns() - m->start_ns);
	return 0;
}

/*
 * The 3D engine draws with the GPU in real time, if the host has hardware
 * OpenGL; runs in instruction time draw in software, so that they are the
 * same on every host. BLUE_GPU=1 has the GPU draw in any run (and takes
 * software OpenGL too); BLUE_GPU=0 or --no-gpu, never.
 */
static struct gpu *open_gpu(const struct nk_boot_options *opt)
{
	const char *env = getenv("BLUE_GPU");
	bool forced = env && strcmp(env, "1") == 0;
	if (opt->no_gpu || (env && strcmp(env, "0") == 0) || (!forced && !opt->realtime))
		return NULL;
	return gpu_open(forced);
}

/* Keep the timebase in real time and discard accumulated credit after
 * an idle period or menu pause. Batch small sleeps at high clock rates. */
static void pace_cpu(struct machine *m, uint64_t instructions)
{
	uint64_t now = host_ns();
	if (now > m->throttle_due + 1000000)
		m->throttle_due = now;
	m->throttle_due += throttle_ns(m->throttle_mhz, instructions, &m->throttle_fraction);
	if (m->throttle_due > now + 100000) {
		struct timespec delay = { 0, (long)(m->throttle_due - now) };
		nanosleep(&delay, NULL);
	}
}

int nk_boot(const struct rom *rom, const struct nk_boot_options *options)
{
	static struct machine m;
	static struct usbremote *kept_usb_helper;       /* (the one a run that's applying settings leaves for the next) */
	static struct serial kept_serial;               /* (so is the host's serial device: open, so that a pty keeps its name) */
	static char kept_serial_spec[SERIAL_PATH];
	static bool have_kept_serial;
	struct nk_boot_options run = *options, *opt = &run;    /* (a restart may change where the ROM file comes from) */
	char why_floppy[256];
	if (!oldworld_floppy(opt, opt->share != NULL, why_floppy, sizeof why_floppy)) {
		fprintf(stderr, "%s\n", why_floppy);
		return 1;
	}

	memset(&m, 0, sizeof m);
	printer_init(&m.printer);
	serial_init(&m.serial);
	if (have_kept_serial) {
		m.serial = kept_serial;
		memcpy(m.serial_spec, kept_serial_spec, sizeof m.serial_spec);
		have_kept_serial = false;
	}
	m.rom = rom;
	m.ram_size = opt->ram_size;
	m.realtime = opt->realtime;
	/* the floppy images, checked now: the first goes in at startup, the others as Mac OS ejects it */
	for (unsigned k = 0; k < opt->floppies && k < NK_MAX_FLOPPIES; k++) {
		char why[400];
		if (floppy_check(opt->floppy[k], why, sizeof why)) {
			fprintf(stderr, "%s: %s\n", opt->floppy[k], why);
			return 1;
		}
		if (k)
			m.floppy_queue[m.floppy_queued++] = opt->floppy[k];
	}
	if (opt->floppies)
		snprintf(m.floppy_path, sizeof m.floppy_path, "%s", opt->floppy[0]);
	struct script script = { 0 };
	if (opt->input_script && script_load(&script, opt->input_script))
		return 1;
	m.scripted = opt->input_script != NULL;
	pad_init(&m.pad, &(struct pad_output){ &m, pad_key, pad_click, pad_motion });
	/* the settings file: a window's in real time (without a script), unless told which (settings.h) */
	m.settings = malloc(sizeof *m.settings);
	if (!m.settings)
		return 1;
	settings_init(m.settings);
	settings_run_path(opt->settings, opt->window, opt->realtime, opt->input_script != NULL, m.settings_path,
			  sizeof m.settings_path);
	if (m.settings_path[0]) {
		char err[1200];
		if (settings_load(m.settings, m.settings_path, err, sizeof err)) {
			printf("settings: %s: Blue's own instead, and the file left as it is\n", err);
			m.settings_path[0] = '\0';
		} else if (err[0]) {
			printf("settings: %s\n", err);
		}
	}
	/* (the host's microphone only in real time: instruction-time runs record silence, or a file) */
	if (!(m.mic = calloc(1, sizeof *m.mic)))
		return 1;
	mic_init(m.mic, opt->realtime ? &host_mic : NULL);
	m.mic->off = opt->no_mic || m.settings->mic_off;
	m.right_click_off = opt->no_right_click || m.settings->right_click_off;
	if (opt->mic_file && mic_play(&m, opt->mic_file, true))
		return 1;
	/*
	 * CD-ROM drives' discs can be swapped (Mac OS ejects them) where someone
	 * can swap them: in a window or real time, with an empty drive, or when
	 * the input script does. Otherwise they stay fixed, as they were: Mac OS
	 * treats ejectable drives differently all along, so instruction-time runs
	 * that don't swap discs stay the same instruction for instruction.
	 */
	m.cd_swap = opt->window || opt->realtime;
	for (unsigned k = 0; k < opt->disks; k++) {
		m.cd_swap |= opt->cdrom[k] && !opt->disk[k];
		snprintf(m.cd_path[k], sizeof m.cd_path[k], "%s", opt->disk[k] ? opt->disk[k] : "");
	}
	for (size_t k = 0; k < script.count; k++)
		m.cd_swap |= strcmp(script.ev[k].cmd, "cdrom") == 0;
	/*
	 * So does the shared folder's (Mac OS puts the volume away, it's written
	 * back and offered again), for the same reason only where it can: in a
	 * window or real time, or when the input script has Mac OS put it away.
	 */
	m.share_swap = opt->share && (opt->window || opt->realtime);
	for (size_t k = 0; k < script.count; k++)
		m.share_swap |= opt->share && strcmp(script.ev[k].cmd, "share") == 0;
	/* The internal modem, where someone can use it, or where asked for (see modem_setup()) */
	m.modem_on = opt->window || opt->realtime || opt->modem_listen || opt->modem_phonebook;
	for (size_t k = 0; k < script.count; k++)
		m.modem_on |= strcmp(script.ev[k].cmd, "modem") == 0;
	m.modem_on &= !opt->no_modem;
	/* The serial port, where a device is chosen for it, in real time (the host's side is real) */
	m.serial_on = opt->serial && (opt->window || opt->realtime);
	if (opt->serial && !m.serial_on)
		printf("serial: --serial is for real time (the window, or --headless --realtime): the Mac has no serial port\n");
	if (m.serial_on && opt->no_printer && !strcasecmp(opt->serial, SERIAL_IMAGEWRITER)) {
		printf("serial: --no-printer disables the virtual ImageWriter\n");
		m.serial_on = false;
	}
	if (!m.serial_on)
		serial_free(&m.serial);         /* (one a run left open that this one doesn't want) */
	if (m.modem_on && opt->modem_phonebook && modem_load_phonebook(&m.phonebook, opt->modem_phonebook))
		return 1;
	if (opt->modem_listen && !opt->realtime && !opt->no_modem)
		printf("modem: --modem-listen is for real time (the window, or --headless --realtime): no calls come in\n");
	/* (getting ready in the background; with no window system, once the window has the screen: see gpu.h) */
	bool gpu_late = opt->window && gpu_after_window();
	m.gpu = gpu_late || opt->old_world ? NULL : open_gpu(opt);
	if (start_machine(&m, opt))
		return 1;
	if (m.usb_allowed)
		m.usb_helper = kept_usb_helper;
	else
		usbremote_stop(kept_usb_helper);
	kept_usb_helper = NULL;
	/* Old World startup identifies which System is actually booting. */
	if (opt->old_world && !gpu_late && oldworld_rave(true, m.early.version))
		m.rave.gpu = m.gpu = open_gpu(opt);
	bool trap_log_armed = false;

	printf("boot: emulator entry 0x%08X, emulator data 0x%08X, dispatch table 0x%08X, %u MB RAM\n",
	       m.cpu.pc, m.cpu.gpr[3], m.cpu.gpr[4], m.ram_size >> 20);

	bool script_usbmouse = false;
	for (size_t k = 0; k < script.count; k++) {     /* (a script's clipboard stands in for the host's) */
		m.clip.enabled |= strcmp(script.ev[k].cmd, "clipboard") == 0 ||
				  strcmp(script.ev[k].cmd, "print-clipboard") == 0;
		m.wheel.enabled |= strcmp(script.ev[k].cmd, "wheel") == 0;
		script_usbmouse |= strcmp(script.ev[k].cmd, "usbbutton") == 0 ||
				   strcmp(script.ev[k].cmd, "usbmotion") == 0 ||
				   strcmp(script.ev[k].cmd, "usbwheel") == 0;
	}
	m.wheel.enabled |= opt->window && opt->realtime && !m.scripted;
	m.helper.seamless_enabled = opt->seamless || (opt->window && opt->realtime && !m.scripted);
	if (!opt->window && opt->seamless)
		m.helper.seamless = true;

	usb_startup(&m, opt);           /* (before the Mac's clock starts: the password for a device may take a while) */
	if ((opt->window && opt->realtime && !m.scripted && !opt->old_world) || script_usbmouse || getenv("BLUE_USB_MOUSE")) {
		m.usbmouse = usbmouse_open();
		if (m.usbmouse && !ohci_connect(&m.ohci, OHCI_MOUSE_PORT, m.usbmouse)) {
			m.usbmouse->ops->destroy(m.usbmouse);
			m.usbmouse = NULL;
		}
	}
	m.start_ns = host_ns();
	m.idle_sleep = opt->realtime && !opt->no_idle;
	if (opt->realtime && !opt->no_fast_start)
		fast_start_begin(&m);
	if (opt->window) {
		m.display = display_open("Blue", video_width(&m.video), video_height(&m.video), opt->integer_scale,
					 opt->scale);
		if (!m.display) {       /* (not on without it: that would be real time with nothing to see) */
			fprintf(stderr, "boot: no window can be opened (%s): run with --headless to start Mac OS "
				"without one\n", display_failure());
			return 1;
		}
		jit_claim_faults();     /* (SDL's KMS/DRM took SIGSEGV for itself: see jit.h) */
		if (gpu_late && oldworld_rave(opt->old_world, m.early.version)) {
			m.rave.gpu = m.gpu = open_gpu(opt);
			if (!opt->old_world)
				m.opengl.gpu = m.gpu;
		}
		/* (the launcher's window had Command-Q and -H for Blue, as it has no Mac OS: here they're Mac OS's) */
		display_shortcuts(m.display, false);
		display_swap_option_command(m.display, opt->swap_option_command);
		display_iso_keyboard(m.display, keyboard_is_iso(opt->keyboard));
		m.host_focused = true;
		m.seamless_wanted = opt->seamless;
		seamless_sync(&m);
		if (!opt->no_status_bar)
			display_status_bar(m.display, true);
		if (opt->realtime && !opt->no_sound)
			m.audio = audio_open();         /* (in instruction time, sound would be too fast or slow) */
		if (opt->realtime && !m.scripted) {
			char *text = display_clipboard(m.display);
			m.clip.enabled = true;
			clip_host_text(&m.clip, text);
			free(text);
		}
		/* (what the Mac prints goes to the host's print dialog, in a window the user's at; scripted runs don't stop for one) */
		m.printer.open_pdf = !m.scripted;
		if (!m.scripted) {
			m.printer.show = printer_show;
			m.printer.show_ctx = m.display;
			m.printer.dialog = printdialog_available();
			m.printer.notify = printer_notify;
			m.printer.notify_ctx = m.display;
		}
	} else {
		m.printer.open_pdf = false;     /* (a run with no window opens nothing on the host) */
	}
	m.boot_ns = host_ns();                  /* (C is looked for from when the window's there to see it) */
	if (m.display && opt->realtime && !m.scripted)
		settings_start(&m, options);  /* exclude the temporary floppy startup drive */
	m.tools_offer = opt->window;
	for (size_t k = 0; k < script.count; k++)
		m.tools_offer |= strcmp(script.ev[k].cmd, "tools") == 0;
	tools_startup(&m, opt);

	struct ppc_cpu *cpu = &m.cpu;
	const char *why = NULL;
	unsigned io_pages = 0;
	unsigned long kcalls[16] = { 0 };
	unsigned long dev_stops = 0;
	unsigned long traps_logged = 0;
	bool sync = true;               /* at a device sync point (see below) */

	/*
	 * Devices, interrupts and input are serviced at fixed instruction counts
	 * (every SYNC_INSNS) and at real exits to the kernel, never at exits made
	 * only for debugging (trap logging, trace start, write watches), so those
	 * don't change what the guest does.
	 */
	while (!why) {
		if (m.preempt && blue_running(&m) && blue_interruptible(&m)) {
			m.preempt = false;
			if (!m.system && (why = raise_exception(&m, EC_NO_EXCEPTION, cpu->pc)))
				break;
		}
		if (sync && (opt->realtime || m.display)) {
			uint64_t now = host_ns();
			if (m.fast_start)
				fast_start_step(&m, now);
			uint64_t tb = ns_to_tb(now - m.start_ns) + m.lead_tb;
			if (opt->realtime && tb > cpu->tb)
				cpu->tb = tb;
			if (opt->realtime)
				mic_sync(&m, now);
			if (m.display && now >= m.next_frame_ns) {
				display_frame(&m, now);
				m.next_frame_ns = now + 1000000000u / 60;
				if (m.quit) {
					why = m.quit_why;
					break;
				}
				/*
				 * C, as a Mac's firmware looks for it as the Mac starts: held down (or pressed) in
				 * the first seconds after a start or restart. One held at a restart is taken there.
				 */
				if (!m.restart && !m.boot_keys_seen && !m.scripted && opt->realtime &&
				    now - m.boot_ns < C_WAIT_NS && display_key_held(m.display, ADB_KEY_C)) {
					m.boot_keys_seen = true;
					int c = opt->rom_from_disk ? c_would_change(&m, opt) : -2;
					if (c > 0) {
						m.restart = true;
						m.restart_why = "C held as the Mac starts, to start up from a CD";
					} else if (c == -2) {
						c_failed(&m, C_ROM_FILE);
					} else if (c < 0) {
						c_failed(&m, C_NO_CD);
					}
				}
				if (m.restart) {
					printf("restart: %s at instruction %llu\n", m.restart_why ? m.restart_why : "from the menu",
					       (unsigned long long)cpu->icount);
					if (restart_machine(&m, opt))
						return 1;
					if (opt->realtime && !opt->no_fast_start)
						fast_start_begin(&m);
					trap_log_armed = false;
					sync = true;
					continue;
				}
			}
		}
		if (opt->trap_log && !trap_log_armed && cpu->icount >= opt->trap_log_from) {
			/* the emulator dispatches 68k opcode X through dispatch_table + 8 * X */
			cpu_set_trap_break(&m);
			trap_log_armed = true;
		}
		if (sync) {
			script_run(&m, &script);
			pads_sync(&m);
			wheel_sync(&m);
			if (m.throttle_mhz && !m.os_up && finder_current(&m))
				m.os_up = true;
			if (m.install.phase == INSTALL_WAIT_FINDER && finder_current(&m))
				install_finder(&m.install, cpu->tb);    /* (at idle calls it may well be another's turn) */
			follow_window(&m);
			cuda_poll(&m.cuda, cpu->tb / (TIMEBASE_HZ / 1000));
			m.dev_dirty = true;
			if (m.net.backend || (m.imagewriter_on && m.printer.count)) {
				uint64_t now = host_ns();
				if (now - m.net_poll_ns >= NET_POLL_NS) {
					m.net_poll_ns = now;
					if (m.net.backend)
						net_poll(&m.net, 0);
					printer_poll(&m.printer);
				}
			}
			usb_poll(&m);
			if (m.net.kick) {       /* (frames came, here or while idle) */
				m.net.kick = false;
				macio_pulse(&m.macio, IRQ_DMA_ENET_RX);
			}
			if (m.modem_on && modemnet_active(&m.modemnet)) {
				uint64_t now = host_ns();
				if (now - m.modem_poll_ns >= NET_POLL_NS) {
					m.modem_poll_ns = now;
					update_device_time(&m);
					modemnet_poll(&m.modemnet);
				}
			}
			if (m.serial_on && (serial_is_open(&m.serial) || m.serial.lost)) {
				uint64_t now = host_ns();
				if (now - m.serial_poll_ns >= NET_POLL_NS) {
					m.serial_poll_ns = now;
					update_device_time(&m);
					serial_step(&m);
				}
			}
			if (m.modem_far_len)
				far_end_got(&m);
			if (m.perf_on)
				perf_report(&m);
			if (m.audio_log)
				audio_report(&m);
		}

		uint64_t left = opt->max_insns - cpu->icount;
		if (left == 0) {
			why = "instruction limit reached";
			break;
		}
		if (sync && opt->max_seconds > 0 && host_ns() - m.start_ns >= opt->max_seconds * 1e9) {
			why = "time limit reached";
			break;
		}
		uint64_t next_sync = (cpu->icount / SYNC_INSNS + 1) * SYNC_INSNS;
		uint64_t chunk = next_sync - cpu->icount < left ? next_sync - cpu->icount : left;
		if (opt->trace && !cpu->trace) {
			if (cpu->icount >= opt->trace_from)
				cpu->trace = stderr;
			else if (opt->trace_from - cpu->icount < chunk)
				chunk = opt->trace_from - cpu->icount;
		}
		if (m.clock_mips) {
			uint64_t d = cpu->icount - m.clock_icount, rate = (uint64_t)m.clock_mips * 1000000u;
			cpu->tb = m.clock_tb + d / rate * TIMEBASE_HZ + d % rate * TIMEBASE_HZ / rate;
		}
		if (opt->watch)
			watch_protect(&m, opt->watch, true);
		in_place(&m, !opt->trap_log || trap_log_armed);         /* (trap logging starts at the same exit) */
		m.mmio_until = m.clock_mips ? 0 : cpu->icount + chunk;         /* (see device_hook()) */
		if (opt->trap_log && !trap_log_armed && opt->trap_log_from < m.mmio_until)
			m.mmio_until = opt->trap_log_from;
		/* (a random one in RUN_SAMPLE timed, for the status bar's speed: see status_lights()) */
		m.run_sample = m.run_sample * 1664525u + 1013904223u;
		bool timed = m.display && m.run_sample < UINT32_MAX / RUN_SAMPLE;
		uint64_t run_from = timed ? host_ns() : 0, insns_from = cpu->icount;
		bool pacing = m.throttle_mhz && m.os_up && !m.fast_start && blue_running(&m) && !finder_current(&m);
		enum ppc_exit e = ppc_run(cpu, chunk);
		if (pacing)
			pace_cpu(&m, cpu->icount - insns_from);
		if (timed) {
			m.run_ns += host_ns() - run_from;
			m.run_insns += cpu->icount - insns_from;
		}
		in_place(&m, false);
		m.mmio_until = 0;
		for (unsigned n = 0; n < 2; n++) {
			kcalls[n] += m.kcalls_in_place[n];
			m.kcalls_in_place[n] = 0;
		}
		if (opt->watch)
			watch_protect(&m, opt->watch, false);
		sync = cpu->icount >= next_sync;
		bool info_write = e == PPC_EXIT_DSI && cpu->fault_write &&
				  ((cpu->fault_addr >> MEM_PAGE_SHIFT) == (m.ci.la_info_record >> MEM_PAGE_SHIFT) ||
				   (m.hw_super && (cpu->fault_addr >> MEM_PAGE_SHIFT) == (m.ci.la_kernel_data >> MEM_PAGE_SHIFT)));
		bool quiet_write = e == PPC_EXIT_DSI && cpu->fault_write && !info_write &&
				   (quiet_page(&m, cpu->fault_addr) || quiet_page(&m, cpu->fault_addr + 127));
		bool debug_exit = e == PPC_EXIT_BREAK || (e == PPC_EXIT_BUDGET && !sync) ||
				  ((info_write || quiet_write) && !sync) ||
				  (e == PPC_EXIT_HOOK && !sync && !opt->realtime) ||
				  (e == PPC_EXIT_DSI && opt->watch && cpu->fault_write &&
				   (cpu->fault_addr >> MEM_PAGE_SHIFT) == (opt->watch >> MEM_PAGE_SHIFT));
		if (!debug_exit && e != PPC_EXIT_MMIO && (sync || m.dev_dirty || cpu->tb >= m.dev_next_tb)) {
			update_device_time(&m);
			update_interrupts(&m, false);
			m.dev_dirty = false;
			m.dev_next_tb = device_next_tb(&m);
		}
		bool dev_clean = e == PPC_EXIT_BUDGET;  /* (whether handling the exit leaves devices alone) */

		switch (e) {
		case PPC_EXIT_BUDGET:
			break;
		case PPC_EXIT_MMIO:     /* device_hook() did an access and stopped after it, as below */
			dev_stops++;
			dev_clean = true;
			why = device_stop(&m);
			break;
		case PPC_EXIT_TRAP:
			if ((cpu->exit_insn & TWI_KCALL_MASK) == TWI_KCALL) {
				unsigned n = cpu->exit_insn & 0xFFFF;
				kcalls[n < 16 ? n : 15]++;
				dev_clean = n == 0 || n == 1 || n == 3; /* ReturnFromException, RunAlternateContext, VMDispatch */
				why = kernel_call(&m, n);
				if (why && !m.rtas.reboot)
					printf("kernel call %u (%s) at pc 0x%08X, r3=0x%08X r4=0x%08X r5=0x%08X\n",
					       n, nk_kcall_name(n), cpu->pc, cpu->gpr[3], cpu->gpr[4], cpu->gpr[5]);
			} else {
				why = exception(&m, EC_TRAP_INSTR, cpu->pc);
			}
			break;
		case PPC_EXIT_SC:
			if (m.mp_kernel) {      /* NanoKernel 2's way to Multiprocessing Services */
				dev_clean = cpu->gpr[0] >= 0xFFFFFFFEu;         /* (the quick calls touch nothing) */
				why = system_call(&m);
			} else {
				why = exception(&m, EC_SYSTEM_CALL, cpu->pc + 4);
			}
			break;
		case PPC_EXIT_HOSTCALL:
			why = host_call(&m, cpu->exit_insn & 0x03FFFFFFu);
			if (opt->realtime && (m.frame_due || m.transfer_due))
				sync = true;    /* catch up with the host clock now (the guest waits for a frame's or transfer's time) */
			break;
		case PPC_EXIT_HOOK:
			if (m.watched_trap == TRAP_SYNCH_IDLE_TIME) {
				m.synch_idle_seen = true;
				if (!tools_idle(&m, true))
					blue_naps(&m, UINT64_MAX, true);
			} else if ((uint16_t)cpu->gpr[8] == TRAP_IDLE_9_SELECTOR) {     /* (the emulator's d0) */
				tools_idle(&m, true);
			}
			if (opt->realtime)
				sync = true;    /* catch up with the host clock now */
			break;
		case PPC_EXIT_BREAK: {
			uint32_t off = cpu->pc - cpu->break_lo, at = cpu->gpr[24];
			if (cpu->pc == cpu->break_pc && mem_ok(&m.mem, at, 2, MEM_R) && traps_logged < opt->trap_log) {
				log_trap(&m, mem_r16(&m.mem, at), at + 2);      /* (r24 points at the trap word here) */
				traps_logged++;
			} else if (cpu->pc != cpu->break_pc && off % 8 == 0 && traps_logged < opt->trap_log) {
				log_trap(&m, (uint16_t)(0xA000 + off / 8), at);
				traps_logged++;
			}
			if (traps_logged >= opt->trap_log) {
				cpu->break_lo = cpu->break_hi = 0;
				cpu->break_pc = PPC_NO_HOOK;
			}
			cpu->break_skip = true;
			break;
		}
		case PPC_EXIT_ILLEGAL:
			if (m.hw_super && cpu->pc - hw_page(&m) - HW_STUB < 3 * 0x100)
				why = hw_pass(&m);
			else
				why = exception(&m, EC_INVALID_INSTR, cpu->pc);
			break;
		case PPC_EXIT_ISI:
			if (!blue_running(&m) && cpu->pc == m.mp.task_return) {
				if (m.mp.log)
					printf("mp: task 0x%08X returned 0x%08X\n", m.mp.current, cpu->gpr[3]);
				mp_terminate(&m.mp, m.mp.current, cpu->gpr[3]);
				break;
			}
			why = exception(&m, EC_INST_INVALID_ADDRESS, cpu->pc);
			break;
		case PPC_EXIT_PRIV:
			why = privileged(&m);
			break;
		case PPC_EXIT_DSI:
			if (info_write) {
				uint32_t view = cpu->fault_addr & ~(MEM_PAGE_SIZE - 1);
				uint8_t *flags = &m.mem.pageflags[view >> MEM_PAGE_SHIFT];
				*flags |= MEM_W;
				enum ppc_exit e1 = ppc_interp(cpu, 1);
				*flags &= (uint8_t)~MEM_W;
				kdp_pull_from(&m, view);
				if (e1 != PPC_EXIT_BUDGET) {
					why = "fault storing to the info records";
					break;
				}
				if (!sync && cpu->icount >= next_sync) {        /* the store ended the chunk */
					sync = true;
					update_device_time(&m);
					update_interrupts(&m, false);
				}
				break;
			}
			if (quiet_write && quiet_store(&m)) {
				if (!sync && cpu->icount >= next_sync) {        /* the store ended the chunk */
					sync = true;
					update_device_time(&m);
					update_interrupts(&m, false);
				}
				break;
			}
			if (opt->watch && cpu->fault_write &&
			    (cpu->fault_addr >> MEM_PAGE_SHIFT) == (opt->watch >> MEM_PAGE_SHIFT)) {
				/* step the store (the page is writable again outside ppc_run) */
				uint32_t a = cpu->fault_addr & ~3u, before = 0;
				if (mem_ok(&m.mem, a, 4, MEM_R))
					before = mem_r32(&m.mem, a);
				uint32_t pc = cpu->pc, r24 = cpu->gpr[24];
				ppc_run(cpu, 1);
				printf("watch: insn %llu pc 0x%08X lr 0x%08X (r24 0x%08X) wrote 0x%08X: %08X -> %08X\n",
				       (unsigned long long)cpu->icount, pc, cpu->lr, r24, cpu->fault_addr, before, mem_r32(&m.mem, a));
				if (!sync && cpu->icount >= next_sync) {        /* the store ended the chunk */
					sync = true;
					update_device_time(&m);
					update_interrupts(&m, false);
				}
				break;
			}
			if (mmio_find(&m.bus, cpu->fault_addr)) {
				struct mmio_access a;
				if (!mmio_decode(&m.bus, cpu, &a)) {
					update_device_time(&m);
					why = "unsupported instruction form for a device register";
					break;
				}
				device_access(&m, &a);
				dev_clean = true;
				why = device_stop(&m);
				if (!sync && cpu->icount >= next_sync)  /* the access ended the chunk */
					sync = true;
				break;
			}
			if (opt->io_as_ram && cpu->fault_addr >= 0x80000000u &&
			    !mem_ok(&m.mem, cpu->fault_addr, 1, MEM_R)) {
				uint32_t page = cpu->fault_addr & ~(MEM_PAGE_SIZE - 1);
				printf("i/o: page 0x%08X first %s by pc 0x%08X\n",
				       page, cpu->fault_write ? "written" : "read", cpu->pc);
				memset(mem_ptr(&m.mem, page), 0, MEM_PAGE_SIZE);
				mem_map(&m.mem, page, MEM_PAGE_SIZE, MEM_RW);
				io_pages++;
				break;
			}
			why = exception(&m, (cpu->fault_write && mem_ok(&m.mem, cpu->fault_addr, 1, MEM_R))
					? EC_DATA_WRITE_VIOLATION : EC_DATA_INVALID_ADDRESS, cpu->pc);
			break;
		default:
			why = ppc_exit_name(e);
			break;
		}
		if (m.mp_kernel && !why && !debug_exit && blue_interruptible(&m) && mp_due(&m.mp, cpu->tb))
			mp_tick(&m.mp, cpu->tb, mp_fires(&m.mp, cpu->tb) ? blue_boost(&m) : MP_AS_IS);
		if (m.mp.swi && blue_interruptible(&m))
			post_software_interrupt(&m);
		if (m.mp.yield && !why && blue_interruptible(&m))       /* (Multiprocessing Services: the task to run may change) */
			switch_task(&m, mp_next(&m.mp, blue_boost(&m)));
		if (!dev_clean)
			m.dev_dirty = true;
		if (why && (m.rtas.reboot || m.cuda.reset)) {
			printf("restart: %s at instruction %llu\n", why, (unsigned long long)cpu->icount);
			if (restart_machine(&m, opt))
				return 1;
			if (opt->realtime && !opt->no_fast_start)
				fast_start_begin(&m);
			why = NULL;
			trap_log_armed = false;
			sync = true;
		}
	}

	/* what the menu's Settings chose, to be run again: when it said so, or when Mac OS has shut down as it asked */
	const bool applying = m.conf && opt->apply &&
			      (m.apply || (m.apply_on_off && (m.rtas.power_off || m.cuda.power_off)));
	if (applying)
		*opt->apply = m.conf->file->machine;
	if (blue_running(&m))
		printf("stopped: %s (%s context)\n", why, m.system ? "system" : "native");
	else
		printf("stopped: %s (task 0x%08X)\n", why, m.mp.current);
	printf("insn 0x%08X at pc 0x%08X, last fault address 0x%08X; %u i/o pages touched\n",
	       cpu->exit_insn, cpu->pc, cpu->fault_addr, io_pages);
	printf("exceptions:");
	for (unsigned c = 0; c < 32; c++)
		if (m.exceptions[c])
			printf(" %u=%lu", c, m.exceptions[c]);
	printf("\n");
	if (be32(m.kdp + KDP_NK_INFO + NKI_QUIET_WRITES))
		printf("quiet writes: %u (stores to the ROM, dropped)\n", be32(m.kdp + KDP_NK_INFO + NKI_QUIET_WRITES));
	if (m.priv.keys)
		printf("skeleton key: used %u times, MSR now 0x%08X\n", m.priv.keys, m.priv.msr);
	if (m.physmap.maps || m.hw_calls)
		printf("vector tables: %lu calls to the guest's handlers, %lu passed back; pages mapped elsewhere: %lu, "
		       "%lu bytes written there\n", m.hw_calls, m.hw_passes, m.physmap.maps, m.physmap.written);
	printf("kernel calls:");
	for (unsigned n = 0; n < 16; n++)
		if (kcalls[n])
			printf(" %s=%lu", nk_kcall_name(n), kcalls[n]);
	printf("\ndevice registers: %lu accesses, %lu without leaving the run (%lu of them stopping it after)",
	       m.dev_accesses, m.dev_inline, dev_stops);
	printf("\ncuda packets: %lu, interrupt level %u, pending %08X %08X, via ifr %02X ier %02X",
	       m.cuda.packets, m.ipl, m.pending[0], m.pending[1], m.via.ifr, m.via.ier);
	printf("\nadb: %lu commands, autopoll %s (devices %04X, %u ms), keyboard @%u handler %u, mouse @%u handler %u, "
	       "sound keys @%u handler %u",
	       m.cuda.adb.commands, m.cuda.autopoll ? "on" : "off", m.cuda.autopoll_devices, m.cuda.autopoll_ms,
	       m.cuda.adb.kbd.addr, m.cuda.adb.kbd.handler, m.cuda.adb.mouse.addr, m.cuda.adb.mouse.handler,
	       m.cuda.adb.sound.addr, m.cuda.adb.sound.handler);
	if (m.cuda.wake_taps)
		printf("; %lu Option taps waking Mac OS from its doze for the mouse", m.cuda.wake_taps);
	printf("\nvideo: %lu driver calls, %u opens, %ux%u %u-bit, %lu mode changes, %lu VBLs",
	       m.video.calls, m.video.open_count, video_width(&m.video), video_height(&m.video),
	       video_bpp(&m.video), m.video.mode_changes, m.video.vbls);
	for (unsigned k = 0; k < m.disks; k++) {
		printf("\ndisk %u: %lu driver calls, drive %u, %lu reads (%llu KB), %lu writes (%llu KB), %.1f s waiting "
		       "for them", k, m.disk[k].calls, m.disk[k].part[0].drive_num, m.disk[k].reads,
		       (unsigned long long)(m.disk[k].bytes_read >> 10), m.disk[k].writes,
		       (unsigned long long)(m.disk[k].bytes_written >> 10), (double)m.disk[k].io_ns * 1e-9);
		const struct cdrom *cd = m.disk[k].cd;
		if (cd && cd->audio_calls)
			printf("\ndisk %u: CD audio: %lu calls to play or read, %lu frames played (%.1f s)", k,
			       cd->audio_calls, cd->audio.frames, cd->audio.frames / (double)CD_RATE);
	}
	if (m.has_floppy)
		printf("\nfloppy: %lu driver calls, drive %u, %lu reads (%llu KB), %lu writes (%llu KB), "
		       "%lu ejected by Mac OS; %s", m.floppy.calls, m.floppy.part[0].drive_num, m.floppy.reads,
		       (unsigned long long)(m.floppy.bytes_read >> 10), m.floppy.writes,
		       (unsigned long long)(m.floppy.bytes_written >> 10), m.floppy.ejects,
		       m.floppy.media ? m.floppy.media_path : "empty");
	if (m.helper.launches)
		printf("\nenhancements: %s, %lu launches, %lu mode switches, %lu failed (last error %d)",
		       m.helper.running ? "running" : "quit", m.helper.launches, m.helper.switches, m.helper.failures,
		       m.helper.last_error);
	if (m.helper.launches && m.clip.enabled)
		printf("; clipboard: %lu scrap calls, %lu texts to Mac OS, %lu from it", m.helper.scrap_calls,
		       m.clip.to_mac, m.clip.to_host);
	if (m.wheel.scrolled || m.wheel.pressed)
		printf("\nwheel: %lu lines scrolled, %lu as the arrow keys", m.wheel.scrolled, m.wheel.pressed);
	if (m.rave.calls)
		printf("\n3d engine: %lu calls, %lu contexts, %lu textures, %lu frames, %lu triangles (%lu back-facing)",
		       m.rave.calls, m.rave.contexts, m.rave.textures, m.rave.frames, m.rave.triangles, m.rave.backfacing);
	if (m.rave.gpu_frames)
		printf("; %lu frames drawn with %s", m.rave.gpu_frames, gpu_renderer(m.gpu));
	if (m.opengl.calls)
		printf("\nopengl: %lu calls, %lu contexts, %lu frames", m.opengl.calls, m.opengl.contexts, m.opengl.frames);
	if (m.opengl.gpu_frames)
		printf(" (%lu drawn with %s)", m.opengl.gpu_frames, gpu_renderer(m.gpu));
	if (m.isp.calls)
		printf("\nisp: %lu driver calls, %lu data pushed", m.isp.calls, m.isp.pushes);
	if (m.sound.s7.enabled && (m.sound.frames_played || m.sound.frames_recorded))
		printf("\nsound: Blue Audio, 44100 Hz, %lu frames played, %lu recorded", m.sound.frames_played,
		       m.sound.frames_recorded);
	else if (m.sound.codec_writes) {
		unsigned gl, gr;
		burgundy_gain(&m.sound, &gl, &gr);
		printf("\nsound: %lu codec writes, %u Hz, %lu frames played, %lu recorded, volume %.0f%% %.0f%%",
		       m.sound.codec_writes, burgundy_rate(&m.sound), m.sound.frames_played, m.sound.frames_recorded,
		       gl * 100.0 / 65536, gr * 100.0 / 65536);
	}
	if (m.sound.frames_through)
		printf("\nsound: %lu frames with the CD's audio in them", m.sound.frames_through);
	if (m.mic_file || m.mic->opens)
		printf("\nmic: %lu frames recorded with the microphone's sound in them (%s)", m.sound.frames_heard,
		       m.mic_file ? "a sound file standing in" : "the host's");
	if (m.transfer_waits)
		printf("\nsound: disk transfers waited out while it played: %lu (%.1f s)", m.transfer_waits,
		       (double)m.transfer_wait_tb / TIMEBASE_HZ);
	if (m.audio)
		printf("\naudio: %lu frames dropped, %lu frames of silence added",
		       audio_dropped(m.audio), audio_padded(m.audio));
	for (unsigned n = 0; n < DBDMA_CHANNELS; n++)
		if (m.dbdma.ch[n].commands || m.dbdma.ch[n].status)
			printf("\ndma %u: %lu commands, %lu interrupts, status %04X", n, m.dbdma.ch[n].commands,
			       m.dbdma.ch[n].interrupts, m.dbdma.ch[n].status);
	printf("\n");
	if (m.cpu.jit)
		jit_print_stats(m.cpu.jit, stdout);
	if (m.net.sent || m.net.received)
		printf("net: %lu frames sent, %lu received, %lu dropped\n", m.net.sent, m.net.received, m.net.dropped);
	if (m.modem_on && (m.modem.calls || m.scc.ch[SCC_A].tx_bytes || m.scc.ch[SCC_A].rx_bytes))
		printf("modem: %lu calls; the serial port sent %lu characters and received %lu\n", m.modem.calls,
		       m.scc.ch[SCC_A].tx_bytes, m.scc.ch[SCC_A].rx_bytes);
	if (m.serial_on && (m.serial.sent || m.serial.received || m.serial.dropped))
		printf("serial: %lu characters sent to the device, %lu received%s\n", m.serial.sent, m.serial.received,
		       m.serial.dropped ? " (some sent were dropped: the device was too slow)" : "");
	uint64_t cycles, insns;
	if (m.perf_on && perf_read(&m.perf, &cycles, &insns) && m.cpu.icount)
		printf("perf total: %.3f billion host cycles; %.2f instructions and %.3f cycles per guest instruction\n",
		       cycles * 1e-9, (double)insns / (double)m.cpu.icount, (double)cycles / (double)m.cpu.icount);
	printf("idle: %lu calls, host slept %.1f s of %.1f s", m.idle_calls, m.idle_ns / 1e9,
	       (host_ns() - m.start_ns) / 1e9);
	printf("\nrtas calls:");
	for (unsigned t = 0; t < 16; t++)
		if (m.rtas.calls[t])
			printf(" %s=%lu", rtas_name(t), m.rtas.calls[t]);
	printf("\n");
	if (m.mp_kernel)
		printf("nvram: %lu reads, %lu writes\n", m.nvram.reads, m.nvram.writes);
	ppc_dump(cpu, stdout);
	if (opt->screenshot) {
		if (video_screenshot(&m.video, opt->screenshot))
			fprintf(stderr, "cannot write %s\n", opt->screenshot);
		else
			printf("screen saved to %s\n", opt->screenshot);
	}

	if (opt->nvram && rtas_nvram_save(&m.rtas, opt->nvram))
		fprintf(stderr, "cannot write %s\n", opt->nvram);
	if (opt->dump_ram) {
		FILE *f = fopen(opt->dump_ram, "wb");
		if (!f || fwrite(mem_ptr(&m.mem, 0), 1, m.ram_size, f) != m.ram_size)
			fprintf(stderr, "cannot write %s\n", opt->dump_ram);
		if (f)
			fclose(f);
	}
	if (applying && m.serial_on && serial_is_open(&m.serial)) {
		kept_serial = m.serial;                 /* (the Mac starts again at once, with the same device) */
		memcpy(kept_serial_spec, m.serial_spec, sizeof kept_serial_spec);
		have_kept_serial = true;
		serial_init(&m.serial);
	}
	stop_machine(&m);
	printer_stop(&m.printer);
	if (applying && m.usb_helper && usb_helper_is(&m, USBREMOTE_READY))
		kept_usb_helper = m.usb_helper;         /* (the Mac starts again at once, with its devices: the password's asked for once) */
	else
		usbremote_stop(m.usb_helper);
	usbhost_stop(m.usbhost);
	gpu_close(m.gpu);
	if (m.wav) {
		uint8_t h[44];
		wav_header(h, m.wav_frames, m.wav_rate ? m.wav_rate : 44100);
		fseek(m.wav, 0, SEEK_SET);
		fwrite(h, 1, sizeof h, m.wav);
		fclose(m.wav);
	}
	if (m.in_wav) {
		uint8_t h[44];
		wav_header(h, m.in_wav_frames, m.in_wav_rate ? m.in_wav_rate : 44100);
		fseek(m.in_wav, 0, SEEK_SET);
		fwrite(h, 1, sizeof h, m.in_wav);
		fclose(m.in_wav);
	}
	audio_close(m.audio);
	mic_close(m.mic);
	free(m.mic);
	if (m.mic_file)
		mic_wav_free(&m.mic_file->wav);
	free(m.mic_file);
	display_close(m.display);
	seamless_free(&m.seamless);
	free(script.ev);
	clip_free(&m.clip);
	if (m.conf) {
		launcher_free(m.conf);
		free(m.conf);
		free(m.conf_own);
	}
	return applying ? NK_APPLY : 0;
}
