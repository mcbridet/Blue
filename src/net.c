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
			n->sent++;
			n->bytes_sent += len;
			n->traffic_tb = c->tb;
			if (n->pending[0])
				net_decide(n);
			if (n->backend) {
				/*
				 * (an 802.3 frame's length is left 0 by Mac OS's driver, for the hardware's layer to fill
				 * in, as for AppleTalk's: receivers take 0 as no data)
				 */
				uint8_t frame[NET_FRAME_MAX];
				memcpy(frame, mem_ptr(m, a[0]), len);
				if (be16(frame + 12) == 0)
					put_be16(frame + 12, (uint16_t)(len - 14));
				backend_send(n->backend, frame, len);
			}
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
