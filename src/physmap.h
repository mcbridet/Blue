/*
 * Logical pages pointed at other physical pages, as the VM Manager's
 * MarkResident (7) and SetPTEntryGivenPage (20) calls do on a real
 * NanoKernel. Blue's logical and physical RAM are the same, so a page is
 * aliased by copy: while it's mapped elsewhere it holds a copy of that
 * physical page, and when it's put back what was written to it goes to the
 * physical page and the page gets its own contents again. Code (the ROM at
 * startup, Virtual PC) uses this briefly, to read or write a word of
 * physical memory, so a copy is as good as a mapping.
 */
#ifndef BLUE_PHYSMAP_H
#define BLUE_PHYSMAP_H

#include <stdbool.h>
#include <stdint.h>

#include "mem.h"

#define PHYSMAP_SLOTS 8

/* What a physical page holds, and where writes to it go */
struct physmap_ops {
	void (*read)(void *ctx, uint32_t phys_page, uint8_t *page);
	void (*write)(void *ctx, uint32_t phys_page, uint32_t offset, const uint8_t *data, uint32_t len);
	void *ctx;
};

struct physmap_slot {
	bool used;
	uint32_t page, phys;
	uint8_t saved[MEM_PAGE_SIZE];   /* the page's own contents */
	uint8_t loaded[MEM_PAGE_SIZE];  /* the physical page's, as copied in */
};

struct physmap {
	struct physmap_slot slot[PHYSMAP_SLOTS];
	unsigned long maps, unmaps, written;    /* (bytes written back) */
	bool log;
};

/* The physical page logical RAM page `page` is mapped to (itself unless aliased) */
uint32_t physmap_phys(const struct physmap *p, uint32_t page);

/*
 * Maps `page` to physical page `phys` (or back to itself, if they're the
 * same). False if every slot is in use.
 */
bool physmap_map(struct physmap *p, struct mem *mem, const struct physmap_ops *ops, uint32_t page, uint32_t phys);

/* Puts `page` back (MarkBacking: the page is no longer resident anywhere) */
void physmap_unmap(struct physmap *p, struct mem *mem, const struct physmap_ops *ops, uint32_t page);

#endif
