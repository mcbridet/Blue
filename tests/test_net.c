/*
 * Ethernet's lanLib (net.c), driven the way Mac OS's Ethernet driver
 * drives it: its exports, initialization (which installs a receive
 * interrupt handler in the node's interrupt set, or else arms a timer), the
 * station address, sending, link control, and frames from the host handed
 * to the driver's receive routine, padded to the minimum frame with room
 * for a frame check sequence.
 */
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "../src/be.h"
#include "../src/bootinfo.h"
#include "../src/mem.h"
#include "../src/net.h"
#include "test.h"

#define DATA 0x10000u           /* lanLib's data section (r2) */
#define FRAME 0x20000u          /* the stub's stack frame */
#define BUF 0x30000u            /* the driver's buffers */
#define RECEIVE 0x30800u        /* the driver's receive routine (a TVector) */
#define ENTRY_ID 0x30900u       /* the Ethernet node's RegEntryID */
#define TIMEBASE 16600000u

/* lanLib's entries, imports and data, as net.c numbers them */
enum { L_INIT, L_GET_ADDR = 3, L_WRITE, L_RESTART = 6, L_CONTROL, L_LINK = 9, L_TIMER, L_INTERRUPT, L_RECEIVE };
enum { IMP_SET_TIMER, IMP_GET_INT, IMP_INSTALL_INT, IMP_QUEUE_SECONDARY, IMP_PROPERTY_GET, IMP_COUNT };
enum { X_EXPIRATION = 0x18, X_IST_SIZE = 0x24, X_RX_DESC = 0x30, X_IST = 0x40, X_FUNCS = 0x58, X_IST_NAME = 0x68,
       X_RX_BUF = 0x80 };
static const uint32_t import_tvector[IMP_COUNT] = { 0xAAA0, 0xBBB0, 0xCCC0, 0xDDD0, 0xEEE0 };

static struct mem mem;
static struct net n;

static struct ndrv_call call(uint32_t entry, uint32_t a0, uint32_t a1, uint64_t tb)
{
	struct ndrv_call c;
	memset(&c, 0, sizeof c);
	c.mem = &mem;
	c.entry = entry;
	c.arg[0] = a0;
	c.arg[1] = a1;
	c.toc = DATA;
	c.frame = FRAME;
	c.tb = tb;
	net_call(&n, &c);
	return c;
}

/* An export of a PEF container: its class and value (false if there's none) */
static bool export_of(const uint8_t *pef, const char *name, unsigned *cls, uint32_t *value)
{
	const uint8_t *ld = pef + be32(pef + 40 + 2 * 28 + 20);
	const uint8_t *strings = ld + be32(ld + 40);
	uint32_t count = be32(ld + 52);
	const uint8_t *keys = ld + be32(ld + 44) + (4u << be32(ld + 48));
	const uint8_t *syms = keys + 4 * count;
	for (uint32_t k = 0; k < count; k++) {
		uint32_t len = be32(keys + 4 * k) >> 16, w = be32(syms + 10 * k);
		if (len == strlen(name) && !memcmp(strings + (w & 0xFFFFFF), name, len)) {
			*cls = w >> 24;
			*value = be32(syms + 10 * k + 4);
			return true;
		}
	}
	return false;
}

/* A port of the host's forwarded to the guest, with libslirp (the test skips without it): in place as set, a connection to it
 * asks the guest's address for the guest (an ARP request comes out), a port that's used or taken away says so */
