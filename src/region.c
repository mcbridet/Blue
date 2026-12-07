#include "region.h"

#include <string.h>

static bool readable(struct mem *m, uint32_t addr, uint32_t len)
{
	if (!len)
		return true;
	if (addr + len - 1 < addr)
		return false;
	while (len) {
		uint32_t n = MEM_PAGE_SIZE - (addr & (MEM_PAGE_SIZE - 1));
		n = n < len ? n : len;
		if (!mem_ok(m, addr, n, MEM_R))
			return false;
		addr += n;
		len -= n;
	}
	return true;
}

bool region_open(struct region *r, struct mem *m, uint32_t handle)
{
	memset(r, 0, sizeof *r);
	r->m = m;
	if (!mem_ok(m, handle, 4, MEM_R))
		return false;
	uint32_t p = mem_r32(m, handle);
	if (!mem_ok(m, p, 10, MEM_R))
		return false;
	uint32_t size = mem_r16(m, p);
	if (size < 10)
		return false;
	r->top = (int16_t)mem_r16(m, p + 2);
	r->left = (int16_t)mem_r16(m, p + 4);
	r->bottom = (int16_t)mem_r16(m, p + 6);
	r->right = (int16_t)mem_r16(m, p + 8);
	r->rect = size == 10 || !readable(m, p, size);
	r->at = p + 10;
	r->end = p + size;
	return true;
}

/* Flips at these x (in order) toggled into the row's */
static void region_flip(struct region *r, const int16_t *x, unsigned n)
{
	int16_t out[REGION_POINTS];
	unsigned i = 0, j = 0, k = 0;
	while ((i < r->n || j < n) && k < REGION_POINTS) {
		if (j == n || (i < r->n && r->x[i] < x[j])) {
			out[k++] = r->x[i++];
		} else if (i == r->n || x[j] < r->x[i]) {
			out[k++] = x[j++];
		} else {                        /* (the same x twice: no flip) */
			i++;
			j++;
		}
	}
	if (i < r->n || j < n) {                /* (too many: the bounding box from here) */
		r->rect = true;
		return;
	}
	memcpy(r->x, out, k * sizeof *out);
	r->n = k;
}

unsigned region_row(struct region *r, int y, int *spans, unsigned max)
{
	if (y < r->top || y >= r->bottom || r->left >= r->right)
		return 0;
	if (!r->rect) {
		while (r->at + 2 <= r->end) {
			int ry = (int16_t)mem_r16(r->m, r->at);
			if (ry == 32767 || ry > y)
				break;
			int16_t x[REGION_POINTS];
			unsigned n = 0;
			uint32_t p = r->at + 2;
			while (p + 2 <= r->end && mem_r16(r->m, p) != 32767) {
				if (n < REGION_POINTS)
					x[n++] = (int16_t)mem_r16(r->m, p);
				p += 2;
			}
			r->at = p + 2;
			region_flip(r, x, n);
			if (r->rect)
				break;
		}
	}
	if (r->rect) {
		if (!max)
			return 0;
		spans[0] = r->left;
		spans[1] = r->right;
		return 1;
	}
	unsigned k = 0;
	for (unsigned i = 0; i + 1 < r->n && k < max; i += 2, k++) {
		spans[2 * k] = r->x[i];
		spans[2 * k + 1] = r->x[i + 1];
	}
	return k;
}

unsigned region_intersect(const int *a, unsigned na, const int *b, unsigned nb, int *out, unsigned max)
{
	unsigned i = 0, j = 0, k = 0;
	while (i < na && j < nb && k < max) {
		int l = a[2 * i] > b[2 * j] ? a[2 * i] : b[2 * j];
		int r = a[2 * i + 1] < b[2 * j + 1] ? a[2 * i + 1] : b[2 * j + 1];
		if (l < r) {
			out[2 * k] = l;
			out[2 * k + 1] = r;
			k++;
		}
		if (a[2 * i + 1] < b[2 * j + 1])
			i++;
		else
			j++;
	}
	return k;
}
