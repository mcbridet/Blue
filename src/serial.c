#define _GNU_SOURCE                     /* posix_openpt() and cfmakeraw() with glibc */
#include "serial.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#include "say.h"

#ifdef __APPLE__
#define IOSSIOSPEED _IOW('T', 2, speed_t)       /* (IOKit's ioss.h): any rate, for the drivers that take it */
#endif

static const struct {
	uint32_t rate;
	speed_t code;
} speeds[] = {
	{ 50, B50 }, { 75, B75 }, { 110, B110 }, { 134, B134 }, { 150, B150 }, { 200, B200 }, { 300, B300 },
	{ 600, B600 }, { 1200, B1200 }, { 1800, B1800 }, { 2400, B2400 }, { 4800, B4800 }, { 9600, B9600 },
	{ 19200, B19200 }, { 38400, B38400 }, { 57600, B57600 }, { 115200, B115200 }, { 230400, B230400 },
};

void serial_init(struct serial *s)
{
	memset(s, 0, sizeof *s);
	s->fd = s->slave = -1;
	s->dcd = s->cts = true;
}

bool serial_is_open(const struct serial *s)
{
	return s->fd >= 0;
}

/* The fd whose settings are the device's: a pty's own end is the one that's kept open */
static int tty_fd(const struct serial *s)
{
	return s->slave >= 0 ? s->slave : s->fd;
}

static void lose(struct serial *s, const char *why)
{
	say(s->error, sizeof s->error, "The serial port stopped: %s.", why);
	s->lost = true;
	serial_close(s);
}

/* ---- the device's line: rate, data bits, parity, stop bits */

/* The code of the rate the device takes by name that's nearest `rate`; whether it's within 3% (Mac OS's clock makes 57,603 of 57,600) */
static bool speed_code(uint32_t rate, speed_t *code)
{
	unsigned best = 0;
	uint32_t best_diff = UINT32_MAX;
	for (unsigned k = 0; k < sizeof speeds / sizeof speeds[0]; k++) {
		uint32_t diff = speeds[k].rate > rate ? speeds[k].rate - rate : rate - speeds[k].rate;
		if (diff < best_diff) {
			best_diff = diff;
			best = k;
		}
	}
	*code = speeds[best].code;
	return (uint64_t)best_diff * 33 <= speeds[best].rate;
}

static void apply_format(struct serial *s, const struct serial_format *f)
{
	int fd = tty_fd(s);
	struct termios t;
	if (tcgetattr(fd, &t))
		return;
	t.c_cflag &= ~(tcflag_t)(CSIZE | PARENB | PARODD | CSTOPB);
	t.c_cflag |= f->data <= 5 ? CS5 : f->data == 6 ? CS6 : f->data == 7 ? CS7 : CS8;
	if (f->parity != SERIAL_PARITY_NONE)
		t.c_cflag |= PARENB | (f->parity == SERIAL_PARITY_ODD ? PARODD : 0);
	if (f->stop >= 3)                       /* (one and a half is two, as the device's UART has it) */
		t.c_cflag |= CSTOPB;
	speed_t code = B9600;
	const bool named = speed_code(f->rate, &code);
#ifdef __APPLE__
	cfsetspeed(&t, named ? code : (speed_t)f->rate);
	if (tcsetattr(fd, TCSANOW, &t) && !s->pty) {
		speed_t odd = (speed_t)f->rate;         /* (a rate the driver won't take in the termios: IOKit's own way) */
		ioctl(fd, IOSSIOSPEED, &odd);
	}
#else
	(void)named;                            /* (the nearest it names: the others aren't termios' to set) */
	cfsetspeed(&t, code);
	tcsetattr(fd, TCSANOW, &t);
#endif
	s->format = *f;
	s->formatted = true;
}

void serial_set_format(struct serial *s, const struct serial_format *f)
{
	if (s->fd < 0)
		return;
	if (s->formatted && !memcmp(&s->format, f, sizeof *f))
		return;
	apply_format(s, f);
}

/* ---- the lines */

static bool has_modem_lines(const struct serial *s)
{
#ifdef __HAIKU__
	/* TIOCMGET succeeds even on a pty slave opened by its device path. */
	if (!strncmp(s->path, "/dev/tt/", sizeof "/dev/tt/" - 1))
		return false;
#endif
	return !s->pty;
}

static void put_lines(struct serial *s)
{
	if (s->fd < 0 || !has_modem_lines(s))
		return;
	int bits = 0;
	if (ioctl(s->fd, TIOCMGET, &bits))
		return;
	bits &= ~(TIOCM_DTR | TIOCM_RTS);
	bits |= (s->dtr ? TIOCM_DTR : 0) | (s->rts ? TIOCM_RTS : 0);
	ioctl(s->fd, TIOCMSET, &bits);
}

void serial_set_lines(struct serial *s, bool dtr, bool rts)
{
	s->dtr = dtr;
	s->rts = rts;
	put_lines(s);
}