static void test_forwards(void)
{
	static struct net f;
	static const uint8_t mac[6] = { 0x52, 0x54, 0x00, 0x12, 0x34, 0x57 };
	char why[200];
	if (!net_available(why, sizeof why)) {
		printf("net: forwards not tried: %s\n", why);
		return;
	}
	net_init(&f, &mem, mac, TIMEBASE);
	struct net_forward one = { .udp = false, .address = 0x7F000001, .guest_port = 80 };
	/* (no host network: none is in place, and it says so) */
	CHECK_EQ(net_forwards_set(&f, &one, 1, why, sizeof why), 0);
	CHECK(strstr(why, "no network"));
	CHECK_EQ(net_forwards_set(&f, NULL, 0, why, sizeof why), 0);
	CHECK(!why[0]);
	if (!net_start(&f)) {
		net_free(&f);
		return;
	}
	/* a free port: bound, and let go of */
	int probe = socket(AF_INET, SOCK_STREAM, 0);
	struct sockaddr_in sin = { .sin_family = AF_INET, .sin_addr = { htonl(0x7F000001) } };
	socklen_t len = sizeof sin;
	CHECK(probe >= 0 && bind(probe, (struct sockaddr *)&sin, sizeof sin) == 0 && getsockname(probe, (struct sockaddr *)&sin, &len) == 0);
	one.host_port = ntohs(sin.sin_port);
	close(probe);
	CHECK(net_forward_check(&one, why, sizeof why));
	CHECK_EQ(net_forwards_set(&f, &one, 1, why, sizeof why), 1);
	CHECK(!why[0]);
	/* (it's listened on now) */
	CHECK(!net_forward_check(&one, why, sizeof why) && strstr(why, "using it already") && strstr(why, "Port"));
	/* a port below 1024: fine, or (for an ordinary user, on 127.0.0.1) refused with advice to use one from 1024 up */
	struct net_forward low = one;
	low.host_port = 80;
	low.guest_port = 8080;
	if (!net_forward_check(&low, why, sizeof why))
		CHECK(strstr(why, "below 1024") && strstr(why, "from 1024 up") && strstr(why, "8080"));
	/* the same port again is in place still (taken away, then put in place: it isn't "used" by itself) */
	CHECK_EQ(net_forwards_set(&f, &one, 1, why, sizeof why), 1);
	CHECK(!why[0]);
	/* more than one, and one that can't be: the rest are in place, and the first that isn't is said */
	int held = socket(AF_INET, SOCK_STREAM, 0);
	sin.sin_port = 0;
	len = sizeof sin;
	CHECK(held >= 0 && bind(held, (struct sockaddr *)&sin, sizeof sin) == 0 && listen(held, 1) == 0 &&
	      getsockname(held, (struct sockaddr *)&sin, &len) == 0);
	struct net_forward two[2] = { one, one };
	two[0].udp = true;                                              /* (udp: its own port, the same number as the tcp one) */
	two[1].host_port = ntohs(sin.sin_port);
	CHECK_EQ(net_forwards_set(&f, two, 2, why, sizeof why), 1);
	CHECK(strstr(why, "using it already") && strstr(why, "Port"));
	close(held);
	/* taken away: the port can be used again */
	CHECK_EQ(net_forwards_set(&f, NULL, 0, why, sizeof why), 0);
	CHECK(!why[0] && net_forward_check(&one, why, sizeof why));
	/* Connect last: on Haiku the accepted socket may still own the port
	 * after the listener is removed, until slirp finishes the connection. */
	CHECK_EQ(net_forwards_set(&f, &one, 1, why, sizeof why), 1);
	int client = socket(AF_INET, SOCK_STREAM, 0);
	sin.sin_port = htons(one.host_port);
	CHECK(connect(client, (struct sockaddr *)&sin, sizeof sin) == 0);
	for (unsigned k = 0; k < 20 && !f.count; k++)
		net_poll(&f, 20);
	/* slirp asks who has 10.0.2.15, the guest, to send the connection on: ARP, who-has, for 10.0.2.15 */
	bool asked = false;
	for (unsigned k = 0; k < f.count; k++) {
		const uint8_t *fr = f.queue[(f.head + k) % NET_QUEUE].data;
		asked |= fr[12] == 0x08 && fr[13] == 0x06 && fr[21] == 1 && fr[38] == 10 && fr[39] == 0 && fr[40] == 2 && fr[41] == 15;
	}
	CHECK(asked);
	close(client);
	net_free(&f);
}

/* ---- a service of Blue's on the guest's network: a TCP client built by hand, as the guest's stack would be ---- */

#define GUEST_IP 0x0A00020Fu
#define SERVICE_IP 0x0A000205u
#define SERVICE_PORT 515

static uint32_t sum_words(uint32_t sum, const uint8_t *p, size_t len)
{
	for (size_t k = 0; k + 1 < len; k += 2)
		sum += (uint32_t)p[k] << 8 | p[k + 1];
	if (len & 1)
		sum += (uint32_t)p[len - 1] << 8;
	return sum;
}

static uint16_t fold(uint32_t sum)
{
	while (sum >> 16)
		sum = (sum & 0xFFFF) + (sum >> 16);
	return (uint16_t)~sum;
}

static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void put32(uint8_t *p, uint32_t v) { put16(p, (uint16_t)(v >> 16)); put16(p + 2, (uint16_t)v); }

/* An Ethernet frame holding a TCP segment from the guest to the service; its length */
static size_t guest_segment(uint8_t *f, uint16_t port, uint8_t flags, uint32_t seq, uint32_t ack, const void *data, size_t len)
{
	static const uint8_t mac[6] = { 0x52, 0x54, 0x00, 0x12, 0x34, 0x57 }, gateway[6] = { 0x52, 0x55, 0x0A, 0x00, 0x02, 0x02 };
	const size_t tcp_len = 20 + len;
	memset(f, 0, 14 + 20 + tcp_len);
	memcpy(f, gateway, 6);
	memcpy(f + 6, mac, 6);
	put16(f + 12, 0x0800);
	uint8_t *ip = f + 14, *tcp = ip + 20;
	ip[0] = 0x45;
	put16(ip + 2, (uint16_t)(20 + tcp_len));
	put16(ip + 6, 0x4000);
	ip[8] = 64;
	ip[9] = 6;
	put32(ip + 12, GUEST_IP);
	put32(ip + 16, SERVICE_IP);
	put16(ip + 10, fold(sum_words(0, ip, 20)));
	put16(tcp, port);
	put16(tcp + 2, SERVICE_PORT);
	put32(tcp + 4, seq);
	put32(tcp + 8, ack);
	tcp[12] = 5 << 4;
	tcp[13] = flags;
	put16(tcp + 14, 8192);
	memcpy(tcp + 20, data, len);
	uint8_t pseudo[12] = { 0 };
	put32(pseudo, GUEST_IP);
	put32(pseudo + 4, SERVICE_IP);
	pseudo[9] = 6;
	put16(pseudo + 10, (uint16_t)tcp_len);
	put16(tcp + 16, fold(sum_words(sum_words(0, pseudo, 12), tcp, tcp_len)));
	return 14 + 20 + tcp_len;
}

