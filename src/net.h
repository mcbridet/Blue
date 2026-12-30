/*
 * Ethernet: the built-in controller's lanLib or classic .ENET0 driver,
 * and a user-mode network on the host behind it. Old World Mode uses a
 * resident 68k driver with a VBL receive task (net_install_enet).
 *
 * On New World Macs, the firmware puts a code fragment in the Ethernet
 * node's device-tree property "lanLib,AAPL,MacOS,PowerPC". The ROM
 * registers it as the shared library lanLib, and Mac OS's Ethernet driver
 * ("Ethernet (Built-In)", whose "paddington" fragment matches the node's
 * "bmac+") is a STREAMS/DLPI wrapper around it for Open Transport: it calls
 * InitializeLotsOStuff, gets the station address with hal_get_enet_addr,
 * sends with hal_enet_write, and puts its receive routine in the first word
 * of gExportedData, whose other words are lanLib's routines for it (restart
 * receiving, shut down, set the receive filter, link control).
 *
 * Our lanLib is generated like the drivers (ndrv.h): its routines are host
 * calls. Frames go to and come from libslirp (loaded at run time), which
 * gives the guest NAT, DHCP and DNS on 10.0.2.0/24, and ports of the host's
 * forwarded to it, so that it can serve (net_forwards_set()); or, on Linux
 * with BLUE_NET_BRIDGE (and the rights for a packet socket: root, or
 * CAP_NET_RAW), straight to and from a wired interface, where the guest is
 * a computer of the network's own (bridged). Received frames wait in
 * a queue; each pulses the receive DMA channel's interrupt, whose handler in
 * lanLib (or else a timer) hands them to the driver's receive routine.
 */
#ifndef BLUE_NET_H
#define BLUE_NET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#include "mem.h"
#include "mmio.h"
#include "ndrv.h"

/* The guest's network, as libslirp makes it (for what the window says of it) */
#define NET_GUEST_ADDRESS "10.0.2.15"
#define NET_GATEWAY_ADDRESS "10.0.2.2"          /* ... which is also the host, to the guest */
#define NET_DNS_ADDRESS "10.0.2.3"

#define NET_MAX_FORWARDS 16             /* (SETTINGS_FORWARDS) */

/* A port of the host's that goes to the same kind of port of the guest's */
struct net_forward {
	bool udp;
	uint32_t address;               /* where the host listens (host order: 0x7F000001 is 127.0.0.1, 0 is every address) */
	uint16_t host_port, guest_port;
};

#define HOSTCALL_LANLIB 0x110u
#define NET_QUEUE 64u
#define NET_FRAME_MAX 1518u             /* (without the frame check sequence) */

struct net_frame {
	uint16_t len;
	uint8_t data[NET_FRAME_MAX];
};

struct net {
	struct mem *mem;
	struct ndrv_layout layout;      /* of lanLib */
	uint8_t mac[6];
	uint32_t timebase_hz;
	bool log;
	bool ready;                     /* lanLib is receiving */
	bool irq;                       /* ... by interrupt (its handler is installed) */
	bool kick;                      /* a frame came: pulse the receive interrupt */
	bool queued;                    /* the handler queued the secondary handler, which hasn't run yet */
	uint64_t traffic_tb;            /* when a frame last came or went */
	/* frames for the guest */
	struct net_frame queue[NET_QUEUE];
	unsigned head, count;
	/* Old World Mode: MACE and its classic .ENET0 driver */
	struct {
		bool enabled, installed, classic, ethertalk;
		uint8_t reg[32], address[6], index;
		int16_t result;
		struct { bool attached; uint16_t type; uint32_t handler; } protocol[16];
		/* EAttachPH with a null handler selects queued ERead instead. */
		struct { uint32_t pb; uint16_t type; bool cancelled; } read[32];
		unsigned reads;
	} mace;
	/* the host side (libslirp, or the interface bridged to), if any */
	struct net_backend *backend;
	char bridged[16];               /* the interface bridged to, else "" */
	/*
	 * BLUE_NET_BRIDGE=auto with a wired interface whose link isn't up yet (as just after the computer
	 * starts): which it is, and until when (clock_ns()'s) the first frames Mac OS sends wait for it,
	 * dropped; then it's bridged, or else behind NAT, and `started` is called
	 */
	char pending[16];
	int64_t pending_until_ns;
	void (*started)(struct net *n, void *ctx);
	void *started_ctx;
	unsigned long sent, received, dropped;
	uint64_t bytes_sent, bytes_received;    /* (frames' bytes, without the frame check sequence) */
};

