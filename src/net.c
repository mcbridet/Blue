#include "net.h"

#include <arpa/inet.h>
#include <dlfcn.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#ifdef __linux__
#include <dirent.h>
#include <linux/ethtool.h>
#include <linux/if_packet.h>
#include <linux/sockios.h>
#include <net/ethernet.h>
#include <net/if.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#endif

#include "be.h"
#include "bootinfo.h"
#include "hostlib.h"

/* ---- lanLib -------------------------------------------------------------------- */

enum {
	L_INIT,                 /* InitializeLotsOStuff(void *) -> 1 if ready */
	L_HAL_INIT,             /* hal_init(): the same (network booting's way in) */
	L_HAL_SHUTDOWN,
	L_GET_ADDR,             /* hal_get_enet_addr(UInt8 address[6]) */
	L_WRITE,                /* hal_enet_write(void *frame, UInt16 length) */
	L_READ,                 /* hal_enet_read: network booting's polled receive (none here) */
	L_RESTART,              /* gExportedData[1]: restart receiving */
	L_CONTROL,              /* gExportedData[2](op): shut down */
	L_FILTER,               /* gExportedData[3](addresses, ...): receive filter */
	L_LINK,                 /* gExportedData[4](request): link speed and duplex */
	L_TIMER,                /* receiving without an interrupt: a secondary interrupt handler, on a timer */
	L_INTERRUPT,            /* the receive DMA channel's interrupt handler */
	L_RECEIVE,              /* receiving: the secondary interrupt handler it queues */
	L_COUNT
};

enum { IMP_SET_TIMER, IMP_GET_INT, IMP_INSTALL_INT, IMP_QUEUE_SECONDARY, IMP_PROPERTY_GET, IMP_COUNT };

static const struct ndrv_import lanlib_imports[IMP_COUNT] = {
	[IMP_SET_TIMER] = { "DriverServicesLib", "SetInterruptTimer" },
	[IMP_GET_INT] = { "DriverServicesLib", "GetInterruptFunctions" },
	[IMP_INSTALL_INT] = { "DriverServicesLib", "InstallInterruptFunctions" },
	[IMP_QUEUE_SECONDARY] = { "DriverServicesLib", "QueueSecondaryInterruptHandler" },
	[IMP_PROPERTY_GET] = { "NameRegistryLib", "RegistryPropertyGet" },
};

/* lanLib's own data (after the generated part of its data section) */
enum {
	X_EXPORTED = 0x00,      /* gExportedData: 5 words */
	X_EXPIRATION = 0x18,    /* AbsoluteTime for SetInterruptTimer */
	X_TIMER_ID = 0x20,
	X_IST_SIZE = 0x24,      /* RegistryPropertyGet's size (in and out) */
	X_RX_DESC = 0x30,       /* what the driver's receive routine gets: data, -, length (with FCS), status */
	X_IST = 0x40,           /* the node's driver-ist: (set, member) of each interrupt */
	X_FUNCS = 0x58,         /* the receive member's refCon, handler, enabler, disabler */
	X_IST_NAME = 0x68,
	X_RX_BUF = 0x80,
	X_SIZE = X_RX_BUF + NET_FRAME_MAX + 4 + 12,
};

/* Where lanLib is in a call (state word 0 across callouts; word 1 holds the entry) */
enum { S_TIMER = 1, S_RECEIVING, S_IST, S_FUNCTIONS, S_INSTALL, S_ENABLE, S_QUEUED };

static const struct ndrv_export lanlib_exports[] = {
	{ .name = "InitializeLotsOStuff", .entry = L_INIT },
	{ .name = "hal_init", .entry = L_HAL_INIT },
	{ .name = "hal_shutdown", .entry = L_HAL_SHUTDOWN },
	{ .name = "hal_get_enet_addr", .entry = L_GET_ADDR },
	{ .name = "hal_enet_write", .entry = L_WRITE },
	{ .name = "hal_enet_read", .entry = L_READ },
	{ .name = "gExportedData", .data = true, .offset = X_EXPORTED },
};

size_t net_build_lanlib(struct net *n, uint8_t *out, size_t size)
{
	static uint8_t extra[X_SIZE];
	memcpy(extra + X_IST_NAME, "driver-ist", sizeof "driver-ist");
	const struct ndrv_spec spec = {
		.kind = FRAG_LIBRARY,
		.entries = L_COUNT,
		.init_entry = -1,
		.exports = lanlib_exports,
		.export_count = sizeof lanlib_exports / sizeof lanlib_exports[0],
		.hostcall = HOSTCALL_LANLIB,
		.imports = lanlib_imports,
		.import_count = IMP_COUNT,
		.extra = extra,
		.extra_len = sizeof extra,
	};
	return ndrv_build(&spec, out, size, &n->layout);
}

void net_init(struct net *n, struct mem *mem, const uint8_t mac[6], uint32_t timebase_hz)
{
	memset(n, 0, sizeof *n);
	n->mem = mem;
	n->timebase_hz = timebase_hz;
	memcpy(n->mac, mac, 6);
}

void net_input(struct net *n, const uint8_t *data, size_t len)
{
	if (len < 14 || len > NET_FRAME_MAX || n->count == NET_QUEUE) {
		n->dropped++;
		return;
	}
	struct net_frame *f = &n->queue[(n->head + n->count++) % NET_QUEUE];
	memcpy(f->data, data, len);
	if (len < 60) {                 /* (the minimum frame, as a controller would deliver it) */
		memset(f->data + len, 0, 60 - len);
		len = 60;
	}
	f->len = (uint16_t)len;
	if (n->irq && n->ready)
		n->kick = true;
}

static void backend_send(struct net_backend *b, const uint8_t *frame, size_t len);
static void net_decide(struct net *n);

static void transmit(struct net *n, uint8_t *frame, size_t len)
{
	n->sent++;
	n->bytes_sent += len;
	if (n->pending[0])
		net_decide(n);
	if (n->backend) {
		/* Mac OS leaves the length of some 802.3 frames (AppleTalk) for the hardware. */
		if (!be16(frame + 12))
			put_be16(frame + 12, (uint16_t)(len - 14));
		backend_send(n->backend, frame, len);
	}
}

/* Old World Mode. Open Transport's NuBus scanner also looks up DRVR .ENET0
 * (Alternate Ethernet). Its PCI scanner needs a native OT module, and the
 * PDM MACE driver assumes a NuBus Power Mac's private DMA RAM and vectors.
 * Put a resident classic driver in the firmware area. Its Blue-specific
 * ports on the MACE page take the place of PDM's DMA engine. */
enum { ENET_DRIVER = 0x100, ENET_TASK = 0x220, ENET_LENGTH = 0x230, ENET_FRAME = 0x240,
       ENET_CONTROL = 0x840, ENET_COMPLETE = 0x8C0, ENET_DONE_PB = 0x8F0, ENET_NO_LAP = 0xA00 };
_Static_assert(ENET_FRAME + NET_FRAME_MAX <= ENET_CONTROL, "receive buffer overlaps driver");
enum { MACE_BIUCC = 11, MACE_MACCC = 13, MACE_IAC = 18, MACE_PADR = 21 };

/* ERead owns its PB until completion. Keep the queue bounded and in arrival
 * order across protocols. Recheck the guest's buffer when delivering a frame.
 * As in Apple's driver, a short buffer gets the prefix and the required size. */
static uint32_t enet_finish_read(struct net *n, unsigned i, const struct net_frame *frame)
{
	struct mem *m = n->mem;
	uint32_t pb = n->mace.read[i].pb;
	n->mace.reads--;
	memmove(n->mace.read + i, n->mace.read + i + 1, (n->mace.reads - i) * sizeof n->mace.read[0]);
	if (!mem_ok_w(m, pb, 38))
		return 0;
	int result = -1105;             /* reqAborted */
	if (frame) {
		uint32_t data = mem_r32(m, pb + 30);
		unsigned size = mem_r16(m, pb + 34);
		unsigned copy = size < frame->len ? size : frame->len;
		if (!data || !copy || !mem_ok_w(m, data, copy)) {
			result = -50;
		} else {
			memcpy(mem_ptr(m, data), frame->data, copy);
			result = copy == frame->len ? 0 : -3101;
		}
	}
	mem_w16(m, pb + 36, frame ? frame->len : 0);
	mem_w16(m, pb + 16, (uint16_t)result);
	return pb;
}