static void guest_sends(struct net *g, const uint8_t *frame, size_t len)
{
	memcpy(mem_ptr(&mem, BUF), frame, len);
	struct ndrv_call c = { .mem = &mem, .entry = L_WRITE, .arg = { BUF, (uint32_t)len }, .toc = DATA, .frame = FRAME,
			       .tb = 1000000000u };
	net_call(g, &c);
}

/* What libslirp sent the guest, taken out of the queue: the next TCP segment from the service to the guest's `port` */
struct segment {
	bool found;
	uint8_t flags;
	uint32_t seq, ack;
	size_t len;
	uint8_t data[1500];
};

static struct segment take_segment(struct net *g, uint16_t port)
{
	struct segment s = { .found = false };
	while (g->count && !s.found) {
		const struct net_frame *f = &g->queue[g->head];
		const uint8_t *ip = f->data + 14;
		if (f->len > 54 && f->data[12] == 0x08 && f->data[13] == 0x00 && ip[9] == 6 && be32(ip + 12) == SERVICE_IP &&
		    ip[20] == (SERVICE_PORT >> 8) && ip[21] == (SERVICE_PORT & 0xFF) && ip[22] == (port >> 8) && ip[23] == (port & 0xFF)) {
			const uint8_t *tcp = ip + 20;
			const size_t hdr = (size_t)(tcp[12] >> 4) * 4, total = ((size_t)ip[2] << 8 | ip[3]) - 20;
			s.found = true;
			s.flags = tcp[13];
			s.seq = be32(tcp + 4);
			s.ack = be32(tcp + 8);
			s.len = total > hdr ? total - hdr : 0;
			memcpy(s.data, tcp + hdr, s.len < sizeof s.data ? s.len : sizeof s.data);
		}
		g->head = (g->head + 1) % NET_QUEUE;
		g->count--;
	}
	return s;
}

static void settle(struct net *g)
{
	for (unsigned k = 0; k < 10; k++)
		net_poll(g, 1);
}

static struct {
	uint8_t data[2048];
	size_t len;
	ssize_t take;                   /* how much of what comes to take (-1: all of it) */
} heard;

static ssize_t service_hears(void *ctx, const void *data, size_t len)
{
	(void)ctx;
	size_t room = sizeof heard.data - heard.len;
	if (len > room)
		len = room;
	memcpy(heard.data + heard.len, data, len);
	heard.len += len;
	return (ssize_t)len;
}

