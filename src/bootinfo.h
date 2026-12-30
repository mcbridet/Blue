/*
 * What Apple's Trampoline would leave behind for the NanoKernel and the 68k
 * ROM: the hardware info record, the dynamic universal tables (ProductInfo +
 * DecoderInfo) describing the machine's I/O, and the interrupt vector tables.
 * Layouts and values were taken from the real Trampoline's output in the QEMU
 * reference run (tools/qemu-ref) for a Heathrow/Paddington-class Mac I/O.
 */
#ifndef BLUE_BOOTINFO_H
#define BLUE_BOOTINFO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "drive_slots.h"
#include "mem.h"
#include "parcels.h"

/* The boot info area: the logical "Open Firmware" range in ConfigInfo's map. */
#define BOOTINFO_BASE 0xFF800000u
#define BOOTINFO_SIZE 0x00400000u

/* Virtual machine I/O layout (Mac I/O cell base and the devices inside it) */
#define MACIO_BASE 0x81080000u
#define MACIO_INTCTL (MACIO_BASE + 0x10u)      /* Heathrow-style interrupt controller */
#define MACIO_VIA1 (MACIO_BASE + 0x16000u)
#define MACIO_SCC (MACIO_BASE + 0x12000u)
#define MACIO_DBDMA (MACIO_BASE + 0x8000u)     /* DMA channel registers */
#define MACIO_SOUND (MACIO_BASE + 0x14000u)    /* AWACS-family sound chip ("davbus") */
#define MACIO_ENET (MACIO_BASE + 0x11000u)     /* Ethernet (MACE in Old World Mode, otherwise bmac+) */
#define BOOTINFO_ENET (BOOTINFO_BASE + 0x52000u) /* one page after the interrupt tables: classic Ethernet driver */
#define MACIO_NVRAM (MACIO_BASE + 0x60000u)    /* NVRAM, a byte every 16 (ROM files with parcels only) */
#define MACIO_NVRAM_SIZE 0x20000u
#define MACIO_SWIM3 (MACIO_BASE + 0x15000u)    /* the floppy controller's cell: empty (ROM files with parcels only) */
#define MACIO_SWIM3_SIZE 0x1000u
#define MACIO_DMA_ENET_TX (MACIO_DBDMA + 2 * 0x100u)
#define MACIO_DMA_ENET_RX (MACIO_DBDMA + 3 * 0x100u)
#define MACIO_DMA_SOUND_OUT (MACIO_DBDMA + 8 * 0x100u)
#define MACIO_DMA_SOUND_IN (MACIO_DBDMA + 9 * 0x100u)
#define MACIO_DMA_SCC_A_TX (MACIO_DBDMA + 4 * 0x100u)
#define MACIO_DMA_SCC_A_RX (MACIO_DBDMA + 5 * 0x100u)
#define MACIO_DMA_SCC_B_TX (MACIO_DBDMA + 6 * 0x100u)
#define MACIO_DMA_SCC_B_RX (MACIO_DBDMA + 7 * 0x100u)
#define MACIO_ESCC (MACIO_SCC + 0x1000u)       /* the SCC's escc layout (channel A at +0x20) */

/* Interrupt sources (Heathrow bit numbers) */
#define IRQ_DMA_ENET_TX 2u
#define IRQ_DMA_ENET_RX 3u
#define IRQ_DMA_SCC_A_TX 4u
#define IRQ_DMA_SCC_A_RX 5u
#define IRQ_DMA_SCC_B_TX 6u
#define IRQ_DMA_SCC_B_RX 7u
#define IRQ_ENET 14u
#define IRQ_DMA_SOUND_OUT 8u
#define IRQ_DMA_SOUND_IN 9u
#define IRQ_SCC_A 15u
#define IRQ_SCC_B 16u
#define IRQ_SOUND 17u
#define IRQ_VIA1 18u
#define IRQ_DISPLAY 22u                 /* (the iMac's ATI chip's PCI interrupt) */
#define IRQ_USB 28u

/* The USB controller's registers (PCI memory, below Mac I/O) */
#define USB_BASE 0x81000000u

/* Physical ROM base reported to the system (where the Trampoline copies the ROM). */
#define ROM_PHYS_BASE 0x00C00000u

/* PCI addresses of the virtual devices (bus 0, Grackle host bridge) */
#define PCI_DEVFN_DISPLAY 0x08u         /* device 1 */
#define PCI_DEVFN_DISK 0x10u            /* first disk: device 2 */
#define BOOTINFO_MAX_DISKS DRIVE_SLOTS
#define PCI_DEVFN_USB 0x30u             /* device 6 */
#define PCI_DEVFN_FLOPPY 0x38u          /* device 7: the floppy drive, if there's one */
#define PCI_DEVFN_MACIO 0x80u           /* device 16 */

/* Keep existing Open Firmware paths: disks occupy devices 2-5 and 8-11. */
static inline unsigned disk_devfn(unsigned slot)
{
	return PCI_DEVFN_DISK + 8 * (slot < 4 ? slot : slot + 2);
}

