/*
 * The Mac's serial port on the host (serial.c): a device that's a pseudo-terminal the test holds the other end of,
 * and the pseudo-terminal Blue makes itself, which the test opens. Characters both ways, the line settings Mac OS
 * programs, a device that goes away, and what a setting may name.
 */
#define _GNU_SOURCE                     /* posix_openpt() */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

#include "../src/scc.h"
#include "../src/serial.h"
#include "test.h"

/* A pseudo-terminal's frame as the Mac set it: its speed and stop bits, and on macOS its data bits and parity too (Linux's
 * makes every one 8 bits, no parity: pty_set_termios) */
static bool frame_is(const struct termios *t, speed_t speed, tcflag_t bits, bool parity, bool odd, bool two_stop)
{
	if (cfgetospeed(t) != speed || !(t->c_cflag & CSTOPB) != !two_stop)
		return false;
#ifdef __linux__
	(void)bits, (void)parity, (void)odd;
	return true;
#else
	return (t->c_cflag & CSIZE) == bits && !(t->c_cflag & PARENB) == !parity && (!parity || !(t->c_cflag & PARODD) == !odd);
#endif
}

/* A pseudo-terminal's master end, and the slave's name: what a device is, to Blue */
static int fake_device(char *slave, size_t size)
{
	int m = posix_openpt(O_RDWR | O_NOCTTY);
	if (m < 0 || grantpt(m) || unlockpt(m))
		return -1;
	const char *name = ptsname(m);
	if (!name || strlen(name) >= size)
		return -1;
	strcpy(slave, name);
	fcntl(m, F_SETFL, fcntl(m, F_GETFL) | O_NONBLOCK);
	return m;
}

/* What the master has, waiting a little for it (a pty's data is there at once, but a slow host may not be) */
static size_t take(int fd, uint8_t *out, size_t size)
{
	size_t n = 0;
	for (int tries = 0; tries < 50 && n < size; tries++) {
		struct pollfd p = { .fd = fd, .events = POLLIN };
		if (poll(&p, 1, 20) > 0) {
			ssize_t r = read(fd, out + n, size - n);
			if (r > 0)
				n += (size_t)r;
			else if (r < 0 && errno != EAGAIN)
				break;
			if (n && poll(&p, 1, 5) <= 0)
				break;
		}
	}
	return n;
}

/* Services the port until `want` characters have come, or a while has passed */
static unsigned wait_for(struct serial *s, unsigned want)
{
	unsigned got = 0;
	for (int tries = 0; tries < 100 && got < want; tries++) {
		got += serial_poll(s);
		if (got < want)
			usleep(2000);
	}
	return got;
}

static void test_specs(void)
{
	char why[200];
	CHECK(serial_spec_ok("pty", why, sizeof why));
	CHECK(serial_spec_ok("PTY", why, sizeof why));
	CHECK(serial_spec_ok("imagewriter", why, sizeof why));
	CHECK(serial_spec_ok("/dev/cu.usbserial-1410", why, sizeof why));
	CHECK(serial_spec_ok("/dev/ttyUSB0", why, sizeof why));
	CHECK(!serial_spec_ok("", why, sizeof why));
	CHECK(!serial_spec_ok("COM1", why, sizeof why) && strstr(why, "device's path"));
	CHECK(!serial_spec_ok("dev/ttyS0", why, sizeof why));
	CHECK(!serial_spec_ok("/dev/tty\n", why, sizeof why));
	char long_path[400];
	memset(long_path, 'x', sizeof long_path);
	long_path[0] = '/';
	long_path[sizeof long_path - 1] = '\0';
	CHECK(!serial_spec_ok(long_path, why, sizeof why) && strstr(why, "too long"));
}

static void test_open_fails(void)
{
	struct serial s;
	char err[300];
	serial_init(&s);
	CHECK(!serial_is_open(&s));
	CHECK(!serial_open(&s, "/dev/blue-no-such-serial-port", err, sizeof err) && strstr(err, "isn't there"));
	CHECK(!serial_open(&s, "/dev/null", err, sizeof err) && strstr(err, "isn't a serial port"));
	CHECK(!serial_open(&s, "nonsense", err, sizeof err) && strstr(err, "path"));
	CHECK(!serial_is_open(&s));
	serial_send(&s, 'x');                   /* (nothing open: nothing happens) */
	CHECK(serial_recv(&s) < 0 && serial_poll(&s) == 0);
	serial_free(&s);
}