static void test_service(void)
{
	static struct net g;
	static const uint8_t mac[6] = { 0x52, 0x54, 0x00, 0x12, 0x34, 0x57 };
	char why[200];
	if (!net_available(why, sizeof why)) {
		printf("net: services not tried: %s\n", why);
		return;
	}
	net_init(&g, &mem, mac, TIMEBASE);
	struct net_service svc = { .address = SERVICE_IP, .port = SERVICE_PORT, .receive = service_hears };
	/* (no network: no service) */
	CHECK(!net_service_add(&g, &svc, why, sizeof why) && strstr(why, "no network"));
	if (!net_start(&g)) {
		net_free(&g);
		return;
	}
	if (!net_service_add(&g, &svc, why, sizeof why)) {      /* (a libslirp that's too old for it says so) */
		CHECK(strstr(why, "can't give") || strstr(why, "wouldn't have"));
		net_free(&g);
		return;
	}
	CHECK(!net_service_add(&g, &svc, why, sizeof why) && strstr(why, "already"));

	/* the guest tells libslirp who it is, as it would on its first ARP: who has the gateway? */
	uint8_t arp[42] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x52, 0x54, 0x00, 0x12, 0x34, 0x57, 0x08, 0x06, 0, 1, 8, 0, 6, 4, 0, 1,
			    0x52, 0x54, 0x00, 0x12, 0x34, 0x57, 10, 0, 2, 15, 0, 0, 0, 0, 0, 0, 10, 0, 2, 2 };
	guest_sends(&g, arp, sizeof arp);
	settle(&g);
	g.count = 0;
	g.head = 0;                                     /* (its answer isn't what's looked at) */

	/* connecting: SYN, and libslirp's SYN-ACK from the service's address */
	uint8_t frame[1600];
	const uint16_t port = 40000;
	uint32_t seq = 1000;
	size_t n = guest_segment(frame, port, 0x02, seq, 0, "", 0);
	guest_sends(&g, frame, n);
	settle(&g);
	struct segment sa = take_segment(&g, port);
	CHECK(sa.found && (sa.flags & 0x12) == 0x12 && sa.ack == seq + 1);
	if (!sa.found) {
		net_service_remove(&g, SERVICE_IP, SERVICE_PORT);
		net_free(&g);
		return;
	}
	seq++;
	uint32_t srv = sa.seq + 1;
	n = guest_segment(frame, port, 0x10, seq, srv, "", 0);
	guest_sends(&g, frame, n);

	/* the guest's bytes come to the service, as sent, in order */
	heard.len = 0;
	static const char first[] = "\002blue\n";
	n = guest_segment(frame, port, 0x18, seq, srv, first, sizeof first - 1);
	guest_sends(&g, frame, n);
	seq += (uint32_t)sizeof first - 1;
	settle(&g);
	CHECK(heard.len == sizeof first - 1 && !memcmp(heard.data, first, heard.len));

	/* the service's answer reaches the guest, as one byte of data (a printer daemon's 0) */
	CHECK_EQ(net_service_send(&g, SERVICE_IP, SERVICE_PORT, "\0", 1), 1);
	settle(&g);
	struct segment data = { .found = false };
	for (unsigned k = 0; k < 4 && !(data.found && data.len); k++) {
		data = take_segment(&g, port);
		if (data.found && !data.len)
			data.found = false;
	}
	CHECK(data.found && data.len == 1 && data.data[0] == 0);
	/* (the guest takes it, as its stack does) */
	n = guest_segment(frame, port, 0x10, seq, data.seq + 1, "", 0);
	guest_sends(&g, frame, n);

	/* more from the guest in pieces, and a second connection from another port to the same service: all one stream to it */
	static const char more[] = "\002 12 cfA001blue\n";
	n = guest_segment(frame, port, 0x18, seq, data.seq + 1, more, sizeof more - 1);
	guest_sends(&g, frame, n);
	seq += (uint32_t)sizeof more - 1;
	settle(&g);
	CHECK(heard.len == sizeof first - 1 + sizeof more - 1);
	CHECK(!memcmp(heard.data + sizeof first - 1, more, sizeof more - 1));
	/* its end: FIN, answered */
	n = guest_segment(frame, port, 0x11, seq, data.seq + 1, "", 0);
	guest_sends(&g, frame, n);
	settle(&g);
	struct segment fin = take_segment(&g, port);
	CHECK(fin.found);

	net_service_remove(&g, SERVICE_IP, SERVICE_PORT);
	CHECK(net_service_send(&g, SERVICE_IP, SERVICE_PORT, "x", 1) == 0);           /* (gone) */
	CHECK(net_service_add(&g, &svc, why, sizeof why));                              /* (and can be again) */
	net_free(&g);
}

static int16_t enet_pb(uint32_t pb, unsigned code, unsigned type, uint32_t data)
{
	mem_w16(&mem, pb + 26, code);
	mem_w16(&mem, pb + 28, type);
	mem_w32(&mem, pb + 30, data);
	mace_mmio_ops.write(&n, 0x800, 4, pb);
	return (int16_t)mace_mmio_ops.read(&n, 0x800, 2);
}

static int16_t control(unsigned code, unsigned type, uint32_t data)
{
	return enet_pb(FRAME, code, type, data);
}

