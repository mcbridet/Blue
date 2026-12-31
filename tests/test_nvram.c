#include <stdbool.h>
#include <string.h>

#include "../src/be.h"
#include "../src/bootinfo.h"
#include "../src/devtree.h"
#include "../src/mem.h"
#include "../src/nvram.h"
#include "../src/ppc.h"
#include "test.h"

/* A property of a node in the flattened tree: its value and length, or NULL. */
static const uint8_t *flat_prop(const uint8_t *entry, const char *name, uint32_t *len)
{
	if (!be32(entry + 8))
		return NULL;
	for (const uint8_t *p = entry + be32(entry + 8);; p += be32(p)) {
		if (strncmp((const char *)p + 4, name, DT_PROP_NAME_SIZE) == 0) {
			*len = be32(p + 36);
			return p + 40;
		}
		if (!be32(p))
			return NULL;
	}
}

static bool named(const uint8_t *entry, const char *name)
{
	uint32_t len;
	const uint8_t *v = flat_prop(entry, "name", &len);
	return v && len == strlen(name) + 1 && memcmp(v, name, len) == 0;
}

/* The node with this name (whose parent, `up` at this level, has that name unless it's NULL), or NULL. */
static const uint8_t *flat_find(const uint8_t *entry, const uint8_t *up, const char *name, const char *parent)
{
	for (; entry; entry = be32(entry) ? entry + be32(entry) : NULL) {
		if (named(entry, name) && (!parent || (up && named(up, parent))))
			return entry;
		const uint8_t *found = be32(entry + 4) ? flat_find(entry + be32(entry + 4), entry, name, parent) : NULL;
		if (found)
			return found;
	}
	return NULL;
}

static uint32_t flat_u32(const uint8_t *entry, const char *name, unsigned cell)
{
	uint32_t len;
	const uint8_t *v = flat_prop(entry, name, &len);
	return v && len >= 4 * (cell + 1) ? be32(v + 4 * cell) : 0xDEADBEEFu;
}