/* A device: characters from Mac OS go out, and the device's come in, in order, through the rings */
static void test_device(void)
{
	char path[128], err[300];
	int master = fake_device(path, sizeof path);
	CHECK(master >= 0);
	if (master < 0)
		return;
	struct serial s;
	serial_init(&s);
	CHECK(serial_open(&s, path, err, sizeof err));
	CHECK(serial_is_open(&s) && !strcmp(s.path, path) && !s.pty);
	CHECK(serial_lines_changed(&s));        /* (the Mac hears the device's lines first thing) */
	CHECK(!serial_lines_changed(&s));

	/* Mac OS to the device */
	const char hello[] = "Hello, port\r\n";
	for (const char *p = hello; *p; p++)
		serial_send(&s, (uint8_t)*p);
	uint8_t buf[8192];
	size_t n = take(master, buf, sizeof buf);
	CHECK(n == strlen(hello) && !memcmp(buf, hello, n));
	CHECK(s.sent == strlen(hello));

	/* the device to Mac OS */
	CHECK(write(master, "ATZ\r", 4) == 4);
	CHECK(wait_for(&s, 4) == 4);
	CHECK(serial_recv(&s) == 'A' && serial_recv(&s) == 'T' && serial_recv(&s) == 'Z' && serial_recv(&s) == '\r');
	CHECK(serial_recv(&s) < 0);
	CHECK(s.received == 4);

	/* every byte value passes: a raw line, no echo, no translation of returns and newlines */
	uint8_t all[256];
	for (unsigned k = 0; k < 256; k++)
		all[k] = (uint8_t)k;
	CHECK(write(master, all, sizeof all) == (ssize_t)sizeof all);
	CHECK(wait_for(&s, 256) == 256);
	bool same = true;
	for (unsigned k = 0; k < 256; k++)
		same &= serial_recv(&s) == (int)k;
	CHECK(same);
	for (unsigned k = 0; k < 256; k++)
		serial_send(&s, all[k]);
	n = take(master, buf, sizeof buf);
	CHECK(n == 256 && !memcmp(buf, all, 256));

	/* more than the ring holds waits in the device: nothing is lost */
	static uint8_t big[3 * SERIAL_RING];
	for (size_t k = 0; k < sizeof big; k++)
		big[k] = (uint8_t)(k * 7);
	size_t written = 0, read_back = 0;
	bool ordered = true;
	for (int round = 0; round < 400 && read_back < sizeof big; round++) {
		if (written < sizeof big) {
			ssize_t w = write(master, big + written, sizeof big - written);
			if (w > 0)
				written += (size_t)w;
		}
		serial_poll(&s);
		int c;
		while ((c = serial_recv(&s)) >= 0) {
			ordered &= (uint8_t)c == big[read_back];
			read_back++;
		}
		if (read_back < sizeof big)
			usleep(1000);
	}
	CHECK(read_back == sizeof big && ordered);

	/* a device that's gone: the port closes, and says why, once */
	close(master);
	for (int tries = 0; tries < 50 && serial_is_open(&s); tries++) {
		serial_poll(&s);
		usleep(2000);
	}
	CHECK(!serial_is_open(&s) && s.lost && strstr(s.error, "serial port stopped"));
	CHECK(serial_lines_changed(&s));        /* (the Mac's inputs are asserted again) */
	CHECK(s.dcd && s.cts);
	serial_free(&s);
}

