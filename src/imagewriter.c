#include "imagewriter.h"

#include <stdlib.h>
#include <string.h>

#define ESC 27
#define JOB_LIMIT (8u << 20)
#define PAGE_LIMIT 256u

/* ImageWriter II, narrow carriage, automatic sheet feeder, black ribbon. */
static const char identity[] = "IW10F\r";

bool imagewriter_send(struct imagewriter *iw, uint8_t byte)
{
	/* Ignore unrelated traffic (particularly LocalTalk at startup). Once
	 * printing, even ESC '?' can be two columns of graphics. */
	if (!iw->receiving) {
		iw->receiving = iw->escape && byte == '?';
		iw->escape = byte == ESC;
		if (iw->receiving)
			iw->reply = sizeof identity - 1;
		return iw->receiving;
	}
	if (iw->failed)
		return false;
	if (iw->len == iw->capacity) {
		size_t n = iw->capacity ? iw->capacity * 2 : 4096;
		uint8_t *data = n <= JOB_LIMIT ? realloc(iw->bytes, n) : NULL;
		if (!data) {
			iw->failed = true;
			return false;
		}
		iw->bytes = data;
		iw->capacity = n;
	}
	iw->bytes[iw->len++] = byte;
	return false;
}

int imagewriter_recv(struct imagewriter *iw)
{
	if (!iw->reply)
		return -1;
	return identity[sizeof identity - 1 - (iw->reply--)];
}

void imagewriter_reset(struct imagewriter *iw)
{
	free(iw->bytes);
	memset(iw, 0, sizeof *iw);
}

/* One byte per column, low bit at the top. Work in 160 x 144 dpi units.
 * Faster prints 80 x 72 dpi. Best interleaves two 160 x 72 passes one
 * unit apart. The transposed image matrix makes each column a scanline;
 * imagemask leaves the other pass's dots intact. Only hex reaches the
 * PostScript interpreter, even for arbitrary binary graphics data. */
static void band(FILE *out, unsigned x, unsigned y, unsigned pitch, const uint8_t *data, unsigned count)
{
	static const char hex[] = "0123456789abcdef";
	fprintf(out, "gsave %u %u translate %u 1 scale 16 %u true [0 1 1 0 0 0] <\n", x, y, pitch, count);
	for (unsigned k = 0; k < count; k++) {
		unsigned dots = 0;
		for (unsigned pin = 0; pin < 8; pin++)
			dots = (dots << 2) | ((data[k] >> pin & 1) ? (pitch == 2 ? 3u : 2u) : 0u);
		for (int shift = 12; shift >= 0; shift -= 4)
			fputc(hex[dots >> shift & 15], out);
		if (k % 32 == 31)
			fputc('\n', out);
	}
	fputs("> imagemask grestore\n", out);
}

const char *imagewriter_render(const struct imagewriter *iw, FILE *out)
{
	const char *incomplete = "Incomplete ImageWriter job.";
	const char *unsupported = "Choose Faster or Best, black and white, and Automatic paper feed in ImageWriter.";
	if (iw->failed)
		return "ImageWriter job too large or out of memory.";
	if (!iw->len)
		return incomplete;
	const uint8_t *p = iw->bytes, *end = p + iw->len;
	unsigned height = 0, feed = 0, pages = 0, x = 0, y = 0, step = 0, pitch = 0;
	bool reverse = false, marked = false, graphics = false;
	fputs("%!PS-Adobe-3.0\n%%Title: ImageWriter\n%%Pages: (atend)\n%%EndComments\n", out);
	while (p < end) {
		unsigned c = *p++;
		if (c == '\r') {
			x = 0;
			continue;
		}
		if (c == '\n') {
			if (!feed || (reverse && y < step))
				return unsupported;
			y = reverse ? y - step : y + step;
			if (y >= feed) {
				if (y != feed || ++pages > PAGE_LIMIT)
					return unsupported;
				if (marked)
					fputs("grestore\n", out);
				fputs("showpage\n", out);
				marked = false;
				x = y = 0;
			}
			continue;
		}
		if (c != ESC)
			return unsupported;
		if (p == end)
			return incomplete;
		unsigned op = *p++, value = 0;
		unsigned digits = op == 'T' ? 2 : op == 'K' ? 1 : op == 'F' || op == 'G' || op == 'H' ? 4 : 0;
		for (unsigned k = 0; k < digits; k++) {
			if (p == end || *p < '0' || *p > '9')
				return incomplete;
			value = value * 10 + (*p++ - '0');
		}
		switch (op) {
		case 'H':
			/* The driver gives the paper length first, then the feeder
			 * travel. Each sheet also has a half-inch loading advance. */
			if (value < 576 || value > 2304 || pages || y || feed)
				return unsupported;
			if (!height) {
				height = value;
				fprintf(out, "<< /PageSize [612 %u 2 div] >> setpagedevice\n", height);
			} else {
				feed = value + 72;
			}
			break;
		case 'T': step = value; break;
		case 'r': reverse = true; break;
		case 'f': reverse = false; break;
		case 'N': pitch = 2; break;
		case 'P': pitch = 1; break;
		case 'F': x = value * pitch; break;
		case 'K':
			if (value)
				return unsupported;
			break;
		case 'G':
			if ((size_t)(end - p) < value)
				return incomplete;
			if (!value || !pitch || !feed || x + value * pitch > 1280 || y >= height)
				return unsupported;
			if (!marked) {
				fprintf(out, "%%%%Page: %u %u\ngsave 18 %u 2 div translate 0.45 -0.5 scale\n",
					pages + 1, pages + 1, height);
				marked = true;
			}
			band(out, x, y, pitch, p, value);
			graphics = true;
			x += value * pitch;
			p += value;
			break;
		case '!': case '"': case '<': case '>': case 'O': case 'E': break;
		case 'o':
			while (p < end && (*p == 0 || *p == ' '))
				p++;
			if (p != end || !pages || y || marked || !graphics)
				return incomplete;
			fprintf(out, "%%%%Trailer\n%%%%Pages: %u\n%%%%EOF\n", pages);
			return ferror(out) ? "Can't write the ImageWriter job." : NULL;
		default: return unsupported;
		}
	}
	return incomplete;
}
