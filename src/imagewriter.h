/* System 7's ImageWriter driver, on the printer port. The driver asks
 * for the printer's ID, sends one job and drops DTR when it closes. */
#ifndef BLUE_IMAGEWRITER_H
#define BLUE_IMAGEWRITER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

struct imagewriter {
	uint8_t *bytes;
	size_t len, capacity;
	bool escape, receiving, failed;
	unsigned reply;
};

/* True when the SCC should start reading the identification reply. */
bool imagewriter_send(struct imagewriter *iw, uint8_t byte);
int imagewriter_recv(struct imagewriter *iw);
void imagewriter_reset(struct imagewriter *iw);

/* Converts one complete graphics job into PostScript for the PDF queue.
 * Returns NULL on success or an explanation. Discard the file on error. */
const char *imagewriter_render(const struct imagewriter *iw, FILE *out);

#endif