/* What Mac OS programs is what the device is set to */
static void test_format(void)
{
	char path[128], err[300];
	int master = fake_device(path, sizeof path);
	CHECK(master >= 0);
	if (master < 0)
		return;
	struct serial s;
	serial_init(&s);
	CHECK(serial_open(&s, path, err, sizeof err));
	struct termios t;
	CHECK(tcgetattr(master, &t) == 0);
	CHECK(cfgetospeed(&t) == B9600 && (t.c_cflag & CSIZE) == CS8 && !(t.c_cflag & PARENB) && !(t.c_cflag & CSTOPB));

	serial_set_format(&s, &(struct serial_format){ 19200, 7, SERIAL_PARITY_EVEN, 4 });
	CHECK(tcgetattr(master, &t) == 0);
	CHECK(frame_is(&t, B19200, CS7, true, false, true));
	serial_set_format(&s, &(struct serial_format){ 57603, 8, SERIAL_PARITY_ODD, 2 });      /* (Mac OS's clock: 57,600 and a little) */
	CHECK(tcgetattr(master, &t) == 0);
	CHECK(frame_is(&t, B57600, CS8, true, true, false));
	serial_set_format(&s, &(struct serial_format){ 115200, 8, SERIAL_PARITY_NONE, 2 });
	CHECK(tcgetattr(master, &t) == 0 && cfgetospeed(&t) == B115200 && !(t.c_cflag & PARENB));
	serial_set_format(&s, &(struct serial_format){ 300, 5, SERIAL_PARITY_NONE, 3 });
	CHECK(tcgetattr(master, &t) == 0 && frame_is(&t, B300, CS5, false, false, true));

	/* the lines: a pseudo-terminal has none, and the Mac sees both asserted; setting them does no harm */
	serial_set_lines(&s, true, true);
	serial_set_lines(&s, false, false);
	serial_poll(&s);
	CHECK(s.dcd && s.cts);
	CHECK(serial_lines_changed(&s));        /* (once: when it opened) */
	CHECK(!serial_lines_changed(&s));
	serial_free(&s);
	close(master);
}

/* The pseudo-terminal Blue makes: another program opens it, and it's still there when that program lets go */
static void test_pty(void)
{
	struct serial s;
	char err[300];
	serial_init(&s);
	CHECK(serial_open(&s, SERIAL_PTY, err, sizeof err));
	CHECK(s.pty && !strncmp(s.path, "/dev/", 5));
	int far_end = open(s.path, O_RDWR | O_NOCTTY | O_NONBLOCK);
	CHECK(far_end >= 0);
	if (far_end < 0) {
		serial_free(&s);
		return;
	}
	struct termios t;
	CHECK(tcgetattr(far_end, &t) == 0);
	CHECK(cfgetospeed(&t) == B9600);
	serial_set_format(&s, &(struct serial_format){ 38400, 8, SERIAL_PARITY_NONE, 2 });
	CHECK(tcgetattr(far_end, &t) == 0 && cfgetospeed(&t) == B38400);   /* (so `stty` says what the Mac has set) */

	serial_send(&s, 'M');
	serial_send(&s, 'a');
	serial_send(&s, 'c');
	uint8_t buf[16];
	size_t n = take(far_end, buf, sizeof buf);
	CHECK(n == 3 && !memcmp(buf, "Mac", 3));
	CHECK(write(far_end, "ok\n", 3) == 3);
	CHECK(wait_for(&s, 3) == 3);
	CHECK(serial_recv(&s) == 'o' && serial_recv(&s) == 'k' && serial_recv(&s) == '\n');

	/* the other program lets go, and opens it again: the port was there all along */
	close(far_end);
	serial_poll(&s);
	CHECK(serial_is_open(&s) && !s.lost);
	serial_send(&s, 'x');                   /* (nobody's reading: it waits, or goes, but nothing breaks) */
	far_end = open(s.path, O_RDWR | O_NOCTTY | O_NONBLOCK);
	CHECK(far_end >= 0);
	if (far_end >= 0) {
		CHECK(write(far_end, "again", 5) == 5);
		CHECK(wait_for(&s, 5) == 5);
		CHECK(serial_recv(&s) == 'a');
		close(far_end);
	}

	/* opening another closes this one */
	CHECK(serial_open(&s, SERIAL_PTY, err, sizeof err) && s.pty);
	CHECK(s.in_count == 0 && s.out_count == 0);
	serial_free(&s);
	CHECK(!serial_is_open(&s));
	serial_free(&s);                        /* (twice is fine) */
}

/* The Mac's side as nk.c joins it: the SCC's channel B, its characters and lines, and the format Mac OS programs */
static void to_serial(void *ctx, uint8_t byte, uint64_t tb)
{
	(void)tb;
	serial_send(ctx, byte);
}

static int from_serial(void *ctx, uint64_t tb)
{
	(void)tb;
	return serial_recv(ctx);
}

static void lines_to_serial(void *ctx, bool dtr, bool rts, uint64_t tb)
{
	(void)tb;
	serial_set_lines(ctx, dtr, rts);
}