void net_init(struct net *n, struct mem *mem, const uint8_t mac[6], uint32_t timebase_hz);
void net_free(struct net *n);

extern const struct mmio_ops mace_mmio_ops;
void net_install_enet(struct net *n);
/* Called once Finder is current, after startup's LAP Manager probe. */
void net_classic_finder(struct net *n);

/* lanLib's code fragment; returns its size (0 if `size` is too small) */
size_t net_build_lanlib(struct net *n, uint8_t *out, size_t size);

/*
 * Connects the guest to the host's network; false (with a message) if libslirp can't be loaded. With
 * BLUE_NET_BRIDGE (Linux), bridged to that interface instead, or with "auto" to the first wired one with
 * a cable in, if it has a cable in and Blue can (else behind libslirp, saying why not): the guest's
 * address (`mac`) is then made from the interface's, so that it's the same each time on that computer,
 * and the network's DHCP server knows it again. With "auto" and a wired interface whose link isn't up
 * yet, which it brings up if it's down, it's decided as Mac OS first sends a frame, up to
 * NET_LINK_WAIT_NS after this: `pending` says so, and `started` is called then.
 */
#define NET_LINK_WAIT_NS 10000000000ll
bool net_start(struct net *n);

/* Whether libslirp can be loaded (what net_start() needs); else why not */
bool net_available(char *why, size_t size);

/*
 * The host's ports forwarded to the guest are `f`'s `count`: the ones that were (by an earlier call) are taken
 * away first, so it can be called as they change, with the guest running. Returns how many are in place;
 * if not all, `err` (if not NULL) says why the first that isn't, isn't (a port that's used, or that needs
 * more rights, or libslirp can't), else is "". Without the host network (net_start() didn't) none is.
 */
unsigned net_forwards_set(struct net *n, const struct net_forward *f, unsigned count, char *err, size_t size);

/*
 * A service of Blue's on the guest's network: a TCP port at an address of the NAT's own (10.0.2.5, say), which
 * the guest connects to as to any host, and which Blue answers itself, with no port opened on the host (the virtual
 * printer's). libslirp (slirp_add_guestfwd()) has it give `receive` what the guest sends, as it comes, and
 * says nothing of connections opening or closing: it's one stream, as far as it goes. The answers wait, and go
 * to the guest from net_poll(), where libslirp has room for them.
 */
struct net_service {
	uint32_t address;               /* host order: 0x0A000205 is 10.0.2.5 */
	uint16_t port;
	/* The guest sent these bytes; returns how many were taken (all, unless it's to be sent again) */
	ssize_t (*receive)(void *ctx, const void *data, size_t len);
	void *ctx;
};

#define NET_MAX_SERVICES 4

/* Adds one (false, with why in `err`, if there's no libslirp, or this one can't, or has no room) */
bool net_service_add(struct net *n, const struct net_service *s, char *err, size_t size);

void net_service_remove(struct net *n, uint32_t address, uint16_t port);

/* Answers the guest: queued, up to what a service can hold (net_service_room()), and sent as the guest can take it */
size_t net_service_send(struct net *n, uint32_t address, uint16_t port, const void *data, size_t len);

/* Whether the host's port is free to be listened on (tried: bound and let go of); else why not */
bool net_forward_check(const struct net_forward *f, char *why, size_t size);

/* Runs a call into lanLib (see ndrv.h) */
void net_call(struct net *n, struct ndrv_call *c);

/* A frame from the host network for the guest (dropped if the queue is full) */
void net_input(struct net *n, const uint8_t *frame, size_t len);

/* Services the host side, waiting up to timeout_ms for something to happen */
void net_poll(struct net *n, int timeout_ms);

#endif