static void enet_cancel(struct net *n, int type)
{
	for (unsigned i = 0; i < n->mace.reads; i++)
		if (type < 0 || n->mace.read[i].type == type)
			n->mace.read[i].cancelled = true;
}

static int enet_queue_read(struct net *n, uint32_t pb, uint16_t type)
{
	struct mem *m = n->mem;
	if (mem_r16(m, pb + 34) < 14)
		return -3101;
	if (!mem_r32(m, pb + 30) || (mem_r16(m, pb + 6) & 0x200))
		return -50; /* immediate requests cannot wait */
	unsigned k = n->mace.reads;
	if (k == sizeof n->mace.read / sizeof n->mace.read[0])
		return -108;
	for (unsigned j = 0; j < k; j++)
		if (n->mace.read[j].pb == pb)
			return -50;
	n->mace.read[k].pb = pb;
	n->mace.read[k].type = type;
	n->mace.read[k].cancelled = false;
	n->mace.reads++;
	return 1; /* in progress: unlink from the DCE without IODone */
}

static int enet_control(struct net *n, uint32_t pb)
{
	struct mem *m = n->mem;
	if (!pb || !mem_ok(m, pb, 38, MEM_RW))
		return -50;
	unsigned code = mem_r16(m, pb + 26), type = mem_r16(m, pb + 28);
	uint32_t p = mem_r32(m, pb + 30);
	if (n->log)
		printf("net: .ENET0 control %u type %04x data %08x\n", code, type, p);
	switch (code) {
	case 1: /* KillIO */
		enet_cancel(n, -1);
		return 0;
	case 245: case 246: case 253: /* multicast, ESetGeneral */
		return 0;
	case 247: case 248: case 250: { /* EAttachPH / EDetachPH / ERead */
		int slot = -1;
		for (int i = 0; i < 16; i++) {
			if (!n->mace.protocol[i].attached)
				slot = i;
			else if (n->mace.protocol[i].type == type) {
				if (code == 247)
					return -94;
				if (code == 250)
					return n->mace.protocol[i].handler ? -94 : enet_queue_read(n, pb, type);
				n->mace.protocol[i].attached = false;
				enet_cancel(n, type);
				return 0;
			}
		}
		if (slot < 0 || code != 247)
			return -94;
		n->mace.protocol[slot].attached = true;
		n->mace.protocol[slot].type = type;
		n->mace.protocol[slot].handler = p;
		return 0;
	}
	case 249: { /* EWrite: a terminated list of (byte count, address) pairs */
		uint8_t frame[NET_FRAME_MAX];
		size_t len = 0;
		while (p && mem_ok(m, p, 2, MEM_R)) {
			unsigned size = mem_r16(m, p);
			if (!size) {
				if (len < 14 || !(n->mace.reg[MACE_MACCC] & 2))
					return -92;
				memcpy(frame + 6, n->mace.address, 6);
				transmit(n, frame, len);
				return 0;
			}
			if (size > sizeof frame - len || !mem_ok(m, p, 6, MEM_R))
				return -92;
			uint32_t data = mem_r32(m, p + 2);
			if (!data || !mem_ok(m, data, size, MEM_R))
				return -92;
			memcpy(frame + len, mem_ptr(m, data), size);
			len += size;
			p += 6;
		}
		return -92;
	}
	case 251: /* ERdCancel: ePointer names the outstanding ERead PB */
		for (unsigned i = 0; i < n->mace.reads; i++) {
			if (n->mace.read[i].pb == p && !n->mace.read[i].cancelled) {
				n->mace.read[i].cancelled = true;
				return 0;
			}
		}
		return -1102;
	case 252: { /* EGetInfo */
		unsigned size = mem_r16(m, pb + 34);
		if (size > 78)
			size = 78;
		if (!p || size < 6 || !mem_ok_w(m, p, size) || !mem_ok_w(m, pb + 36, 2))
			return -50;
		memset(mem_ptr(m, p), 0, size);
		memcpy(mem_ptr(m, p), n->mace.address, 6);
		mem_w16(m, pb + 36, (uint16_t)size);
		return 0;
	}
	default: return -17;
	}
}

static uint32_t enet_receive(struct net *n)
{
	while (n->count && (n->mace.reg[MACE_MACCC] & 1)) {
		const struct net_frame *f = &n->queue[n->head];
		n->head = (n->head + 1) % NET_QUEUE;
		n->count--;
		unsigned type = be16(f->data + 12);
		unsigned protocol = type <= 1500 ? 0 : type;
		for (int i = 0; i < 16; i++) {
			if (!n->mace.protocol[i].attached || n->mace.protocol[i].type != protocol)
				continue;
			uint32_t handler = n->mace.protocol[i].handler;
			if (handler) {
				mem_load(n->mem, BOOTINFO_ENET + ENET_FRAME, f->data, f->len);
				mem_w16(n->mem, BOOTINFO_ENET + ENET_LENGTH, f->len - 14);
			} else {
				unsigned j = 0;
				while (j < n->mace.reads && (n->mace.read[j].type != protocol || n->mace.read[j].cancelled))
					j++;
				if (j == n->mace.reads)
					break;
				uint32_t pb = enet_finish_read(n, j, f);
				if (!pb)
					break;
				mem_w32(n->mem, BOOTINFO_ENET + ENET_DONE_PB, pb);
				handler = BOOTINFO_ENET + ENET_COMPLETE;
			}
			n->received++;
			n->bytes_received += f->len;
			return handler;
		}
		n->dropped++;
	}
	return 0;
}

static uint32_t mace_read(void *ctx, uint32_t offset, unsigned size)
{
	struct net *n = ctx;
	if (offset == 0x800 && size == 2)
		return (uint16_t)n->mace.result;
	if (offset == 0x804 && size == 4)
		return enet_receive(n);
	if (offset == 0x808 && size == 4) {
		for (unsigned i = 0; i < n->mace.reads; ) {
			if (n->mace.read[i].cancelled) {
				uint32_t pb = enet_finish_read(n, i, NULL);
				if (pb)
					return pb;
			} else {
				i++;
			}
		}
		return 0;
	}
	if (size != 1 || offset >= 512 || (offset & 15))
		return 0;
	unsigned reg = offset >> 4;
	if (reg == MACE_PADR) {
		uint8_t value = n->mace.address[n->mace.index];
		n->mace.index = (n->mace.index + 1) % 6;
		return value;
	}
	return n->mace.reg[reg];
}

static void mace_write(void *ctx, uint32_t offset, unsigned size, uint32_t value)
{
	struct net *n = ctx;
	if (offset == 0x800 && size == 4) {
		n->mace.result = (int16_t)enet_control(n, value);
		return;
	}
	if (size != 1 || offset >= 512 || (offset & 15))
		return;
	unsigned reg = offset >> 4;
	if (n->log)
		printf("net: MACE reg %u = %02x\n", reg, value);
	if (reg == MACE_BIUCC && (value & 1)) {
		enet_cancel(n, -1);
		memset(n->mace.protocol, 0, sizeof n->mace.protocol);
		memset(n->mace.reg, 0, sizeof n->mace.reg);
		n->mace.reg[16] = 0x41;
		n->mace.reg[17] = 0x09;
		n->mace.index = 0;
		memcpy(n->mace.address, n->mac, 6);
	} else if (reg == MACE_IAC) {
		n->mace.index = 0;
		n->mace.reg[reg] = value & 0x7f;
	} else if (reg == MACE_PADR) {
		n->mace.address[n->mace.index] = value;
		n->mace.index = (n->mace.index + 1) % 6;
	} else {
		n->mace.reg[reg] = value;
		if (reg == MACE_MACCC && !(value & 1))
			enet_cancel(n, -1);
	}
}