#define PCI_VENDOR_BLUE 0x1234u         /* the "unassigned" ID virtual hardware commonly uses */
#define PCI_DEVICE_DISPLAY 0x5348u
#define PCI_DEVICE_DISK 0x5349u
#define PCI_DEVICE_FLOPPY 0x534Au
#define PCI_VENDOR_MOTOROLA 0x1057u     /* the host bridge: Grackle (MPC106) */
#define PCI_DEVICE_GRACKLE 0x0002u
#define PCI_VENDOR_APPLE 0x106Bu        /* Mac I/O: Heathrow */
#define PCI_DEVICE_HEATHROW 0x0010u
#define PCI_CLASS_HOST_BRIDGE 0x060000u
#define PCI_CLASS_DISPLAY 0x030000u
#define PCI_CLASS_DISK 0x018000u
#define PCI_CLASS_MACIO 0xFF0000u
#define MACIO_SIZE 0x80000u

/* What the device tree describes about the virtual machine */
struct bootinfo_machine {
	bool old_world;                 /* early guest device compatibility on the same iMac */
	bool startup_cd;                /* keep installer CDs on their original device tree */
	unsigned early_version;         /* System file release, e.g. 0x753; zero in normal mode */
	uint32_t ram_size;
	uint32_t pvr, cpu_hz, bus_hz, timebase_hz;
	uint32_t fb_base, fb_size;      /* display: framebuffer and its boot mode */
	uint32_t fb_width, fb_height, fb_depth, fb_row_bytes;
	const uint8_t *display_ndrv;    /* driver,AAPL,MacOS,PowerPC */
	size_t display_ndrv_size;
	unsigned disks;                 /* block devices, each with its own driver */
	const uint8_t *disk_ndrv[BOOTINFO_MAX_DISKS];
	size_t disk_ndrv_size[BOOTINFO_MAX_DISKS];
	const uint8_t *floppy_ndrv;     /* the floppy drive's driver (none: no floppy drive) */
	size_t floppy_ndrv_size;
	const uint8_t *lanlib;          /* Ethernet: lanLib,AAPL,MacOS,PowerPC (none: no Ethernet) */
	size_t lanlib_size;
	uint8_t mac[6];
	const struct parcels *parcels;  /* the ROM file's nodes and properties, or NULL */
	bool interrupt_index;           /* interrupt sets with AAPL,interrupt-index (the ROM file's Trampoline makes it) */
	/* With parcels: where Open Firmware booted from, a disk and its partition's map entry (0: no map) */
	bool boot;
	unsigned boot_disk, boot_map_entry;
	bool settings;                  /* ... with Open Firmware's settings (/options, /openprom), */
	const char *boot_device;        /* ... boot-device among them, from NVRAM (NULL: unset) */
	unsigned first_disk;            /* the disk whose node comes first (the others in order): Mac OS drives them so */
	bool escc;                      /* the SCC's channels (see nk.c): the modem's, and channel B, which the iMac had the infrared port on */
	bool modem;                     /* ... channel A is there, the modem's (a Mac with a serial port and no modem has only B) */
};

static inline bool bootinfo_awacs(const struct bootinfo_machine *hw)
{
	return hw->old_world && !hw->startup_cd && hw->early_version == 0x810;
}

static inline bool bootinfo_mace(const struct bootinfo_machine *hw)
{
	return hw->old_world && !hw->startup_cd && hw->early_version >= 0x750;
}

struct bootinfo {
	uint32_t device_tree;           /* DeviceTreeBase */
	uint32_t device_tree_size;      /* bytes used by the flattened tree */
	uint32_t product_info;          /* UniversalInfoTableBase */
	uint32_t vector_mask_table;
	uint32_t vector_lookup_table;
	uint32_t cascade_info;          /* HWInfo's CascadeInfo (ROM files with parcels), or 0 */
	unsigned parcel_props;          /* properties set (or removed) from the ROM file's parcels */
};

/* RTAS services and the tokens we hand out for them (0 is never a valid token) */
enum rtas_token {
	RTAS_NVRAM_FETCH = 1,
	RTAS_NVRAM_STORE,
	RTAS_GET_TIME_OF_DAY,
	RTAS_SET_TIME_OF_DAY,
	RTAS_SYSTEM_REBOOT,
	RTAS_POWER_OFF,
	RTAS_SET_TIME_FOR_POWER_ON,
	RTAS_EVENT_SCAN,
	RTAS_CHECK_EXCEPTION,
	RTAS_READ_PCI_CONFIG,
	RTAS_WRITE_PCI_CONFIG,
	RTAS_GET_TIME_FOR_POWER_ON,
	RTAS_TOKEN_COUNT,
};

/* Builds the tables in the boot info area (which must be mapped RW). Returns 0 on success. */
int bootinfo_build(struct mem *mem, struct bootinfo *bi, const struct bootinfo_machine *hw);

/*
 * 68k interrupt level of each source: masks[bank][level], bank 0 = sources
 * 0-31, bank 1 = 32-63, source n at bit 0x80000000 >> (n % 32). The SCC's
 * DMA channels have one only with `escc`.
 */
void bootinfo_level_masks(uint32_t masks[2][8], bool escc);

/*
 * Fills the NKHWInfo record that the NanoKernel copies from the Trampoline:
 * 0xA0 bytes, or NanoKernel 2's 0xC0 for a ROM file with parcels.
 */
void bootinfo_hwinfo(const struct bootinfo *bi, uint8_t *hw);

#endif