static void test_enet_reads(void)
{
	/* EtherTalk Phase 2 uses SNAP inside 802.3, attached as protocol zero. */
	uint8_t snap[60] = { 9, 0, 7, 255, 255, 255, [13] = 36, 0xaa, 0xaa, 3, [20] = 0x80, 0xf3 };
	CHECK_EQ(control(247, 0, RECEIVE), 0);
	net_input(&n, snap, sizeof snap);
	CHECK_EQ(mace_mmio_ops.read(&n, 0x804, 4), RECEIVE);
	CHECK(!memcmp(mem_ptr(&mem, BOOTINFO_ENET + 0x240), snap, sizeof snap));
	CHECK(control(250, 0, BUF) < 0);                /* a handler owns this protocol */
	CHECK_EQ(control(248, 0, 0), 0);
	CHECK_EQ(control(247, 0, 0), 0);
	CHECK(control(247, 0, 0) < 0);
	const uint32_t a = FRAME + 64, b = FRAME + 128;
	memset(mem_ptr(&mem, a), 0, 128);
	mem_w16(&mem, a + 34, 13);
	CHECK(enet_pb(a, 250, 0, BUF) == -3101);
	mem_w16(&mem, a + 34, sizeof snap);
	mem_w16(&mem, b + 34, 16);
	mem_w16(&mem, a + 16, 1);
	mem_w16(&mem, b + 16, 1);
	CHECK_EQ(enet_pb(a, 250, 0, BUF), 1);
	CHECK_EQ(enet_pb(b, 250, 0, BUF + 64), 1);
	net_input(&n, snap, sizeof snap);
	CHECK_EQ(mace_mmio_ops.read(&n, 0x804, 4), BOOTINFO_ENET + 0x8C0);
	CHECK_EQ(mem_r32(&mem, BOOTINFO_ENET + 0x8F0), a);
	CHECK_EQ(mem_r16(&mem, a + 16), 0);
	CHECK_EQ(mem_r16(&mem, b + 16), 1);
	CHECK(!memcmp(mem_ptr(&mem, BUF), snap, sizeof snap));
	mem_w8(&mem, BUF + 80, 0xA5);
	net_input(&n, snap, sizeof snap);
	CHECK_EQ(mace_mmio_ops.read(&n, 0x804, 4), BOOTINFO_ENET + 0x8C0);
	CHECK_EQ(mem_r32(&mem, BOOTINFO_ENET + 0x8F0), b);
	CHECK((int16_t)mem_r16(&mem, b + 16) == -3101);
	CHECK_EQ(mem_r16(&mem, b + 36), sizeof snap);
	CHECK(!memcmp(mem_ptr(&mem, BUF + 64), snap, 16));
	CHECK_EQ(mem_r8(&mem, BUF + 80), 0xA5);
	CHECK_EQ(enet_pb(a, 250, 0, BUF), 1);
	CHECK_EQ(enet_pb(b, 250, 0, BUF + 64), 1);
	CHECK_EQ(control(251, 0, b), 0);
	CHECK(control(251, 0, b) == -1102);
	CHECK_EQ(mace_mmio_ops.read(&n, 0x808, 4), b);
	CHECK((int16_t)mem_r16(&mem, b + 16) == -1105);
	CHECK_EQ(control(248, 0, 0), 0);
	CHECK_EQ(mace_mmio_ops.read(&n, 0x808, 4), a);
	CHECK((int16_t)mem_r16(&mem, a + 16) == -1105);
	CHECK_EQ(mace_mmio_ops.read(&n, 0x808, 4), 0);
	CHECK_EQ(control(247, 0, 0), 0);
	CHECK_EQ(enet_pb(a, 250, 0, BUF), 1);
	mem_w32(&mem, a + 30, 0xFFFFFFF0); /* buffer no longer valid at delivery */
	net_input(&n, snap, sizeof snap);
	CHECK_EQ(mace_mmio_ops.read(&n, 0x804, 4), BOOTINFO_ENET + 0x8C0);
	CHECK((int16_t)mem_r16(&mem, a + 16) == -50);
	for (unsigned i = 0; i <= 32; i++) {
		uint32_t pb = a + i * 64;
		mem_w16(&mem, pb + 6, 0xA404);
		mem_w16(&mem, pb + 34, 60);
		CHECK(enet_pb(pb, 250, 0, BUF) == (i == 32 ? -108 : 1));
	}
	CHECK_EQ(control(1, 0, 0), 0);
	for (unsigned i = 0; i < 32; i++)
		CHECK_EQ(mace_mmio_ops.read(&n, 0x808, 4), a + i * 64);
	CHECK_EQ(n.mace.reads, 0);
}