const struct mmio_ops mace_mmio_ops = { mace_read, mace_write };

/* System 7.1.2's enabler leaves the LAP Manager at -1. Network checks
 * for nil, but Chooser checks for -1 and calls through nil + 2. Supply
 * an unavailable result at both entry points once Finder has started.
 * Leave any installed LAP Manager (including EtherTalk) alone. */
void net_classic_finder(struct net *n)
{
	struct mem *m = n->mem;
	if (n->mace.classic && n->mace.installed && mem_r32(m, 0xB18) == UINT32_MAX && mem_ok_w(m, 0xB18, 4))
		mem_w32(m, 0xB18, BOOTINFO_ENET + ENET_NO_LAP);
}

void net_install_enet(struct net *n)
{
	struct mem *m = n->mem;
	uint32_t sys = mem_r32(m, 0xA54); /* SysMapHndl: wait for the System file */
	if (n->mace.installed || !sys || !mem_ok(m, sys, 4, MEM_R))
		return;
	uint32_t map = mem_r32(m, sys);
	if (!map || !mem_ok(m, map, 28, MEM_R) || mem_r16(m, map + 20) != 2 || mem_r16(m, map + 24) != 28)
		return;
	/* GetNamedResource: answer just 'DRVR' .ENET0, chain to the original otherwise.
	 * Install at the first lookup, using a free unit table slot and _DrvrInstall. */
	const uint32_t trap = 0xE00 + (0xA9A1 & 0x3FF) * 4;
	if (!mem_r32(m, trap) || !mem_ok_w(m, trap, 4) || !mem_ok_w(m, BOOTINFO_ENET, MEM_PAGE_SIZE))
		return;
	_Static_assert(BOOTINFO_ENET == 0xFF852000 && MACIO_ENET == 0x81091000, "68k Ethernet addresses");
	static const uint16_t code[] = {
		[0x10 / 2] = 0x0CAF, 0x4452, 0x5652, 8, 0x6628,     /* cmpi.l #'DRVR',8(sp); bne chain */
		0x206F, 4, 0x0C90, 0x062E, 0x454E, 0x661C,          /* name: length 6 and .EN */
		0x0CA8, 0x4E45, 0x5430, 3, 0x6612, 0x6100, 0x001E, /* ... NET0; bsr install */
		0x2F7C, 0xFF85, 0x2004, 12, 0x205F, 0x508F, 0x4ED0, /* result handle; pop args and return */
		0x4EF9,                                            /* chain: jmp original GetNamedResource */
		[0x50 / 2] = 0x48E7, 0xC0C0, 0x4A39, 0xFF85, 0x2008, 0x6644, /* save; installed already? */
		0x2078, 0x011C, 0x3038, 0x01D2,                     /* UTableBase, UnitNtryCnt */
		0x5340, 0x0C40, 32, 0x6534, 0x4AB0, 0x0400, 0x66F2, /* scan backwards for an empty slot */
		0x3F00, 0x4640, 0x207C, 0xFF85, 0x2100, 0xA03D,    /* D0 = ~unit, A0 = driver; DrvrInstall */
		0x321F, 0x4A40, 0x661C, 0x2078, 0x011C, 0x2070, 0x1400, 0x2050, /* dereference the new DCE */
		0x20BC, 0xFF85, 0x2100, 0x317C, 0x4400, 4,         /* resident driver pointer and flags */
		0x50F9, 0xFF85, 0x2008, 0x4CDF, 0x0303, 0x4E75,    /* installed; restore; rts */
		/* MacTCP and EtherTalk can open .ENET0 directly on a later boot,
		 * without the control panel's earlier GetNamedResource probe. */
		[0xB0 / 2] = 0x2F00, 0x2F09, 0x2268, 18, 0x2009, 0x6716, /* save D0/A1; ioNamePtr */
		0x0C91, 0x062E, 0x454E, 0x660E, 0x0CA9, 0x4E45, 0x5430, 3, 0x6604,
		0x6100, 0xFF80, 0x225F, 0x201F, 0x4EF9,           /* bsr install; restore; jmp Open */
		[ENET_DRIVER / 2] = 0x4400, 0, 0, 0, 0x20, 0x50, 0x50, 0x50, 0x70,
		0x062E, 0x454E, 0x4554, 0x3000, 0x0100, 0x8000, 0,
		/* Open: reset and enable the MAC, then VInstall. */
		0x13FC, 1, 0x8109, 0x10B0, 0x13FC, 3, 0x8109, 0x10D0,
		0x41F9, 0xFF85, 0x2220, 0x317C, 1, 10, 0xA033, 0x4E75,
		[0x150 / 2] = 0x6000, ENET_CONTROL - 0x152,
		/* Close: disable the MAC and VRemove. */
		[0x170 / 2] = 0x4239, 0x8109, 0x10D0, 0x41F9, 0xFF85, 0x2220, 0xA034,
		0x6100, 0x0720, 0x7000, 0x4E75,                 /* finish cancelled reads */
		/* VBL: protocol handler gets type in D0, count in D1, packet at A0,
		 * header ending at A3 and the two read routines at A4 and A4+2. */
		[0x190 / 2] = 0x317C, 1, 10, 0x48E7, 0xFFFE, 0x7E07, /* rearm, save, up to eight frames */
		0x2039, 0x8109, 0x1804, 0x672C, 0x2A40,            /* receive; beq restore; handler in A5 */
		0x41F9, 0xFF85, 0x2240, 0x47E8, 14, 0x49F9, 0xFF85, 0x21E0,
		0x7000, 0x3028, 12, 0x7200, 0x3239, 0xFF85, 0x2230, 0x204B,
		0x3F07, 0x4E95, 0x3E1F, 0x51CF, 0xFFCE, 0x4CDF, 0x7FFF, 0x4E75,
		/* ReadPacket and ReadRest: A0 -> A3, D1 available, D3 requested. */
		[0x1E0 / 2] = 0x600C, 0x3003, 0x9041, 0x6114, 0x3600, 0x7000, 0x4E75,
		0xB243, 0x6506, 0x6108, 0x7000, 0x4E75, 0x70A4, 0x4E75,
		0x4A43, 0x670C, 0x4A41, 0x6708, 0x16D8, 0x5341, 0x5343, 0x66F4, 0x4E75,
		/* Control. Mask interrupts across the PB exchange and DCE queue changes.
		 * A queued ERead leaves ioResult = 1 until a packet or cancellation. */
		[ENET_CONTROL / 2] = 0x40E7, 0x007C, 0x0700, 0x23C8, 0x8109, 0x1800, 0x3039, 0x8109, 0x1800,
		0x0C40, 1, 0x6716, 0x46DF, 0x6100, 0x0044,        /* pending? else restore SR, drain cancellations */
		0x0828, 1, 6, 0x6606, 0x2478, 0x08FC, 0x4ED2, 0x4E75, /* IODone unless immediate */
		0x08A9, 7, 5, 0x2350, 8, 0x6604, 0x42A9, 12,     /* clear busy; advance qHead and clear qTail if empty */
		0x4290, 0x2029, 8, 0x670E, 0x08E9, 7, 5,         /* clear qLink; another PB? mark busy */
		0x46DF, 0x2040, 0x6000, 0xFFAE, 0x46DF, 0x7000, 0x4E75, /* run it or return noErr */
		[0x8A0 / 2] = 0x48E7, 0xFFFE, 0x2039, 0x8109, 0x1808, /* next cancelled PB */
		0x6706, 0x2040, 0x6116, 0x60F2, 0x4CDF, 0x7FFF, 0x4E75,
		[ENET_COMPLETE / 2] = 0x2079, 0xFF85, 0x28F0,     /* received ERead: PB in A0 */
		0x2228, 12, 0x6708, 0x2241, 0x3028, 16, 0x4E91, 0x4E75, /* ioCompletion(A0, D0 = ioResult) */
	};
	for (size_t i = 0; i < sizeof code / 2; i++)
		mem_w16(m, BOOTINFO_ENET + 2 * i, code[i]);
	mem_w32(m, BOOTINFO_ENET + 4, BOOTINFO_ENET + ENET_DRIVER);
	mem_w32(m, BOOTINFO_ENET + 0x44, mem_r32(m, trap));
	mem_w16(m, BOOTINFO_ENET + ENET_TASK + 4, 1);
	mem_w32(m, BOOTINFO_ENET + ENET_TASK + 6, BOOTINFO_ENET + 0x190);
	mem_w32(m, trap, BOOTINFO_ENET + 0x10);
	if (n->mace.classic) {
		mem_w32(m, BOOTINFO_ENET + ENET_NO_LAP, 0x70FF70FF); /* moveq #-1,d0 at +0 and +2 */
		mem_w16(m, BOOTINFO_ENET + ENET_NO_LAP + 4, 0x4E75); /* rts */
	}
	if (n->mace.classic && mem_r32(m, 0x400)) {
		mem_w32(m, BOOTINFO_ENET + 0xD8, mem_r32(m, 0x400));
		mem_w32(m, 0x400, BOOTINFO_ENET + 0xB0);
	}
	if (n->mace.ethertalk && mem_r32(m, 0x1480)) {
		/* The 7.1.2 enabler overrides 'lmgr' 0 with a stub returning -1.
		 * For this lookup alone start the resource chain at the System map,
		 * so the guest runs its own LAP Manager. Restore both map globals
		 * before returning. No changes to either resource fork. */
		static const uint16_t lap[] = {
			0x0CAF, 0x6C6D, 0x6772, 6, 0x664E, 0x4A6F, 4, 0x6648, /* type 'lmgr', id 0? */
			0x2F38, 0x0A50, 0x21F8, 0x0A54, 0x0A50, /* save TopMapHndl; use SysMapHndl */
			0x3F38, 0x0A5A, 0x31F8, 0x0A58, 0x0A5A, /* save CurMap; use SysMap */
			0x598F, 0x2F3C, 0x6C6D, 0x6772, 0x4267, 0x4EB9, 0, 0, /* call GetResource */
			0x2F5F, 16, 0x31DF, 0x0A5A, 0x21DF, 0x0A50, /* copy result and restore */
			0x0CB8, 0xFF85, 0x2900, 0x1480, 0x6608, /* still our trap? */
			0x21FC, 0xFF85, 0x2960, 0x1480,         /* switch to the cache flush below */
			0x205F, 0x5C8F, 0x4ED0, 0x4EF9, 0, 0, /* return or chain */
			/* After a restart the ROM can reuse the released lmgr's address
			 * for the menu bar definition. Its 68k emulator still executes
			 * old code there. Flush once on the first MBDF lookup and leave
			 * the original GetResource in place. */
			[0x60 / 2] = 0x0CAF, 0x4D42, 0x4446, 6, 0x661C,
			0x0CB8, 0xFF85, 0x2960, 0x1480, 0x6608,
			0x21FC, 0, 0, 0x1480,                   /* restore GetResource */
			0x48E7, 0xFFFE, 0xA0BD, 0x4CDF, 0x7FFF, /* save; FlushCodeCache; restore */
			0x4EF9, 0, 0,
		};
		uint32_t at = BOOTINFO_ENET + 0x900;
		for (size_t i = 0; i < sizeof lap / 2; i++)
			mem_w16(m, at + 2 * i, lap[i]);
		mem_w32(m, at + 0x30, mem_r32(m, 0x1480));
		mem_w32(m, at + 0x5A, mem_r32(m, 0x1480));
		mem_w32(m, at + 0x76, mem_r32(m, 0x1480));
		mem_w32(m, at + 0x88, mem_r32(m, 0x1480));
		mem_w32(m, 0x1480, at);
	}
	n->mace.installed = true;
}

