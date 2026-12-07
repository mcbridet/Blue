/*
 * QuickDraw regions in guest memory, decoded a scanline at a time going down.
 *
 * A Region handle points to its byte length (16-bit), its bounding box
 * (top, left, bottom, right), and, if its length exceeds 10 bytes, the rows
 * where insideness changes: each row is its y, the x coordinates where
 * insideness flips in ascending order, and 32767; a final 32767 ends the
 * region.
 */
#ifndef BLUE_REGION_H
#define BLUE_REGION_H

#include <stdbool.h>
#include <stdint.h>

#include "mem.h"

#define REGION_POINTS 256               /* inversion points on a row (more: its bounding box) */
#define REGION_MAX_SPANS (REGION_POINTS / 2)

struct region {
	struct mem *m;
	int top, left, bottom, right;
	bool rect;
	uint32_t at, end;               /* the rows' changes not yet applied */
	int16_t x[REGION_POINTS];       /* the flips so far, in order */
	unsigned n;
};

/* Opens a QuickDraw RgnHandle in guest memory; false if the handle or header can't be read. */
bool region_open(struct region *r, struct mem *m, uint32_t handle);

/*
 * Row y's spans [x0, x1) as pairs in `spans` (up to `max` pairs; rows must be
 * asked for in non-decreasing y order). Returns how many spans were written.
 */
unsigned region_row(struct region *r, int y, int *spans, unsigned max);

/* The spans in both sorted lists `a` (`na` pairs) and `b` (`nb` pairs), into `out` (up to `max` pairs). */
unsigned region_intersect(const int *a, unsigned na, const int *b, unsigned nb, int *out, unsigned max);

#endif
