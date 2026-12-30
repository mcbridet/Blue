/*
 * The Mac's serial port, on the host: a serial device (a USB serial adapter's, say), or a pseudo-terminal
 * Blue makes for other programs to open (a terminal program, socat: whatever the Mac is to talk to). Real time
 * only, as Ethernet and the modem: instruction-time runs have no host to talk to.
 *
 * The iMac has no serial port, but its SCC's channel B is the infrared port's (see scc.h), and Blue gives
 * that channel to this: Mac OS's serial driver (.BIn and .BOut, the "Printer Port") sends and receives
 * through it as through any port. The SCC paces the characters in guest time at the bit rate Mac OS programs;
 * here they're passed on at once and the device sets its own pace, which is the same rate, because the
 * device is set to what Mac OS programmed (serial_set_format(): rate, data bits, parity, stop bits), and its
 * DTR and RTS follow the Mac's and the Mac's DCD and CTS follow the device's.
 */
#ifndef BLUE_SERIAL_H
#define BLUE_SERIAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SERIAL_PATH 256                 /* a device's name, with its end */
#define SERIAL_RING 4096                /* characters either way that wait */
#define SERIAL_PTY "pty"                /* the "device" that makes a pseudo-terminal */
#define SERIAL_IMAGEWRITER "imagewriter" /* the virtual printer on SCC B, handled by nk.c */

enum serial_parity { SERIAL_PARITY_NONE, SERIAL_PARITY_ODD, SERIAL_PARITY_EVEN };

struct serial_format {
	uint32_t rate;                  /* bits a second */
	unsigned data;                  /* data bits, 5 to 8 */
	enum serial_parity parity;
	unsigned stop;                  /* stop bits, in halves: 2 is one, 3 one and a half, 4 two */
};

struct serial {
	int fd;                         /* the device (a pty's master); -1: none open */
	int slave;                      /* a pty's other end, kept open so that it stays up between the programs' opens; else -1 */
	bool pty;
	char path[SERIAL_PATH];         /* the device, or the pty's slave */
	char error[200];                /* why the device went away (it's closed then), once */
	bool lost;                      /* ... and it hasn't been said yet */
	struct serial_format format;    /* as set on it */
	bool formatted;
	bool dtr, rts;                  /* as set on it */
	bool dcd, cts;                  /* as it last said (asserted: true) */
	bool lines_changed;             /* they've changed since serial_lines_changed() last said */
	uint8_t in[SERIAL_RING];        /* from the device, for Mac OS */
	unsigned in_head, in_count;
	uint8_t out[SERIAL_RING];       /* for the device, not written yet */
	unsigned out_head, out_count;
	unsigned long sent, received, dropped;
	void *saved;                    /* the device's settings from before, put back when it's let go (struct termios) */
};

void serial_init(struct serial *s);

/*
 * Opens `spec` (an open one is closed first): SERIAL_PTY makes a pseudo-terminal, else a path of a serial
 * device ("/dev/cu.usbserial-1410", "/dev/ttyUSB0"). The device is raw, 9600 bits a second, 8 bits and no
 * parity until serial_set_format(). False, with why in err, if it can't.
 */
bool serial_open(struct serial *s, const char *spec, char *err, size_t err_size);

void serial_close(struct serial *s);

bool serial_is_open(const struct serial *s);

/* Sets the device's rate, data bits, parity and stop bits (as Mac OS has programmed them), if they're not set already */
void serial_set_format(struct serial *s, const struct serial_format *f);

/* The Mac's DTR and RTS (asserted: true), put on the device's lines if it has them */
void serial_set_lines(struct serial *s, bool dtr, bool rts);

/* A character from Mac OS for the device (dropped if the device can't take any more: counted) */
void serial_send(struct serial *s, uint8_t byte);

/* The next character from the device, or -1 if there's none */
int serial_recv(struct serial *s);

/*
 * Services the device without waiting: writes what waits for it, reads what it has (up to what room is left),
 * and looks at its DCD and CTS. Returns the number of characters that came. If the device has gone away, it's
 * closed and `lost` is set, with `error` to say.
 */
unsigned serial_poll(struct serial *s);

/* Whether DCD or CTS changed since the last call (they're in `dcd` and `cts`) */
bool serial_lines_changed(struct serial *s);

/* The host's serial devices that can be offered to choose from (into names, of SERIAL_PATH each); how many */
unsigned serial_list(char names[][SERIAL_PATH], unsigned max);

/*
 * Whether `spec` is fit for a machine's setting: SERIAL_PTY, SERIAL_IMAGEWRITER or an absolute path (the existence is for
 * serial_open() to say); else why not, in `why`
 */
bool serial_spec_ok(const char *spec, char *why, size_t why_size);

void serial_free(struct serial *s);

#endif