/*
 * Receiving: lanLib's initialization installs an interrupt handler for the
 * receive DMA channel in the Ethernet node's interrupt set (driver-ist), and
 * a frame from the host pulses that interrupt (`kick`). The handler queues a
 * secondary interrupt handler, which hands each queued frame to the driver's
 * receive routine. Without an interrupt set, a timer polls instead: every
 * NET_POLL_FAST_MS while there has been traffic in the last second, and
 * every NET_POLL_SLOW_MS otherwise.
 */
#define NET_POLL_FAST_MS 2u
#define NET_POLL_SLOW_MS 10u

static void arm_timer(struct net *n, struct ndrv_call *c, uint32_t x)
{
	bool busy = c->tb - n->traffic_tb < n->timebase_hz;
	uint64_t ms = busy ? NET_POLL_FAST_MS : NET_POLL_SLOW_MS;
	mem_w64(n->mem, x + X_EXPIRATION, c->tb + n->timebase_hz * ms / 1000);
	ndrv_set_state(c, 0, S_TIMER);
	ndrv_callout(c, ndrv_import(c, &n->layout, IMP_SET_TIMER), x + X_EXPIRATION, c->toc + n->layout.entry[L_TIMER],
		     0, x + X_TIMER_ID);
}

/* Each queued frame to the driver's receive routine; then the timer again, if it's polling */
static void receive_step(struct net *n, struct ndrv_call *c, uint32_t x)
{
	struct mem *m = n->mem;
	uint32_t receive = mem_r32(m, x + X_EXPORTED);
	if (!n->ready) {                /* shut down: the timer stops */
		ndrv_finish(c, 0);
		return;
	}
	while (n->count) {
		struct net_frame *f = &n->queue[n->head];
		n->head = (n->head + 1) % NET_QUEUE;
		n->count--;
		if (!receive || !mem_ok(m, receive, 8, MEM_R)) {
			n->dropped++;
			continue;
		}
		memcpy(mem_ptr(m, x + X_RX_BUF), f->data, f->len);
		memset(mem_ptr(m, x + X_RX_BUF + f->len), 0, 4);       /* (a frame check sequence) */
		mem_w32(m, x + X_RX_DESC, x + X_RX_BUF);
		mem_w32(m, x + X_RX_DESC + 4, 0);
		mem_w32(m, x + X_RX_DESC + 8, f->len + 4u);
		mem_w32(m, x + X_RX_DESC + 12, 0);
		n->received++;
		n->bytes_received += f->len;
		n->traffic_tb = c->tb;
		ndrv_set_state(c, 0, S_RECEIVING);
		ndrv_callout(c, receive, x + X_RX_DESC, 0, 0, 0);
		return;
	}
	if (n->irq)
		ndrv_finish(c, 0);
	else
		arm_timer(n, c, x);
}

/*
 * Setting up the receive interrupt, after each callout (or polling, if that
 * fails). The receive DMA channel's member is the set's last: the node's
 * interrupts are the MAC's and the transmit and receive channels', in that
 * order, and Blue's set has just the last (bootinfo.c). Mac OS leaves the
 * size as it was, so the last entry is the last that isn't empty.
 */