static void test_mace(const uint8_t mac[6])
{
	net_init(&n, &mem, mac, TIMEBASE);
	mem_map(&mem, BOOTINFO_ENET, MEM_PAGE_SIZE, MEM_RW);
	mem_w32(&mem, 0x1484, 0x12345678); /* GetNamedResource */
	mem_w32(&mem, 0x400, 0x12345670); /* Open */
	net_install_enet(&n);
	CHECK(!n.mace.installed);
	mem_w32(&mem, 0xA54, DATA);
	mem_w32(&mem, DATA, DATA + 4);
	mem_w16(&mem, DATA + 4 + 20, 2);
	mem_w16(&mem, DATA + 4 + 24, 28);
	net_install_enet(&n);
	CHECK(n.mace.installed);
	CHECK_EQ(mem_r32(&mem, 0x1484), BOOTINFO_ENET + 0x10);
	CHECK_EQ(mem_r32(&mem, BOOTINFO_ENET + 0x44), 0x12345678);
	CHECK_EQ(mem_r32(&mem, 0x400), 0x12345670);
	CHECK(!memcmp(mem_ptr(&mem, BOOTINFO_ENET + 0x112), "\006.ENET0", 7));
	mace_mmio_ops.write(&n, 0xb0, 1, 1);
	CHECK_EQ(mace_mmio_ops.read(&n, 0xb0, 1), 0);
	CHECK_EQ(mace_mmio_ops.read(&n, 0x100, 1), 0x41);
	for (unsigned i = 0; i < 6; i++)
		CHECK_EQ(mace_mmio_ops.read(&n, 0x150, 1), mac[i]);
	mace_mmio_ops.write(&n, 0xd0, 1, 3);
	mem_w16(&mem, FRAME + 34, 128);
	CHECK_EQ(control(252, 0, BUF), 0);
	CHECK_EQ(mem_r16(&mem, FRAME + 36), 78);
	CHECK(!memcmp(mem_ptr(&mem, BUF), mac, 6));
	CHECK(control(252, 0, 0xfffffff0) < 0);
	CHECK_EQ(control(247, 0x806, RECEIVE), 0);
	CHECK(control(247, 0x806, RECEIVE) < 0);
	uint8_t arp[42] = { [12] = 8, [13] = 6 };
	memcpy(arp, mac, 6);
	net_input(&n, arp, sizeof arp);
	CHECK_EQ(mace_mmio_ops.read(&n, 0x804, 4), RECEIVE);
	CHECK_EQ(mem_r16(&mem, BOOTINFO_ENET + 0x230), 46);
	CHECK(!memcmp(mem_ptr(&mem, BOOTINFO_ENET + 0x240), arp, sizeof arp));
	CHECK_EQ(control(248, 0x806, 0), 0);
	net_input(&n, arp, sizeof arp);
	CHECK_EQ(mace_mmio_ops.read(&n, 0x804, 4), 0);
	CHECK_EQ(n.received, 1);
	CHECK_EQ(n.dropped, 1);
	mem_w16(&mem, DATA, 14);
	mem_w32(&mem, DATA + 2, BUF);
	mem_w16(&mem, DATA + 6, 28);
	mem_w32(&mem, DATA + 8, BUF + 14);
	mem_w16(&mem, DATA + 12, 0);
	CHECK_EQ(control(249, 0, DATA), 0);
	CHECK_EQ(n.bytes_sent, 42);
	mem_w16(&mem, DATA + 6, NET_FRAME_MAX);
	CHECK(control(249, 0, DATA) < 0);
	CHECK(control(249, 0, 0xffffffff) < 0);
	CHECK_EQ(n.sent, 1);
	test_enet_reads();
	net_free(&n);
	net_init(&n, &mem, mac, TIMEBASE);
	n.mace.classic = true;
	n.mace.ethertalk = true;
	mem_w32(&mem, 0x1480, 0x12345674);
	mem_w32(&mem, 0x1484, 0x12345678);
	mem_w32(&mem, DATA, DATA + 4);
	net_install_enet(&n);
	CHECK_EQ(mem_r32(&mem, 0x400), BOOTINFO_ENET + 0xB0);
	CHECK_EQ(mem_r32(&mem, BOOTINFO_ENET + 0xD8), 0x12345670);
	CHECK_EQ(mem_r32(&mem, 0x1480), BOOTINFO_ENET + 0x900);
	CHECK_EQ(mem_r32(&mem, BOOTINFO_ENET + 0x930), 0x12345674);
	CHECK_EQ(mem_r32(&mem, BOOTINFO_ENET + 0x95A), 0x12345674);
	CHECK_EQ(mem_r32(&mem, BOOTINFO_ENET + 0x976), 0x12345674);
	CHECK_EQ(mem_r32(&mem, BOOTINFO_ENET + 0x988), 0x12345674);
	/* Network checks for nil, Chooser for -1. Neither may jump to an
	 * invalid LAP Manager address when the enabler has disabled it. */
	mem_w32(&mem, 0xB18, UINT32_MAX);
	net_classic_finder(&n);
	CHECK_EQ(mem_r32(&mem, 0xB18), BOOTINFO_ENET + 0xA00);
	CHECK_EQ(mem_r32(&mem, BOOTINFO_ENET + 0xA02), 0x70FF4E75);
	mem_w32(&mem, 0xB18, 0x12340);  /* a loaded LAP Manager */
	net_classic_finder(&n);
	CHECK_EQ(mem_r32(&mem, 0xB18), 0x12340);
	net_free(&n);
}