/* What a device says on DCD and CTS (a pty, or one with no lines to read, asserts both) */
static void read_inputs(struct serial *s)
{
	bool dcd = true, cts = true;
	int bits;
	if (has_modem_lines(s) && ioctl(s->fd, TIOCMGET, &bits) == 0) {
		dcd = (bits & TIOCM_CAR) != 0;
		cts = (bits & TIOCM_CTS) != 0;
	}
	if (dcd != s->dcd || cts != s->cts) {
		s->dcd = dcd;
		s->cts = cts;
		s->lines_changed = true;
	}
}

bool serial_lines_changed(struct serial *s)
{
	bool changed = s->lines_changed;
	s->lines_changed = false;
	return changed;
}

/* ---- opening and closing */

static void raw(struct termios *t)
{
	cfmakeraw(t);
	t->c_cflag |= CLOCAL | CREAD;
	t->c_cflag &= ~(tcflag_t)CRTSCTS;       /* (the lines are the Mac's to use) */
	t->c_cc[VMIN] = 0;
	t->c_cc[VTIME] = 0;
}

static bool open_pty(struct serial *s, char *err, size_t size)
{
	int m = posix_openpt(O_RDWR | O_NOCTTY);
	if (m < 0 || grantpt(m) || unlockpt(m)) {
		say(err, size, "Blue can't make a pseudo-terminal: %s.", strerror(errno));
		if (m >= 0)
			close(m);
		return false;
	}
	const char *name = ptsname(m);
	int sl = name ? open(name, O_RDWR | O_NOCTTY | O_CLOEXEC) : -1;
	if (sl < 0) {
		say(err, size, "Blue can't open the pseudo-terminal it made: %s.", strerror(errno));
		close(m);
		return false;
	}
	struct termios t;
	if (!tcgetattr(sl, &t)) {
		raw(&t);
		tcsetattr(sl, TCSANOW, &t);
	}
	fcntl(m, F_SETFL, fcntl(m, F_GETFL) | O_NONBLOCK);
	fcntl(m, F_SETFD, FD_CLOEXEC);
	s->fd = m;
	s->slave = sl;
	s->pty = true;
	say(s->path, sizeof s->path, "%s", name);
	return true;
}

static bool open_device(struct serial *s, const char *path, char *err, size_t size)
{
	int fd = open(path, O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0) {
		int e = errno;
		if (e == ENOENT || e == ENXIO || e == ENODEV)
			say(err, size, "%s isn't there: is the serial adapter plugged in?", path);
		else if (e == EACCES)
#ifdef __APPLE__
			say(err, size, "Blue isn't allowed to open %s.", path);
#else
			say(err, size, "Blue isn't allowed to open %s: your user has to be in the group that owns it (dialout, usually).",
			    path);
#endif
		else if (e == EBUSY)
			say(err, size, "%s is in use by another program.", path);
		else
			say(err, size, "Blue can't open %s: %s.", path, strerror(e));
		return false;
	}
	struct termios t;
	if (!isatty(fd) || tcgetattr(fd, &t)) {
		say(err, size, "%s isn't a serial port.", path);
		close(fd);
		return false;
	}
	ioctl(fd, TIOCEXCL);                    /* (no other program opens it while Blue has it; it's not a reason to fail) */
	struct termios *saved = malloc(sizeof *saved);
	if (saved)
		*saved = t;
	raw(&t);
	tcsetattr(fd, TCSANOW, &t);
	s->fd = fd;
	s->slave = -1;
	s->pty = false;
	s->saved = saved;
	say(s->path, sizeof s->path, "%s", path);
	return true;
}

bool serial_open(struct serial *s, const char *spec, char *err, size_t err_size)
{
	serial_close(s);
	char why[200];
	if (!serial_spec_ok(spec, why, sizeof why)) {
		say(err, err_size, "%s", why);
		return false;
	}
	if (!strcasecmp(spec, SERIAL_IMAGEWRITER)) {
		say(err, err_size, "ImageWriter is a virtual printer.");
		return false;
	}
	bool ok = !strcasecmp(spec, SERIAL_PTY) ? open_pty(s, err, err_size) : open_device(s, spec, err, err_size);
	if (!ok)
		return false;
	s->lost = false;
	s->error[0] = '\0';
	s->formatted = false;
	s->dcd = s->cts = true;
	s->lines_changed = true;                /* (the Mac hears what the device says, first thing) */
	apply_format(s, &(struct serial_format){ 9600, 8, SERIAL_PARITY_NONE, 2 });
	put_lines(s);
	read_inputs(s);
	return true;
}