static void interrupt_step(struct net *n, struct ndrv_call *c, uint32_t x)
{
	struct mem *m = n->mem;
	uint32_t ist = x + X_IST;
	for (unsigned k = 1; k < 3; k++)
		if (mem_r32(m, x + X_IST + 8 * k))
			ist = x + X_IST + 8 * k;
	uint32_t set = mem_r32(m, ist), member = mem_r32(m, ist + 4);
	uint32_t status = c->arg[0];

	switch (ndrv_state(c, 0)) {
	case S_IST:
		if (status || !set)
			break;
		ndrv_set_state(c, 0, S_FUNCTIONS);
		ndrv_callout(c, ndrv_import(c, &n->layout, IMP_GET_INT), set, member, x + X_FUNCS, x + X_FUNCS + 4);
		c->out[4] = x + X_FUNCS + 8;
		c->out[5] = x + X_FUNCS + 12;
		return;
	case S_FUNCTIONS:               /* ours, keeping the set's refCon, enabler and disabler */
		if (status)
			break;
		ndrv_set_state(c, 0, S_INSTALL);
		ndrv_callout(c, ndrv_import(c, &n->layout, IMP_INSTALL_INT), set, member, mem_r32(m, x + X_FUNCS),
			     c->toc + n->layout.entry[L_INTERRUPT]);
		c->out[4] = mem_r32(m, x + X_FUNCS + 8);
		c->out[5] = mem_r32(m, x + X_FUNCS + 12);
		return;
	case S_INSTALL:
		if (status)
			break;
		if (n->log)
			printf("net: receiving by interrupt\n");
		n->irq = true;
		n->kick = n->count > 0;
		if (!mem_r32(m, x + X_FUNCS + 8)) {
			ndrv_finish(c, 1);
			return;
		}
		ndrv_set_state(c, 0, S_ENABLE);
		ndrv_callout(c, mem_r32(m, x + X_FUNCS + 8), set, member, mem_r32(m, x + X_FUNCS), 0);
		return;
	default:                        /* S_ENABLE */
		ndrv_finish(c, 1);
		return;
	}
	if (n->log)
		printf("net: no receive interrupt (step %u, status %d): polling\n", ndrv_state(c, 0), (int32_t)status);
	arm_timer(n, c, x);
}

void net_call(struct net *n, struct ndrv_call *c)
{
	struct mem *m = n->mem;
	const uint32_t *a = c->arg;
	uint32_t x = c->toc + n->layout.extra;

	if (c->entry == NDRV_ENTRY_RESUME) {
		switch (ndrv_state(c, 0)) {
		case S_RECEIVING:                       /* the receive routine returned: the next frame */
			receive_step(n, c, x);
			return;
		case S_TIMER:                           /* SetInterruptTimer returned */
			ndrv_finish(c, ndrv_state(c, 1) == L_TIMER ? 0 : 1);
			return;
		case S_QUEUED:                          /* the interrupt is handled (kIsrIsComplete) */
			if (a[0])
				n->queued = false;
			ndrv_finish(c, 0);
			return;
		default:
			interrupt_step(n, c, x);
			return;
		}
	}
	if (n->log && c->entry != L_WRITE && c->entry < L_TIMER)
		printf("net: lanLib %u(%08x %08x %08x %08x)\n", c->entry, a[0], a[1], a[2], a[3]);
	ndrv_set_state(c, 1, c->entry);
	switch (c->entry) {
	case L_INIT: case L_HAL_INIT:
		for (unsigned k = 1; k <= 4; k++)       /* (word 0 is the driver's) */
			mem_w32(m, x + X_EXPORTED + 4 * k, c->toc + n->layout.entry[L_RESTART + k - 1]);
		if (n->ready || n->irq) {               /* (the interrupt handler stays installed) */
			n->ready = true;
			ndrv_finish(c, 1);
			return;
		}
		n->ready = true;
		if (c->entry == L_INIT && mem_ok(m, a[0], 16, MEM_R)) {        /* (the node's RegEntryID) */
			mem_w32(m, x + X_IST_SIZE, 24);
			memset(mem_ptr(m, x + X_IST), 0, 24);
			ndrv_set_state(c, 0, S_IST);
			ndrv_callout(c, ndrv_import(c, &n->layout, IMP_PROPERTY_GET), a[0], x + X_IST_NAME, x + X_IST,
				     x + X_IST_SIZE);
			return;
		}
		arm_timer(n, c, x);
		return;
	case L_GET_ADDR:
		if (mem_ok(m, a[0], 6, MEM_W))
			memcpy(mem_ptr(m, a[0]), n->mac, 6);
		ndrv_finish(c, 0);
		return;
	case L_WRITE: {
		uint32_t len = a[1] & 0xFFFF;
		if (len >= 14 && len <= NET_FRAME_MAX && mem_ok(m, a[0], len, MEM_R)) {
			n->traffic_tb = c->tb;
			uint8_t frame[NET_FRAME_MAX];
			memcpy(frame, mem_ptr(m, a[0]), len);
			transmit(n, frame, len);
		}
		ndrv_finish(c, 0);
		return;
	}
	case L_LINK:                    /* request 1: the modes we have (10/100, half/full duplex) */
		if (mem_ok(m, a[0], 12, MEM_W) && mem_r32(m, a[0]) == 1) {
			mem_w32(m, a[0] + 4, 0xF);
			mem_w32(m, a[0] + 8, 0xF);
		}
		ndrv_finish(c, 0);
		return;
	case L_CONTROL: case L_HAL_SHUTDOWN:
		n->ready = false;
		ndrv_finish(c, 0);
		return;
	case L_TIMER:
		receive_step(n, c, x);
		return;
	case L_INTERRUPT:               /* (at hardware interrupt level) */
		if (n->queued) {
			ndrv_finish(c, 0);
			return;
		}
		n->queued = true;
		ndrv_set_state(c, 0, S_QUEUED);
		ndrv_callout(c, ndrv_import(c, &n->layout, IMP_QUEUE_SECONDARY), c->toc + n->layout.entry[L_RECEIVE], 0, 0, 0);
		return;
	case L_RECEIVE:
		n->queued = false;
		receive_step(n, c, x);
		return;
	default:                        /* restarting, filters: nothing to do */
		ndrv_finish(c, 0);
		return;
	}
}

/* ---- the host side: libslirp ------------------------------------------------------ */

/* libslirp's API (libslirp.h, version 1 of its configuration) */
struct slirp_config {
	uint32_t version;
	int restricted;
	bool in_enabled;
	struct in_addr vnetwork, vnetmask, vhost;
	bool in6_enabled;
	struct in6_addr vprefix_addr6;
	uint8_t vprefix_len;
	struct in6_addr vhost6;
	const char *vhostname, *tftp_server_name, *tftp_path, *bootfile;
	struct in_addr vdhcp_start, vnameserver;
	struct in6_addr vnameserver6;
	const char **vdnssearch;
	const char *vdomainname;
	size_t if_mtu, if_mru;
	bool disable_host_loopback, enable_emu;
};

typedef void (*slirp_timer_cb)(void *opaque);

struct slirp_cb {
	ssize_t (*send_packet)(const void *buf, size_t len, void *opaque);
	void (*guest_error)(const char *msg, void *opaque);
	int64_t (*clock_get_ns)(void *opaque);
	void *(*timer_new)(slirp_timer_cb cb, void *cb_opaque, void *opaque);
	void (*timer_free)(void *timer, void *opaque);
	void (*timer_mod)(void *timer, int64_t expire_ms, void *opaque);
	void (*register_poll_fd)(int fd, void *opaque);
	void (*unregister_poll_fd)(int fd, void *opaque);
	void (*notify)(void *opaque);
};

enum { SLIRP_POLL_IN = 1, SLIRP_POLL_OUT = 2, SLIRP_POLL_PRI = 4, SLIRP_POLL_ERR = 8, SLIRP_POLL_HUP = 16 };

#define MAX_TIMERS 8
#define MAX_FDS 256

struct net_timer {
	bool used, armed;
	int64_t expire_ms;
	slirp_timer_cb cb;
	void *cb_opaque;
};

struct net_backend {
	struct net *net;
	int packet_fd;                  /* bridged: the interface's packet socket (then there's no libslirp) */
	void *lib, *slirp;
	void *(*slirp_new)(const struct slirp_config *, const struct slirp_cb *, void *);
	void (*slirp_input)(void *, const uint8_t *, int);
	void (*pollfds_fill)(void *, uint32_t *, int (*)(int, int, void *), void *);
	void (*pollfds_poll)(void *, int, int (*)(int, void *), void *);
	void (*slirp_cleanup)(void *);
	int (*slirp_add_hostfwd)(void *, int, struct in_addr, int, struct in_addr, int);
	int (*slirp_remove_hostfwd)(void *, int, struct in_addr, int);
	int (*slirp_add_guestfwd)(void *, ssize_t (*)(const void *, size_t, void *), void *, struct in_addr *, int);
	int (*slirp_remove_guestfwd)(void *, struct in_addr, int);
	size_t (*slirp_socket_can_recv)(void *, struct in_addr, int);
	void (*slirp_socket_recv)(void *, struct in_addr, int, const uint8_t *, int);
	struct net_forward forward[NET_MAX_FORWARDS];   /* the ones in place */
	unsigned forwards;
	struct net_service_slot {
		struct net_service service;
		bool used;
		uint8_t out[1024];              /* answers waiting for room */
		unsigned out_len;
	} services[NET_MAX_SERVICES];
	struct slirp_cb cb;
	struct net_timer timers[MAX_TIMERS];
	struct pollfd fds[MAX_FDS];
	unsigned nfds;
};