void test_nvram(void)
{
	/* byte k at +16k, whatever the low four address bits */
	uint8_t bytes[8192];
	struct nvram n;
	for (unsigned k = 0; k < sizeof bytes; k++)
		bytes[k] = (uint8_t)(k * 7);
	nvram_init(&n, bytes, sizeof bytes);
	CHECK_EQ(nvram_mmio_ops.read(&n, 0x1400 * NVRAM_STRIDE, 1), (uint8_t)(0x1400 * 7));
	CHECK_EQ(nvram_mmio_ops.read(&n, 0x1401 * NVRAM_STRIDE + 5, 1), (uint8_t)(0x1401 * 7));
	nvram_mmio_ops.write(&n, 0x1FFF * NVRAM_STRIDE, 1, 0xA5);
	nvram_mmio_ops.write(&n, 3 * NVRAM_STRIDE + 15, 1, 0x5A);
	CHECK_EQ(bytes[0x1FFF], 0xA5);
	CHECK_EQ(bytes[3], 0x5A);
	CHECK_EQ(bytes[4], (uint8_t)(4 * 7));
	CHECK_EQ(nvram_mmio_ops.read(&n, MACIO_NVRAM_SIZE + 3 * NVRAM_STRIDE, 1), 0x5A);       /* (wraps) */
	/* wider accesses: each byte from its own address */
	nvram_mmio_ops.write(&n, 0x10 * NVRAM_STRIDE + 14, 4, 0x11223344u);
	CHECK_EQ(bytes[0x10], 0x22);
	CHECK_EQ(bytes[0x11], 0x44);
	CHECK_EQ(nvram_mmio_ops.read(&n, 0x10 * NVRAM_STRIDE + 15, 2), 0x2244);
	CHECK_EQ(n.reads, 4);
	CHECK_EQ(n.writes, 3);

	/* the device tree has the iMac's nvram node for ROM files with parcels only (and /chosen) */
	struct mem mem;
	if (mem_init(&mem)) {
		CHECK(!"mem_init");
		return;
	}
	mem_map(&mem, BOOTINFO_BASE, BOOTINFO_SIZE, MEM_RW);
	struct parcels none = { 0 };
	struct bootinfo_machine hw = { .ram_size = 32u << 20, .timebase_hz = 16600000, .disks = 2,
				       .boot = true, .boot_disk = 1, .boot_map_entry = 3 };
	struct bootinfo bi;
	struct bootinfo_machine early = hw;
	early.pvr = PPC_PVR_7400;
	early.old_world = true;
	early.early_version = 0x712;
	CHECK_EQ(bootinfo_build(&mem, &bi, &early), 0);
	const uint8_t *cpu = flat_find(mem_ptr(&mem, bi.device_tree), NULL, "PowerPC,7400", "cpus");
	uint32_t prop_size;
	CHECK(cpu && flat_u32(cpu, "cpu-version", 0) == PPC_PVR_7400 && !flat_prop(cpu, "altivec", &prop_size));
	hw.pvr = PPC_PVR_750;
	CHECK(bootinfo_build(&mem, &bi, &hw) == 0);
	const uint8_t *tree = mem_ptr(&mem, bi.device_tree);
	cpu = flat_find(tree, NULL, "PowerPC,750", "cpus");
	CHECK(cpu && flat_u32(cpu, "cpu-version", 0) == PPC_PVR_750 && !flat_prop(cpu, "altivec", &prop_size));
	CHECK(flat_find(tree, NULL, "via-cuda", "mac-io") != NULL);
	CHECK(flat_find(tree, NULL, "nvram", NULL) == NULL);
	CHECK(flat_find(tree, NULL, "chosen", NULL) == NULL);

	/*
	 * Interrupt sets: the display's (a vertical blank's, on the line the
	 * iMac's ATI chip has), at 68k level 2, with the index Mac OS 9.2's
	 * DriverServicesLib wants as well; the USB controller's without it
	 */
	const uint8_t *display = flat_find(tree, NULL, "display", "pci");
	CHECK(display != NULL);
	if (display) {
		CHECK_EQ(flat_u32(display, "interrupts", 0), IRQ_DISPLAY);
		CHECK_EQ(flat_u32(display, "AAPL,interrupts", 0), IRQ_DISPLAY);
		CHECK_EQ(flat_u32(display, "AAPL,interrupt-priorities", 0), 2);
		CHECK_EQ(flat_u32(display, "AAPL,interrupt-vectors", 0), IRQ_DISPLAY);
		CHECK_EQ(flat_u32(display, "AAPL,interrupt-index", 0), IRQ_DISPLAY);
	}
	const uint8_t *usb = flat_find(tree, NULL, "usb", "pci");
	CHECK(usb && flat_u32(usb, "AAPL,interrupts", 0) == IRQ_USB);
	CHECK(usb && flat_u32(usb, "AAPL,interrupt-index", 0) == 0xDEADBEEFu);

	/*
	 * ... and for ROM files whose Trampoline makes it (Mac OS 9.2's), the
	 * USB controller's, the sound chip's (its three interrupts) and the
	 * Ethernet node's (its receive DMA channel's) as well
	 */
	static uint8_t lib[] = { 1, 2, 3, 4 };
	hw.interrupt_index = true;
	hw.lanlib = lib;
	hw.lanlib_size = sizeof lib;
	hw.pvr = PPC_PVR_7400;
	CHECK(bootinfo_build(&mem, &bi, &hw) == 0);
	tree = mem_ptr(&mem, bi.device_tree);
	cpu = flat_find(tree, NULL, "PowerPC,7400", "cpus");
	CHECK(cpu && flat_u32(cpu, "cpu-version", 0) == PPC_PVR_7400 && flat_prop(cpu, "altivec", &prop_size) && !prop_size);
	usb = flat_find(tree, NULL, "usb", "pci");
	CHECK(usb && flat_u32(usb, "AAPL,interrupt-index", 0) == IRQ_USB);
	const uint8_t *dav = flat_find(tree, NULL, "davbus", "mac-io");
	const uint8_t *sound = flat_find(tree, NULL, "sound", "davbus");
	CHECK(sound && flat_u32(sound, "device-id", 0) == 1);
	CHECK(sound && flat_u32(sound, "hardware-types", 0) == 0xDEADBEEFu);  /* Burgundy: no output-only override */
	CHECK(dav != NULL);
	if (dav) {
		const uint32_t want[3] = { IRQ_SOUND, IRQ_DMA_SOUND_OUT, IRQ_DMA_SOUND_IN };
		for (unsigned k = 0; k < 3; k++) {
			CHECK_EQ(flat_u32(dav, "AAPL,interrupt-index", k), want[k]);
			CHECK_EQ(flat_u32(dav, "AAPL,interrupt-vectors", k), want[k]);
			CHECK_EQ(flat_u32(dav, "AAPL,interrupt-priorities", k), 2);
		}
	}
	const uint8_t *enet = flat_find(tree, NULL, "ethernet", "mac-io");
	CHECK(enet && flat_u32(enet, "AAPL,interrupt-index", 0) == IRQ_DMA_ENET_RX);
	CHECK(enet && flat_u32(enet, "AAPL,interrupt-index", 1) == 0xDEADBEEFu);
	display = flat_find(tree, NULL, "display", "pci");
	CHECK(display && flat_u32(display, "AAPL,interrupt-index", 0) == IRQ_DISPLAY);
	hw.interrupt_index = false;
	hw.old_world = true;
	hw.early_version = 0x810;
	hw.escc = hw.modem = true;
	CHECK(bootinfo_build(&mem, &bi, &hw) == 0);
	tree = mem_ptr(&mem, bi.device_tree);
	dav = flat_find(tree, NULL, "davbus", "mac-io");
	const uint8_t *scc = flat_find(tree, NULL, "escc-legacy", "mac-io");
	enet = flat_find(tree, NULL, "ethernet", "mac-io");
	CHECK(dav && enet && scc && dav < enet && enet < scc);
	CHECK(dav && flat_u32(dav, "AAPL,interrupts", 0) == 22);
	CHECK(dav && flat_u32(dav, "AAPL,interrupts", 1) == 15);
	CHECK(dav && flat_u32(dav, "AAPL,interrupts", 2) == 14);
	CHECK(dav && flat_u32(dav, "AAPL,interrupt-priorities", 0) == 0xDEADBEEFu);
	sound = flat_find(tree, NULL, "sound", "davbus");
	CHECK(sound && flat_u32(sound, "device-id", 0) == 3);
	const uint8_t *input = flat_find(tree, NULL, "awacs", "mac-io");
	CHECK(input && flat_u32(input, "AAPL,address", 2) == MACIO_DMA_SOUND_IN);
	CHECK(input && flat_u32(input, "AAPL,interrupts", 2) == 14);
	hw.startup_cd = true;
	CHECK(bootinfo_build(&mem, &bi, &hw) == 0);
	tree = mem_ptr(&mem, bi.device_tree);
	sound = flat_find(tree, NULL, "sound", "davbus");
	CHECK(sound && flat_u32(sound, "device-id", 0) == 1);
	CHECK(!flat_find(tree, NULL, "awacs", "mac-io"));
	enet = flat_find(tree, NULL, "ethernet", "mac-io");
	CHECK(enet && flat_u32(enet, "AAPL,interrupt-vectors", 0) == IRQ_DMA_ENET_RX);
	hw.startup_cd = hw.escc = hw.modem = false;
	hw.early_version = 0x712;
	hw.escc = true;   /* a serial port, no modem */
	CHECK(bootinfo_build(&mem, &bi, &hw) == 0);
	tree = mem_ptr(&mem, bi.device_tree);
	CHECK(flat_find(tree, NULL, "ch-a", "escc") && flat_find(tree, NULL, "ch-b", "escc"));
	CHECK(flat_find(tree, NULL, "ch-a", "escc-legacy") && flat_find(tree, NULL, "ch-b", "escc-legacy"));
	enet = flat_find(mem_ptr(&mem, bi.device_tree), NULL, "ethernet", "mac-io");
	CHECK(enet != NULL);
	if (enet) {
		uint32_t len;
		const uint8_t *compat = flat_prop(enet, "compatible", &len);
		CHECK(compat && len == 6 && !memcmp(compat, "bmac+", 6));
		CHECK(flat_prop(enet, "lanLib,AAPL,MacOS,PowerPC", &len) && len == sizeof lib);
	}
	hw.early_version = 0x753;
	CHECK(bootinfo_build(&mem, &bi, &hw) == 0);
	CHECK(!flat_find(mem_ptr(&mem, bi.device_tree), NULL, "ch-a", "escc"));
	hw.escc = false;
	enet = flat_find(mem_ptr(&mem, bi.device_tree), NULL, "ethernet", "mac-io");
	CHECK(enet != NULL);
	if (enet) {
		uint32_t len;
		const uint8_t *compat = flat_prop(enet, "compatible", &len);
		CHECK(compat && len == 5 && !memcmp(compat, "mace", 5));
		CHECK(!flat_prop(enet, "lanLib,AAPL,MacOS,PowerPC", &len));
		CHECK_EQ(flat_u32(enet, "AAPL,address", 0), MACIO_ENET);
		CHECK_EQ(flat_u32(enet, "AAPL,interrupt-vectors", 0), IRQ_ENET);
		CHECK_EQ(flat_u32(enet, "AAPL,interrupt-vectors", 2), IRQ_DMA_ENET_RX);
	}
	hw.old_world = false;
	hw.early_version = 0;
	hw.lanlib = NULL;
	hw.lanlib_size = 0;

	hw.parcels = &none;
	CHECK(bootinfo_build(&mem, &bi, &hw) == 0);
	tree = mem_ptr(&mem, bi.device_tree);
	const uint8_t *node = flat_find(tree, NULL, "nvram", "mac-io");
	CHECK(node != NULL);
	if (node) {
		uint32_t len;
		const uint8_t *type = flat_prop(node, "device_type", &len);
		CHECK(type && len == 6 && memcmp(type, "nvram", 6) == 0);
		CHECK_EQ(flat_u32(node, "reg", 0), MACIO_NVRAM - MACIO_BASE);
		CHECK_EQ(flat_u32(node, "reg", 1), MACIO_NVRAM_SIZE);
		CHECK_EQ(flat_u32(node, "#bytes", 0), sizeof bytes);
		CHECK_EQ(flat_u32(node, "AAPL,address", 0), MACIO_NVRAM);
	}
	/* where Open Firmware booted from: the second disk (PCI device 3), map entry 3 */
	node = flat_find(tree, NULL, "chosen", NULL);
	CHECK(node != NULL);
	if (node) {
		uint32_t len;
		const uint8_t *path = flat_prop(node, "bootpath", &len);
		static const char want[] = "/pci/blue,disk@3:3,\\\\:tbxi";
		CHECK(path && len == sizeof want && memcmp(path, want, len) == 0);
	}
	CHECK(flat_find(tree, NULL, "blue,disk", "pci") != NULL);
	CHECK(flat_find(tree, NULL, "options", NULL) == NULL && flat_find(tree, NULL, "openprom", NULL) == NULL);

	/* Open Firmware's settings, where asked for: boot-device NVRAM's, else the bootpath; the disks in order */
	hw.settings = true;
	for (unsigned pass = 0; pass < 2; pass++) {
		static const char ours[] = "/pci@80000000/blue,disk@2@2:,\\\\:tbxi";
		hw.boot_device = pass ? ours : NULL;
		CHECK(bootinfo_build(&mem, &bi, &hw) == 0);
		tree = mem_ptr(&mem, bi.device_tree);
		node = flat_find(tree, NULL, "options", NULL);
		CHECK(node != NULL);
		if (node) {
			uint32_t len;
			const char *path = (const char *)flat_prop(node, "boot-device", &len);
			const char *want = pass ? ours : "/pci/blue,disk@3:3,\\\\:tbxi";
			CHECK(path && len == strlen(want) + 1 && memcmp(path, want, len) == 0);
		}
		node = flat_find(tree, NULL, "openprom", NULL);
		uint32_t len;
		CHECK(node && flat_prop(node, "supports-bootinfo", &len) && len == 0);
		CHECK_EQ(flat_u32(flat_find(tree, NULL, "blue,disk", "pci"), "reg", 0), PCI_DEVFN_DISK << 8);
	}
	/* ... and a disk to go first (for ROM files before 9.1's: Mac OS takes the first that works) */
	hw.first_disk = 1;
	CHECK(bootinfo_build(&mem, &bi, &hw) == 0);
	CHECK_EQ(flat_u32(flat_find(mem_ptr(&mem, bi.device_tree), NULL, "blue,disk", "pci"), "reg", 0),
		 (PCI_DEVFN_DISK + 8) << 8);
	/* Slot eight first, with the floppy and USB addresses still reserved. */
	hw.disks = 8;
	hw.first_disk = hw.boot_disk = 7;
	hw.floppy_ndrv = bytes;
	hw.floppy_ndrv_size = 1;
	CHECK(bootinfo_build(&mem, &bi, &hw) == 0);
	tree = mem_ptr(&mem, bi.device_tree);
	CHECK_EQ(flat_u32(flat_find(tree, NULL, "blue,disk", "pci"), "reg", 0), 11u << 11);
	CHECK_EQ(flat_u32(flat_find(tree, NULL, "blue,floppy", "pci"), "reg", 0), 7u << 11);
	CHECK_EQ(flat_u32(flat_find(tree, NULL, "usb", "pci"), "reg", 0), 6u << 11);
	uint32_t path_len;
	const char *boot = (const char *)flat_prop(flat_find(tree, NULL, "chosen", NULL), "bootpath", &path_len);
	CHECK(boot && !strcmp(boot, "/pci/blue,disk@b:3,\\\\:tbxi"));
	hw.floppy_ndrv_size = 0;
	hw.disks = 2;
	hw.boot_disk = 1;
	hw.first_disk = 0;
	hw.settings = false;
	hw.boot_device = NULL;

	/*
	 * NanoKernel 2's HWInfo (0x0108): CascadeInfo at +0xA8, no cascaded
	 * interrupt controllers; and a parcel's lanLib for bmac+ (Mac OS
	 * 9.2.2's) leaves the firmware's in the Ethernet node
	 */
	uint8_t hwinfo[0xC0];
	memset(hwinfo, 0xAA, sizeof hwinfo);
	bootinfo_hwinfo(&bi, hwinfo);
	CHECK_EQ(be32(hwinfo + 0x70), 0x486E666Fu);
	CHECK_EQ(be32(hwinfo + 0xA0), 0);
	CHECK_EQ(be32(hwinfo + 0xA8), bi.cascade_info);
	CHECK(bi.cascade_info != 0 && be32(mem_ptr(&mem, bi.cascade_info)) == 0);
	static uint8_t ours[] = { 1, 2, 3, 4 }, theirs[] = { 9, 9 };
	struct parcel_blob lanlib = { .type = "shlb", .flags = 6, .name = "lanLib,AAPL,MacOS,PowerPC",
				      .data = theirs, .size = sizeof theirs };
	struct parcel bmac = { .type = "prop", .flags = PARCEL_MATCH_TYPE | PARCEL_MATCH_COMPATIBLE,
			       .a = "bmac+", .b = "network", .blobs = &lanlib, .count = 1 };
	struct parcels some = { &bmac, 1 };
	hw.parcels = &some;
	hw.lanlib = ours;
	hw.lanlib_size = sizeof ours;
	CHECK(bootinfo_build(&mem, &bi, &hw) == 0);
	CHECK_EQ(bi.parcel_props, 1);
	node = flat_find(mem_ptr(&mem, bi.device_tree), NULL, "ethernet", "mac-io");
	CHECK(node != NULL);
	if (node) {
		uint32_t len;
		const uint8_t *lib = flat_prop(node, "lanLib,AAPL,MacOS,PowerPC", &len);
		CHECK(lib && len == sizeof ours && memcmp(lib, ours, len) == 0);
	}

	/* earlier ROMs: HWInfo is 0xA0 bytes */
	hw.parcels = NULL;
	CHECK(bootinfo_build(&mem, &bi, &hw) == 0);
	CHECK_EQ(bi.cascade_info, 0);
	memset(hwinfo, 0xAA, sizeof hwinfo);
	bootinfo_hwinfo(&bi, hwinfo);
	CHECK_EQ(hwinfo[0x9F], 0);
	CHECK_EQ(hwinfo[0xA0], 0xAA);
	mem_free(&mem);
}