static void scc_wr(struct scc *s, uint32_t ctrl, unsigned reg, uint8_t v)
{
	if (reg)
		scc_mmio_ops.write(s, ctrl, 1, reg);
	scc_mmio_ops.write(s, ctrl, 1, v);
}

static void test_scc_channel(void)
{
	enum { B_CTRL = 0x1000, B_DATA = 0x1010 };
	const uint32_t hz = 16600000;
	char path[128], err[300];
	int master = fake_device(path, sizeof path);
	CHECK(master >= 0);
	if (master < 0)
		return;
	static struct serial dev;
	static struct scc scc;
	serial_init(&dev);
	scc_init(&scc, hz);
	scc_attach(&scc, SCC_B, &(struct scc_port){ to_serial, from_serial, lines_to_serial, &dev });
	CHECK(serial_open(&dev, path, err, sizeof err));

	/* Mac OS's driver opens the port: 19200 bits a second, 7 data bits, even parity, 2 stop bits */
	scc_wr(&scc, B_CTRL, 9, 0x40);
	scc_wr(&scc, B_CTRL, 4, 0x4F);                  /* x16, 2 stop bits, even parity */
	scc_wr(&scc, B_CTRL, 3, 0x40);                  /* 7 bits */
	scc_wr(&scc, B_CTRL, 5, 0x22);                  /* 7 bits, RTS */
	scc_wr(&scc, B_CTRL, 11, 0x50);
	scc_wr(&scc, B_CTRL, 12, 4);                    /* 3.6864 MHz / (2 * 6) / 16 = 19200 */
	scc_wr(&scc, B_CTRL, 13, 0);
	scc_wr(&scc, B_CTRL, 14, 0x01);
	scc_wr(&scc, B_CTRL, 3, 0x41);
	scc_wr(&scc, B_CTRL, 5, 0x2A);                  /* 7 bits, RTS, transmitter on */
	CHECK(dev.rts && !dev.dtr);
	const struct scc_format f = scc_format(&scc, SCC_B);
	CHECK(f.rate == 19200 && f.data == 7 && f.parity == 2 && f.stop == 4);
	serial_set_format(&dev, &(struct serial_format){ f.rate, f.data, (enum serial_parity)f.parity, f.stop });
	struct termios t;
	CHECK(tcgetattr(master, &t) == 0 && frame_is(&t, B19200, CS7, true, false, true));

	/* a character the Mac sends comes out of the device when its character time has passed */
	scc_mmio_ops.write(&scc, B_DATA, 1, 'Q');
	uint8_t buf[16];
	CHECK(take(master, buf, sizeof buf) == 0);
	scc_set_time(&scc, scc.tb + scc_char_time(&scc, SCC_B, false));
	CHECK(take(master, buf, sizeof buf) == 1 && buf[0] == 'Q');

	/* what the device sends is the Mac's, character by character at the programmed rate */
	CHECK(write(master, "yes", 3) == 3);
	CHECK(wait_for(&dev, 3) == 3);
	scc_rx_ready(&scc, SCC_B);
	scc_set_time(&scc, scc.tb + 3 * scc_char_time(&scc, SCC_B, true));
	CHECK(scc_mmio_ops.read(&scc, B_DATA, 1) == 'y' && scc_mmio_ops.read(&scc, B_DATA, 1) == 'e' &&
	      scc_mmio_ops.read(&scc, B_DATA, 1) == 's');

	/* the Mac drops its lines when it closes the port */
	scc_wr(&scc, B_CTRL, 5, 0x00);
	CHECK(!dev.dtr && !dev.rts);
	serial_free(&dev);
	close(master);
}

static void test_list(void)
{
	static char names[64][SERIAL_PATH];
	unsigned n = serial_list(names, 64);
	bool sorted = true, absolute = true;
	for (unsigned k = 0; k < n; k++) {
		absolute &= !strncmp(names[k], "/dev/", 5);
		if (k && strcmp(names[k - 1], names[k]) > 0)
			sorted = false;
	}
	CHECK(sorted && absolute);              /* (what's there depends on the host's hardware) */
	CHECK(serial_list(names, 0) == 0);
}

void test_serial(void)
{
	test_specs();
	test_open_fails();
	test_device();
	test_format();
	test_pty();
	test_scc_channel();
	test_list();
}