static int64_t clock_ns(void *opaque)
{
	(void)opaque;
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

static ssize_t cb_send_packet(const void *buf, size_t len, void *opaque)
{
	struct net_backend *b = opaque;
	net_input(b->net, buf, len);
	return (ssize_t)len;
}

static void cb_guest_error(const char *msg, void *opaque)
{
	(void)opaque;
	fprintf(stderr, "net: %s\n", msg);
}

static void *cb_timer_new(slirp_timer_cb cb, void *cb_opaque, void *opaque)
{
	struct net_backend *b = opaque;
	for (unsigned k = 0; k < MAX_TIMERS; k++)
		if (!b->timers[k].used) {
			b->timers[k] = (struct net_timer){ true, false, 0, cb, cb_opaque };
			return &b->timers[k];
		}
	return NULL;
}

static void cb_timer_free(void *timer, void *opaque)
{
	(void)opaque;
	if (timer)
		((struct net_timer *)timer)->used = false;
}

static void cb_timer_mod(void *timer, int64_t expire_ms, void *opaque)
{
	(void)opaque;
	if (timer) {
		((struct net_timer *)timer)->expire_ms = expire_ms;
		((struct net_timer *)timer)->armed = true;
	}
}

static void cb_poll_fd(int fd, void *opaque)
{
	(void)fd;
	(void)opaque;
}

static void cb_notify(void *opaque)
{
	(void)opaque;
}

static int cb_add_poll(int fd, int events, void *opaque)
{
	struct net_backend *b = opaque;
	if (b->nfds == MAX_FDS)
		return -1;
	short ev = 0;
	if (events & SLIRP_POLL_IN)
		ev |= POLLIN;
	if (events & SLIRP_POLL_OUT)
		ev |= POLLOUT;
	if (events & SLIRP_POLL_PRI)
		ev |= POLLPRI;
	b->fds[b->nfds] = (struct pollfd){ .fd = fd, .events = ev };
	return (int)b->nfds++;
}

static int cb_get_revents(int idx, void *opaque)
{
	struct net_backend *b = opaque;
	if (idx < 0 || (unsigned)idx >= b->nfds)
		return 0;
	short r = b->fds[idx].revents;
	return (r & POLLIN ? SLIRP_POLL_IN : 0) | (r & POLLOUT ? SLIRP_POLL_OUT : 0) |
	       (r & POLLPRI ? SLIRP_POLL_PRI : 0) | (r & POLLERR ? SLIRP_POLL_ERR : 0) |
	       (r & POLLHUP ? SLIRP_POLL_HUP : 0);
}

static void backend_send(struct net_backend *b, const uint8_t *frame, size_t len)
{
	if (b->lib)
		b->slirp_input(b->slirp, frame, (int)len);
	else if (send(b->packet_fd, frame, len, 0) < 0)
		b->net->dropped++;
}

/* ---- the host side: bridged to an interface (Linux) ---------------------------------------- */

#ifdef __linux__
/* Whether the interface has a cable in (its link is up) */
static bool carrier(const char *ifname)
{
	char path[64], c = '0';
	snprintf(path, sizeof path, "/sys/class/net/%s/carrier", ifname);
	FILE *f = fopen(path, "r");
	if (f) {
		if (fread(&c, 1, 1, f) != 1)
			c = '0';
		fclose(f);
	}
	return c == '1';
}

/* The first wired interface (a device's, not Wi-Fi), with a cable in if `linked`, into `name`; false if none */
static bool first_wired(char name[IF_NAMESIZE], bool linked)
{
	DIR *dir = opendir("/sys/class/net");
	struct dirent *e;
	bool found = false;
	while (dir && !found && (e = readdir(dir))) {
		char path[300];
		struct stat st;
		if (e->d_name[0] == '.' || strlen(e->d_name) >= IF_NAMESIZE)
			continue;
		snprintf(path, sizeof path, "/sys/class/net/%s/device", e->d_name);
		bool device = stat(path, &st) == 0;
		snprintf(path, sizeof path, "/sys/class/net/%s/wireless", e->d_name);
		if (device && stat(path, &st) != 0 && (!linked || carrier(e->d_name))) {
			snprintf(name, IF_NAMESIZE, "%s", e->d_name);
			found = true;
		}
	}
	if (dir)
		closedir(dir);
	return found;
}

/* The guest's address: the interface's, made locally administered (and not the interface's own) */
static void guest_mac(struct net *n, const uint8_t *host)
{
	memcpy(n->mac, host, 6);
	n->mac[0] = (uint8_t)((host[0] | 0x02) & ~0x01);
	if (n->mac[0] == host[0])
		n->mac[5] ^= 0x01;
}

/*
 * A wired interface whose link isn't up (yet) for `auto` to wait for: brought up if it's down, so that
 * its link comes up if a cable's in, and the guest's address made from its
 */
static bool bridge_pending(struct net *n)
{
	char ifname[IF_NAMESIZE];
	if (!first_wired(ifname, false))
		return false;
	int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	struct ifreq ifr = { 0 };
	snprintf(ifr.ifr_name, sizeof ifr.ifr_name, "%s", ifname);
	bool ok = fd >= 0 && !ioctl(fd, SIOCGIFHWADDR, &ifr);
	if (ok)
		guest_mac(n, (const uint8_t *)ifr.ifr_hwaddr.sa_data);
	if (ok && !ioctl(fd, SIOCGIFFLAGS, &ifr) && !(ifr.ifr_flags & IFF_UP)) {
		ifr.ifr_flags |= IFF_UP;
		if (ioctl(fd, SIOCSIFFLAGS, &ifr))
			fprintf(stderr, "net: %s is down, and can't be brought up (%s)\n", ifname, strerror(errno));
	}
	if (fd >= 0)
		close(fd);
	if (ok) {
		snprintf(n->pending, sizeof n->pending, "%s", ifname);
		n->pending_until_ns = clock_ns(NULL) + NET_LINK_WAIT_NS;
	}
	return ok;
}

static bool bridge_start(struct net *n, const char *want, char *why, size_t size)
{
	char ifname[IF_NAMESIZE];
	if (strcmp(want, "auto") == 0) {
		if (!first_wired(ifname, true)) {
			snprintf(why, size, "no wired interface has a cable in");
			return false;
		}
	} else if (strlen(want) >= IF_NAMESIZE) {
		snprintf(why, size, "there's no interface %s", want);
		return false;
	} else {
		snprintf(ifname, sizeof ifname, "%s", want);
	}
	unsigned index = if_nametoindex(ifname);
	if (!index) {
		snprintf(why, size, "there's no interface %s", ifname);
		return false;
	}
	if (!carrier(ifname)) {
		snprintf(why, size, "%s has no cable in (or isn't up)", ifname);
		return false;
	}
	int fd = socket(AF_PACKET, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, htons(ETH_P_ALL));
	if (fd < 0) {
		snprintf(why, size, "%s%s", strerror(errno), errno == EPERM ? " (it takes root, or CAP_NET_RAW)" : "");
		return false;
	}
	struct sockaddr_ll at = { .sll_family = AF_PACKET, .sll_protocol = htons(ETH_P_ALL), .sll_ifindex = (int)index };
	struct packet_mreq promisc = { .mr_ifindex = (int)index, .mr_type = PACKET_MR_PROMISC };
	struct ifreq ifr = { 0 };
	snprintf(ifr.ifr_name, sizeof ifr.ifr_name, "%s", ifname);
	if (bind(fd, (struct sockaddr *)&at, sizeof at) ||
	    setsockopt(fd, SOL_PACKET, PACKET_ADD_MEMBERSHIP, &promisc, sizeof promisc) ||
	    ioctl(fd, SIOCGIFHWADDR, &ifr)) {
		snprintf(why, size, "%s: %s", ifname, strerror(errno));
		close(fd);
		return false;
	}
	guest_mac(n, (const uint8_t *)ifr.ifr_hwaddr.sa_data);
	/*
	 * (the interface's frames merged into bigger ones as they come, GRO, would be more than the guest's
	 * Ethernet takes: the guest gets them as they were)
	 */
	struct ethtool_value gro = { .cmd = ETHTOOL_SGRO, .data = 0 };
	ifr.ifr_data = (void *)&gro;
	if (ioctl(fd, SIOCETHTOOL, &ifr))
		fprintf(stderr, "net: %s's GRO is still on (%s): bigger frames than Ethernet's won't reach Mac OS\n", ifname,
			strerror(errno));
	struct net_backend *b = calloc(1, sizeof *b);
	if (!b) {
		close(fd);
		snprintf(why, size, "out of memory");
		return false;
	}
	b->net = n;
	b->packet_fd = fd;
	n->backend = b;
	snprintf(n->bridged, sizeof n->bridged, "%s", ifname);
	return true;
}

/* The interface's frames for the guest: its own, broadcast and multicast (not the host's outgoing ones) */
static void bridge_poll(struct net_backend *b, int timeout_ms)
{
	struct pollfd p = { .fd = b->packet_fd, .events = POLLIN };
	if (poll(&p, 1, timeout_ms) <= 0)
		return;
	for (unsigned k = 0; k < NET_QUEUE; k++) {
		uint8_t frame[NET_FRAME_MAX];
		struct sockaddr_ll from;
		socklen_t from_len = sizeof from;
		ssize_t len = recvfrom(b->packet_fd, frame, sizeof frame, MSG_TRUNC, (struct sockaddr *)&from, &from_len);
		if (len < 0)
			return;
		if (from.sll_pkttype == PACKET_OUTGOING || len < 14 || (!(frame[0] & 1) && memcmp(frame, b->net->mac, 6)))
			continue;
		net_input(b->net, frame, (size_t)len);  /* (dropped there if it was cut short: more than Ethernet's) */
	}
}
#endif

static struct in_addr ipv4(uint32_t a)
{
	return (struct in_addr){ htonl(a) };
}

static bool nat_start(struct net *n);

bool net_start(struct net *n)
{
	const char *bridge = getenv("BLUE_NET_BRIDGE");
	if (bridge && bridge[0]) {
		char why[200];
#ifdef __linux__
		if (bridge_start(n, bridge, why, sizeof why))
			return true;
		if (!strcmp(bridge, "auto") && bridge_pending(n)) {
			printf("net: %s's link isn't up yet: Ethernet is bridged to it if it is when Mac OS first sends "
			       "(else behind NAT)\n", n->pending);
			return true;
		}
#else
		snprintf(why, sizeof why, "bridging is Linux's only");
#endif
		printf("net: not bridged (%s): behind NAT instead\n", why);
	}
	return nat_start(n);
}

/* As Mac OS sends a frame, with an interface pending: bridged to it if its link is up, else NAT once it's waited */
static void net_decide(struct net *n)
{
#ifdef __linux__
	char why[200];
	if (carrier(n->pending) && bridge_start(n, n->pending, why, sizeof why)) {
		n->pending[0] = '\0';
	} else if (clock_ns(NULL) >= n->pending_until_ns) {
		printf("net: not bridged (%s's link didn't come up): behind NAT instead\n", n->pending);
		n->pending[0] = '\0';
		nat_start(n);
	}
	if (!n->pending[0] && n->started)
		n->started(n, n->started_ctx);
#else
	n->pending[0] = '\0';
#endif
}

static bool nat_start(struct net *n)
{
	struct net_backend *b = calloc(1, sizeof *b);
	if (!b)
		return false;
	b->net = n;
	b->lib = hostlib_open(HOSTLIB_SLIRP);
	if (b->lib) {
		*(void **)&b->slirp_new = dlsym(b->lib, "slirp_new");
		*(void **)&b->slirp_input = dlsym(b->lib, "slirp_input");
		*(void **)&b->pollfds_fill = dlsym(b->lib, "slirp_pollfds_fill_socket");
		if (!b->pollfds_fill)
			*(void **)&b->pollfds_fill = dlsym(b->lib, "slirp_pollfds_fill");
		*(void **)&b->pollfds_poll = dlsym(b->lib, "slirp_pollfds_poll");
		*(void **)&b->slirp_cleanup = dlsym(b->lib, "slirp_cleanup");
		*(void **)&b->slirp_add_hostfwd = dlsym(b->lib, "slirp_add_hostfwd");       /* (both since libslirp 4.0) */
		*(void **)&b->slirp_remove_hostfwd = dlsym(b->lib, "slirp_remove_hostfwd");
		*(void **)&b->slirp_add_guestfwd = dlsym(b->lib, "slirp_add_guestfwd");        /* (services: since 4.0) */
		*(void **)&b->slirp_remove_guestfwd = dlsym(b->lib, "slirp_remove_guestfwd");
		*(void **)&b->slirp_socket_can_recv = dlsym(b->lib, "slirp_socket_can_recv");
		*(void **)&b->slirp_socket_recv = dlsym(b->lib, "slirp_socket_recv");
	}
	if (!b->lib || !b->slirp_new || !b->slirp_input || !b->pollfds_fill || !b->pollfds_poll || !b->slirp_cleanup) {
		fprintf(stderr, "net: libslirp isn't available (%s); the guest's network has nothing behind it\n",
			b->lib ? "missing functions" : dlerror());
		if (b->lib)
			dlclose(b->lib);
		free(b);
		return false;
	}
	b->cb = (struct slirp_cb){
		.send_packet = cb_send_packet,
		.guest_error = cb_guest_error,
		.clock_get_ns = clock_ns,
		.timer_new = cb_timer_new,
		.timer_free = cb_timer_free,
		.timer_mod = cb_timer_mod,
		.register_poll_fd = cb_poll_fd,
		.unregister_poll_fd = cb_poll_fd,
		.notify = cb_notify,
	};
	struct slirp_config cfg = {
		.version = 1,
		.in_enabled = true,
		.vnetwork = ipv4(0x0A000200),           /* 10.0.2.0/24 */
		.vnetmask = ipv4(0xFFFFFF00),
		.vhost = ipv4(0x0A000202),              /* the gateway, 10.0.2.2 */
		.vhostname = "blue",
		.vdhcp_start = ipv4(0x0A00020F),        /* the guest, 10.0.2.15 */
		.vnameserver = ipv4(0x0A000203),        /* DNS, 10.0.2.3 */
	};
	b->slirp = b->slirp_new(&cfg, &b->cb, b);
	if (!b->slirp) {
		fprintf(stderr, "net: libslirp wouldn't start\n");
		dlclose(b->lib);
		free(b);
		return false;
	}
	n->backend = b;
	return true;
}

bool net_available(char *why, size_t size)
{
	void *lib = hostlib_open(HOSTLIB_SLIRP);
	const char *problem = NULL;
	if (!lib)
		problem = dlerror() ? dlerror() : "not found";
	else if (!dlsym(lib, "slirp_new") || !dlsym(lib, "slirp_input") || !dlsym(lib, "slirp_pollfds_poll") ||
		 !dlsym(lib, "slirp_cleanup"))
		problem = "its functions are missing";
	if (lib)
		dlclose(lib);
	if (problem && why && size)
		snprintf(why, size, "libslirp isn't available (%s)", problem);
	return !problem;
}

bool net_forward_check(const struct net_forward *f, char *why, size_t size)
{
	int fd = socket(AF_INET, f->udp ? SOCK_DGRAM : SOCK_STREAM, 0), one = 1, e = 0;
	if (fd < 0) {
		e = errno;
	} else {
		struct sockaddr_in sin = { .sin_family = AF_INET, .sin_port = htons(f->host_port),
					   .sin_addr = { htonl(f->address) } };
		if (!f->udp)                    /* (as libslirp does, so that a port just let go of is free) */
			setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
		if (bind(fd, (struct sockaddr *)&sin, sizeof sin))
			e = errno;
		close(fd);
	}
	if (e && why && size) {
		if (e == EACCES && f->host_port < 1024)
			snprintf(why, size, "Port %u of your computer is below 1024, which only an administrator can listen on "
				 "(macOS lets anyone for every address, but not for this computer alone): forward a port from 1024 "
				 "up instead, 8080 to the Mac's %u, say.", f->host_port, f->guest_port);
		else
			snprintf(why, size, "Port %u of your computer can't be used: %s.", f->host_port,
				 e == EADDRINUSE ? "something is using it already" :
				 e == EACCES ? "it's one the system keeps for itself" : strerror(e));
	}
	return !e;
}

unsigned net_forwards_set(struct net *n, const struct net_forward *f, unsigned count, char *err, size_t size)
{
	struct net_backend *b = n->backend;
	unsigned done = 0;
	if (err && size)
		err[0] = '\0';
	if (!b) {
		if (err && size && count)
			snprintf(err, size, "The Mac has no network behind it (it needs libslirp, and real time).");
		return 0;
	}
	if (!b->lib) {
		if (err && size && count)
			snprintf(err, size, "Mac OS is on %s's network itself (bridged): connect to its own address.",
				 n->bridged);
		return 0;
	}
	for (unsigned k = 0; k < b->forwards && b->slirp_remove_hostfwd; k++)
		b->slirp_remove_hostfwd(b->slirp, b->forward[k].udp, ipv4(b->forward[k].address), b->forward[k].host_port);
	b->forwards = 0;
	for (unsigned k = 0; k < count && k < NET_MAX_FORWARDS; k++) {
		char why[200] = "";
		bool ok = b->slirp_add_hostfwd && net_forward_check(&f[k], why, sizeof why) &&
			  b->slirp_add_hostfwd(b->slirp, f[k].udp, ipv4(f[k].address), f[k].host_port, ipv4(0x0A00020F),
					       f[k].guest_port) == 0;
		if (ok) {
			b->forward[b->forwards++] = f[k];
			done++;
		} else if (err && size && !err[0]) {
			if (why[0])
				snprintf(err, size, "%s", why);
			else if (!b->slirp_add_hostfwd)
				snprintf(err, size, "This libslirp can't forward ports.");
			else
				snprintf(err, size, "Port %u of your computer can't be forwarded.", f[k].host_port);
		}
	}
	return done;
}

/* ---- services of Blue's on the guest's network --------------------------------------- */

static ssize_t service_receive(const void *buf, size_t len, void *opaque)
{
	struct net_service_slot *s = opaque;
	ssize_t taken = s->service.receive ? s->service.receive(s->service.ctx, buf, len) : (ssize_t)len;
	return taken;
}

static struct net_service_slot *service_find(struct net_backend *b, uint32_t address, uint16_t port)
{
	for (unsigned k = 0; k < NET_MAX_SERVICES; k++)
		if (b->services[k].used && b->services[k].service.address == address && b->services[k].service.port == port)
			return &b->services[k];
	return NULL;
}

bool net_service_add(struct net *n, const struct net_service *s, char *err, size_t size)
{
	struct net_backend *b = n->backend;
	const char *why = NULL;
	struct net_service_slot *slot = NULL;
	if (!b)
		why = "The Mac has no network behind it (it needs libslirp, and real time).";
	else if (!b->lib)
		why = "Mac OS is on the network itself (bridged), where Blue doesn't answer as a computer of its own.";
	else if (!b->slirp_add_guestfwd || !b->slirp_socket_recv || !b->slirp_socket_can_recv)
		why = "This libslirp can't give the guest a service of Blue's.";
	else if (service_find(b, s->address, s->port))
		why = "That address and port have a service already.";
	for (unsigned k = 0; !why && !slot && k < NET_MAX_SERVICES; k++)
		if (!b->services[k].used)
			slot = &b->services[k];
	if (!why && !slot)
		why = "There's no room for another service.";
	if (!why) {
		struct in_addr a = ipv4(s->address);
		memset(slot, 0, sizeof *slot);
		slot->service = *s;
		if (b->slirp_add_guestfwd(b->slirp, service_receive, slot, &a, s->port) != 0)
			why = "libslirp wouldn't have that address and port for a service.";
		else
			slot->used = true;
	}
	if (why && err && size)
		snprintf(err, size, "%s", why);
	return !why;
}

void net_service_remove(struct net *n, uint32_t address, uint16_t port)
{
	struct net_backend *b = n->backend;
	struct net_service_slot *slot = b ? service_find(b, address, port) : NULL;
	if (!slot)
		return;
	if (b->slirp_remove_guestfwd)
		b->slirp_remove_guestfwd(b->slirp, ipv4(address), port);
	slot->used = false;
}

size_t net_service_send(struct net *n, uint32_t address, uint16_t port, const void *data, size_t len)
{
	struct net_backend *b = n->backend;
	struct net_service_slot *slot = b ? service_find(b, address, port) : NULL;
	if (!slot)
		return 0;
	size_t room = sizeof slot->out - slot->out_len;
	if (len > room)
		len = room;
	memcpy(slot->out + slot->out_len, data, len);
	slot->out_len += (unsigned)len;
	return len;
}

/* Gives the guest what the services have waiting, as far as libslirp has room for it */
static void services_flush(struct net_backend *b)
{
	for (unsigned k = 0; k < NET_MAX_SERVICES; k++) {
		struct net_service_slot *s = &b->services[k];
		if (!s->used || !s->out_len)
			continue;
		struct in_addr a = ipv4(s->service.address);
		size_t room = b->slirp_socket_can_recv(b->slirp, a, s->service.port);
		size_t n = room < s->out_len ? room : s->out_len;
		if (!n)
			continue;
		b->slirp_socket_recv(b->slirp, a, s->service.port, s->out, (int)n);
		memmove(s->out, s->out + n, s->out_len - n);
		s->out_len -= (unsigned)n;
	}
}

void net_poll(struct net *n, int timeout_ms)
{
	struct net_backend *b = n->backend;
	if (!b)
		return;
#ifdef __linux__
	if (!b->lib) {
		bridge_poll(b, timeout_ms);
		return;
	}
#endif
	uint32_t timeout = timeout_ms < 0 ? UINT32_MAX : (uint32_t)timeout_ms;
	b->nfds = 0;
	b->pollfds_fill(b->slirp, &timeout, cb_add_poll, b);           /* (which may shorten it) */
	int64_t now_ms = clock_ns(NULL) / 1000000;
	for (unsigned k = 0; k < MAX_TIMERS; k++) {
		const struct net_timer *t = &b->timers[k];
		if (t->used && t->armed && t->expire_ms - now_ms < (int64_t)timeout)
			timeout = t->expire_ms > now_ms ? (uint32_t)(t->expire_ms - now_ms) : 0;
	}
	int r = poll(b->fds, b->nfds, timeout == UINT32_MAX ? -1 : (int)timeout);
	b->pollfds_poll(b->slirp, r < 0, cb_get_revents, b);
	now_ms = clock_ns(NULL) / 1000000;
	for (unsigned k = 0; k < MAX_TIMERS; k++) {
		struct net_timer *t = &b->timers[k];
		if (t->used && t->armed && t->expire_ms <= now_ms) {
			t->armed = false;
			t->cb(t->cb_opaque);
		}
	}
	services_flush(b);
}

void net_free(struct net *n)
{
	struct net_backend *b = n->backend;
	if (b) {
		if (b->lib) {
			b->slirp_cleanup(b->slirp);
			dlclose(b->lib);
		} else {
			close(b->packet_fd);
		}
		free(b);
		n->backend = NULL;
		n->bridged[0] = '\0';
	}
}
