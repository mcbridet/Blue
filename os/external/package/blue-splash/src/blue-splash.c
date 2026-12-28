/*
 * Blue's startup screen on its bootable images: the grey of a Mac starting
 * up, with Blue's icon in the middle, drawn on the kernel's framebuffer
 * (/dev/fb0, or the device named). The system draws it as it starts, and
 * again once the GPU's own driver has the screen; the kernel shows it again
 * whenever no program has the screen (between the launcher and the Mac, and
 * as the system shuts down), since with no text console nothing else draws
 * there. The icon is shown at twice the size on screens 1440 or more high.
 */
#define _DEFAULT_SOURCE
#include <fcntl.h>
#include <linux/fb.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include "icons.h"

#define GREY 0xBF

static uint32_t channel(unsigned value, const struct fb_bitfield *f)
{
	if (!f->length)
		return 0;
	return (uint32_t)(f->length >= 8 ? value << (f->length - 8) : value >> (8 - f->length)) << f->offset;
}

int main(int argc, char **argv)
{
	const char *path = argc > 1 ? argv[1] : "/dev/fb0";
	int fd = open(path, O_RDWR | O_CLOEXEC);
	if (fd < 0) {
		perror(path);
		return 1;
	}
	struct fb_var_screeninfo v;
	struct fb_fix_screeninfo f;
	if (ioctl(fd, FBIOGET_VSCREENINFO, &v) || ioctl(fd, FBIOGET_FSCREENINFO, &f)) {
		perror(path);
		return 1;
	}
	unsigned bytes = v.bits_per_pixel / 8;
	if ((bytes != 2 && bytes != 4) || !v.xres || !v.yres ||
	    (size_t)(v.yoffset + v.yres) * f.line_length > f.smem_len) {
		fprintf(stderr, "%s: a %ux%u screen of %u bits a pixel isn't one drawn on\n", path, v.xres, v.yres,
			v.bits_per_pixel);
		return 1;
	}
	uint8_t *fb = mmap(NULL, f.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	uint8_t *row = malloc((size_t)v.xres * bytes);
	if (fb == MAP_FAILED || !row) {
		perror(path);
		return 1;
	}

	const unsigned char *icon = blue_128;
	unsigned size = BLUE_128_SIZE, scale = 1;
	if (v.yres >= 1440) {
		icon = blue_256;
		size = BLUE_256_SIZE;
	}
	if (v.yres >= 2880)
		scale = 2;
	unsigned shown = size * scale;
	unsigned left = v.xres > shown ? (v.xres - shown) / 2 : 0, top = v.yres > shown ? (v.yres - shown) / 2 : 0;

	for (unsigned y = 0; y < v.yres; y++) {
		for (unsigned x = 0; x < v.xres; x++) {
			unsigned r = GREY, g = GREY, b = GREY;
			if (x >= left && x < left + shown && y >= top && y < top + shown) {
				const unsigned char *p = icon + (((y - top) / scale) * size + (x - left) / scale) * 4;
				r = (p[0] * p[3] + GREY * (255 - p[3]) + 127) / 255;
				g = (p[1] * p[3] + GREY * (255 - p[3]) + 127) / 255;
				b = (p[2] * p[3] + GREY * (255 - p[3]) + 127) / 255;
			}
			uint32_t px = channel(r, &v.red) | channel(g, &v.green) | channel(b, &v.blue) |
				      channel(255, &v.transp);
			memcpy(row + (size_t)x * bytes, bytes == 4 ? (void *)&px : (void *)&(uint16_t){ (uint16_t)px },
			       bytes);
		}
		memcpy(fb + (size_t)(v.yoffset + y) * f.line_length + (size_t)v.xoffset * bytes, row,
		       (size_t)v.xres * bytes);
	}
	ioctl(fd, FBIOBLANK, FB_BLANK_UNBLANK);
	munmap(fb, f.smem_len);
	close(fd);
	return 0;
}