void test_net(void)
{
	if (mem_init(&mem)) {
		CHECK(!"mem_init failed");
		return;
	}
	mem_map(&mem, 0, 0x40000, MEM_RW);
	static const uint8_t mac[6] = { 0x52, 0x54, 0x00, 0x12, 0x34, 0x56 };
	net_init(&n, &mem, mac, TIMEBASE);

	static uint8_t lib[8192];
	size_t size = net_build_lanlib(&n, lib, sizeof lib);
	CHECK(size > 0);
	unsigned cls;
	uint32_t value;
	CHECK(export_of(lib, "InitializeLotsOStuff", &cls, &value) && cls == 2 && value == n.layout.entry[L_INIT]);
	CHECK(export_of(lib, "hal_enet_write", &cls, &value) && cls == 2);
	CHECK(export_of(lib, "gExportedData", &cls, &value) && cls == 1 && value == n.layout.extra);

	/* the data section, with made-up TVectors where the imports go */
	const uint8_t *data = lib + be32(lib + 40 + 28 + 20);
	memcpy(mem_ptr(&mem, DATA), data, be32(lib + 40 + 28 + 16));
	for (unsigned k = 0; k < IMP_COUNT; k++)
		mem_w32(&mem, DATA + n.layout.import[k], import_tvector[k]);
	const uint32_t x = DATA + n.layout.extra, exported = x;

	/*
	 * Initializing looks for the node's interrupt set; without one, it arms
	 * the timer, then says yes. gExportedData gets lanLib's routines.
	 */
	uint64_t tb = 1000000000u;
	mem_w32(&mem, exported, RECEIVE);               /* (the driver's, set before) */
	struct ndrv_call c = call(L_INIT, ENTRY_ID, 0, tb);
	CHECK(!c.done && c.tvector == import_tvector[IMP_PROPERTY_GET]);
	CHECK(c.out[0] == ENTRY_ID && c.out[2] == x + X_IST && c.out[3] == x + X_IST_SIZE);
	CHECK(!strcmp((const char *)mem_ptr(&mem, c.out[1]), "driver-ist"));
	CHECK_EQ(mem_r32(&mem, x + X_IST_SIZE), 24);
	c = call(NDRV_ENTRY_RESUME, 0xFFFFF615u, 0, tb);        /* nrNotFoundErr */
	CHECK(!c.done && c.tvector == import_tvector[IMP_SET_TIMER]);
	CHECK_EQ(c.out[0], x + X_EXPIRATION);
	CHECK_EQ(c.out[1], DATA + n.layout.entry[L_TIMER]);
	CHECK_EQ(mem_r64(&mem, x + X_EXPIRATION), tb + TIMEBASE / 100);    /* 10 ms: no traffic yet */
	CHECK_EQ(mem_r32(&mem, exported), RECEIVE);
	for (unsigned k = 1; k <= 4; k++)
		CHECK_EQ(mem_r32(&mem, exported + 4 * k), DATA + n.layout.entry[L_RESTART + k - 1]);
	c = call(NDRV_ENTRY_RESUME, 0, 0, tb);
	CHECK(c.done && c.result == 1);

	c = call(L_GET_ADDR, BUF, 0, tb);
	CHECK(c.done && !memcmp(mem_ptr(&mem, BUF), mac, 6));

	c = call(L_WRITE, BUF, 60, tb);                 /* (no host network: counted, dropped) */
	CHECK(c.done);
	CHECK_EQ(n.sent, 1);

	mem_w32(&mem, BUF + 0x100, 1);                  /* link control: which modes? all four */
	c = call(L_LINK, BUF + 0x100, 0, tb);
	CHECK(c.done && mem_r32(&mem, BUF + 0x104) == 0xF && mem_r32(&mem, BUF + 0x108) == 0xF);

	/* frames from the host: each to the receive routine (short ones padded), then the timer again */
	uint8_t arp[42], big[100];
	for (unsigned k = 0; k < sizeof arp; k++)
		arp[k] = (uint8_t)(k + 1);
	for (unsigned k = 0; k < sizeof big; k++)
		big[k] = (uint8_t)(200 - k);
	net_input(&n, arp, sizeof arp);
	net_input(&n, big, sizeof big);
	tb += TIMEBASE / 100;
	c = call(L_TIMER, 0, 0, tb);
	CHECK(!c.done && c.tvector == RECEIVE && c.out[0] == x + X_RX_DESC);
	CHECK_EQ(mem_r32(&mem, x + X_RX_DESC), x + X_RX_BUF);
	CHECK_EQ(mem_r32(&mem, x + X_RX_DESC + 8), 64);         /* 60 bytes and a frame check sequence */
	CHECK(!memcmp(mem_ptr(&mem, x + X_RX_BUF), arp, sizeof arp));
	CHECK_EQ(mem_r32(&mem, x + X_RX_BUF + 56), 0);
	c = call(NDRV_ENTRY_RESUME, 0, 0, tb);
	CHECK(!c.done && c.tvector == RECEIVE);
	CHECK_EQ(mem_r32(&mem, x + X_RX_DESC + 8), 104);
	CHECK(!memcmp(mem_ptr(&mem, x + X_RX_BUF), big, sizeof big));
	c = call(NDRV_ENTRY_RESUME, 0, 0, tb);
	CHECK(!c.done && c.tvector == 0x0000AAA0u);
	CHECK_EQ(mem_r64(&mem, x + X_EXPIRATION), tb + TIMEBASE / 500);     /* 2 ms while there's traffic */
	c = call(NDRV_ENTRY_RESUME, 0, 0, tb);
	CHECK(c.done && c.result == 0);
	CHECK_EQ(n.received, 2);

	/* shut down: the timer stops */
	c = call(L_CONTROL, 4, 0, tb);
	CHECK(c.done);
	net_input(&n, arp, sizeof arp);
	c = call(L_TIMER, 0, 0, tb);
	CHECK(c.done && c.result == 0);
	CHECK_EQ(n.received, 2);
	net_free(&n);

	/*
	 * With an interrupt set: lanLib's handler for its receive DMA member,
	 * enabled. That's the set's last: the iMac's has all three of the node's
	 * interrupts (the MAC's, then the transmit and receive channels'),
	 * Blue's just the last.
	 */
	static const uint32_t set_members[] = { 3, 1 };
	for (unsigned s = 0; s < 2; s++) {
		uint32_t members = set_members[s];
		net_init(&n, &mem, mac, TIMEBASE);
		CHECK_EQ(net_build_lanlib(&n, lib, sizeof lib), size);
		memcpy(mem_ptr(&mem, DATA), data, be32(lib + 40 + 28 + 16));
		for (unsigned k = 0; k < IMP_COUNT; k++)
			mem_w32(&mem, DATA + n.layout.import[k], import_tvector[k]);
		mem_w32(&mem, exported, RECEIVE);
		memset(mem_ptr(&mem, x + X_IST), 0xEE, 24);    /* (left from before) */
		c = call(L_INIT, ENTRY_ID, 0, tb);
		CHECK(!c.done && c.tvector == import_tvector[IMP_PROPERTY_GET]);
		for (unsigned k = 0; k < 6; k++)                /* cleared (Mac OS leaves the size at 24) */
			CHECK_EQ(mem_r32(&mem, x + X_IST + 4 * k), 0);
		for (unsigned k = 0; k < members; k++) {
			mem_w32(&mem, x + X_IST + 8 * k, 0x1234);
			mem_w32(&mem, x + X_IST + 8 * k + 4, k + 1);
		}
		c = call(NDRV_ENTRY_RESUME, 0, 0, tb);
		CHECK(!c.done && c.tvector == import_tvector[IMP_GET_INT]);
		CHECK(c.out[0] == 0x1234 && c.out[1] == members && c.out[2] == x + X_FUNCS &&
		      c.out[5] == x + X_FUNCS + 12);
		mem_w32(&mem, x + X_FUNCS, 0x5555);             /* refCon, handler, enabler, disabler */
		mem_w32(&mem, x + X_FUNCS + 4, 0x6666);
		mem_w32(&mem, x + X_FUNCS + 8, 0x7777);
		mem_w32(&mem, x + X_FUNCS + 12, 0x8888);
		c = call(NDRV_ENTRY_RESUME, 0, 0, tb);
		CHECK(!c.done && c.tvector == import_tvector[IMP_INSTALL_INT]);
		CHECK(c.out[0] == 0x1234 && c.out[1] == members && c.out[2] == 0x5555);
		CHECK(c.out[3] == DATA + n.layout.entry[L_INTERRUPT] && c.out[4] == 0x7777 && c.out[5] == 0x8888);
		c = call(NDRV_ENTRY_RESUME, 0, 0, tb);
		CHECK(!c.done && c.tvector == 0x7777 && c.out[0] == 0x1234 && c.out[1] == members &&
		      c.out[2] == 0x5555);
		c = call(NDRV_ENTRY_RESUME, 0, 0, tb);
		CHECK(c.done && c.result == 1);
		CHECK(n.irq && !n.kick);
		if (s == 0)
			net_free(&n);
	}

	/* a frame pulses the interrupt; the handler queues the secondary handler (once), which receives */
	net_input(&n, arp, sizeof arp);
	CHECK(n.kick);
	c = call(L_INTERRUPT, 0x1234, 1, tb);
	CHECK(!c.done && c.tvector == import_tvector[IMP_QUEUE_SECONDARY]);
	CHECK_EQ(c.out[0], DATA + n.layout.entry[L_RECEIVE]);
	c = call(NDRV_ENTRY_RESUME, 0, 0, tb);
	CHECK(c.done && c.result == 0);                 /* kIsrIsComplete */
	c = call(L_INTERRUPT, 0x1234, 1, tb);
	CHECK(c.done && c.result == 0);
	c = call(L_RECEIVE, 0, 0, tb);
	CHECK(!c.done && c.tvector == RECEIVE && c.out[0] == x + X_RX_DESC);
	CHECK(!memcmp(mem_ptr(&mem, x + X_RX_BUF), arp, sizeof arp));
	c = call(NDRV_ENTRY_RESUME, 0, 0, tb);
	CHECK(c.done && c.result == 0);                 /* (no timer) */
	CHECK_EQ(n.received, 1);
	CHECK(!n.queued);

	net_free(&n);
	test_mace(mac);
	test_forwards();
	test_service();
	mem_free(&mem);
}