void serial_close(struct serial *s)
{
	if (s->fd >= 0 && !s->pty && s->saved)
		tcsetattr(s->fd, TCSANOW, (struct termios *)s->saved);
	if (s->slave >= 0)
		close(s->slave);
	if (s->fd >= 0)
		close(s->fd);
	free(s->saved);
	s->saved = NULL;
	s->fd = s->slave = -1;
	s->pty = false;
	s->in_head = s->in_count = s->out_head = s->out_count = 0;
	s->dcd = s->cts = true;
	s->lines_changed = true;                /* (the Mac's inputs go back to asserted) */
	s->formatted = false;
}

void serial_free(struct serial *s)
{
	serial_close(s);
}

/* ---- characters */

/* Writes what waits, as far as the device takes it */
static void flush_out(struct serial *s)
{
	while (s->fd >= 0 && s->out_count) {
		unsigned n = SERIAL_RING - s->out_head;
		if (n > s->out_count)
			n = s->out_count;
		ssize_t w = write(s->fd, s->out + s->out_head, n);
		if (w > 0) {
			s->out_head = (s->out_head + (unsigned)w) % SERIAL_RING;
			s->out_count -= (unsigned)w;
			s->sent += (unsigned long)w;
		} else if (w < 0 && errno == EINTR) {
			continue;
		} else if (w < 0 && errno != EAGAIN) {
			lose(s, strerror(errno));
		} else {
			break;
		}
	}
}

void serial_send(struct serial *s, uint8_t byte)
{
	if (s->fd < 0)
		return;
	if (s->out_count == SERIAL_RING) {
		s->dropped++;
		return;
	}
	s->out[(s->out_head + s->out_count++) % SERIAL_RING] = byte;
	flush_out(s);
}

int serial_recv(struct serial *s)
{
	if (!s->in_count)
		return -1;
	uint8_t b = s->in[s->in_head];
	s->in_head = (s->in_head + 1) % SERIAL_RING;
	s->in_count--;
	return b;
}

unsigned serial_poll(struct serial *s)
{
	if (s->fd < 0)
		return 0;
	flush_out(s);
	unsigned got = 0;
	while (s->fd >= 0 && s->in_count < SERIAL_RING) {
		uint8_t buf[512];
		size_t room = SERIAL_RING - s->in_count;
		ssize_t n = read(s->fd, buf, room < sizeof buf ? room : sizeof buf);
		if (n > 0) {
			for (ssize_t k = 0; k < n; k++)
				s->in[(s->in_head + s->in_count++) % SERIAL_RING] = buf[k];
			s->received += (unsigned long)n;
			got += (unsigned)n;
		} else if (n < 0 && errno == EINTR) {
			continue;
		} else if (n < 0 && errno != EAGAIN) {
			lose(s, strerror(errno));
		} else {
			/* nothing now (a terminal read with no minimum says 0 or EAGAIN) ... or macOS's way of saying a device is gone */
			struct pollfd p = { .fd = s->fd, .events = POLLIN };
			if (n == 0 && poll(&p, 1, 0) > 0 && (p.revents & (POLLHUP | POLLERR)))
				lose(s, "the device went away");
			break;
		}
	}
	if (s->fd >= 0)
		read_inputs(s);
	return got;
}

/* ---- which device */

bool serial_spec_ok(const char *spec, char *why, size_t why_size)
{
	if (!strcasecmp(spec, SERIAL_PTY) || !strcasecmp(spec, SERIAL_IMAGEWRITER))
		return true;
	if (spec[0] != '/') {
		say(why, why_size, "Enter a serial device's path, \"%s\" or \"%s\".", SERIAL_PTY, SERIAL_IMAGEWRITER);
		return false;
	}
	if (strlen(spec) >= SERIAL_PATH) {
		say(why, why_size, "That path is too long.");
		return false;
	}
	for (const char *p = spec; *p; p++)
		if (iscntrl((unsigned char)*p)) {
			say(why, why_size, "That isn't a path.");
			return false;
		}
	return true;
}

static int by_name(const void *a, const void *b)
{
	return strcmp((const char *)a, (const char *)b);
}

unsigned serial_list(char names[][SERIAL_PATH], unsigned max)
{
	DIR *d = opendir("/dev");
	if (!d)
		return 0;
	unsigned n = 0;
	struct dirent *de;
	while (n < max && (de = readdir(d))) {
		const char *name = de->d_name;
#ifdef __APPLE__
		/* the call-out nodes (cu.): the call-in ones (tty.) wait for a carrier; the others are the system's */
		bool ok = !strncmp(name, "cu.", 3) && !strstr(name, "Bluetooth-Incoming") && !strstr(name, "wlan-debug") &&
			  !strstr(name, "debug-console");
#else
		bool ok = !strncmp(name, "ttyUSB", 6) || !strncmp(name, "ttyACM", 6) || !strncmp(name, "ttyAMA", 6);
#endif
		if (ok)
			say(names[n++], SERIAL_PATH, "/dev/%s", name);
	}
	closedir(d);
	qsort(names, n, SERIAL_PATH, by_name);
	return n;
}
