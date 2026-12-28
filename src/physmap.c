#include "physmap.h"

#include <stdio.h>
#include <string.h>

static struct physmap_slot *find(struct physmap *p, uint32_t page)
{
	for (unsigned k = 0; k < PHYSMAP_SLOTS; k++)
		if (p->slot[k].used && p->slot[k].page == page)
			return &p->slot[k];
	return NULL;
}

uint32_t physmap_phys(const struct physmap *p, uint32_t page)
{
	for (unsigned k = 0; k < PHYSMAP_SLOTS; k++)
		if (p->slot[k].used && p->slot[k].page == page)
			return p->slot[k].phys;
	return page;
}

/* What was written to the page goes to its physical page (only what changed), and the page is itself again */
static void put_back(struct physmap *p, struct mem *mem, const struct physmap_ops *ops, struct physmap_slot *s)
{
	const uint8_t *now = mem_ptr(mem, s->page << MEM_PAGE_SHIFT);
	for (uint32_t k = 0; k < MEM_PAGE_SIZE;) {
		if (now[k] == s->loaded[k]) {
			k++;
			continue;
		}
		uint32_t from = k;
		while (k < MEM_PAGE_SIZE && now[k] != s->loaded[k])
			k++;
		if (p->log)
			printf("physmap: page 0x%05X wrote %u bytes to physical 0x%08X\n", s->page, k - from,
			       s->phys << MEM_PAGE_SHIFT | from);
		ops->write(ops->ctx, s->phys, from, now + from, k - from);
		p->written += k - from;
	}
	mem_load(mem, s->page << MEM_PAGE_SHIFT, s->saved, MEM_PAGE_SIZE);
	s->used = false;
	p->unmaps++;
	if (p->log)
		printf("physmap: page 0x%05X back to itself\n", s->page);
}

void physmap_unmap(struct physmap *p, struct mem *mem, const struct physmap_ops *ops, uint32_t page)
{
	struct physmap_slot *s = find(p, page);
	if (s)
		put_back(p, mem, ops, s);
}

bool physmap_map(struct physmap *p, struct mem *mem, const struct physmap_ops *ops, uint32_t page, uint32_t phys)
{
	struct physmap_slot *s = find(p, page);
	if (s && s->phys == phys)
		return true;
	if (s)
		put_back(p, mem, ops, s);
	if (phys == page)
		return true;
	for (unsigned k = 0; k < PHYSMAP_SLOTS && !s; k++)
		if (!p->slot[k].used)
			s = &p->slot[k];
	if (!s)
		return false;
	uint32_t addr = page << MEM_PAGE_SHIFT;
	memcpy(s->saved, mem_ptr(mem, addr), MEM_PAGE_SIZE);
	ops->read(ops->ctx, phys, s->loaded);
	mem_load(mem, addr, s->loaded, MEM_PAGE_SIZE);
	s->used = true;
	s->page = page;
	s->phys = phys;
	p->maps++;
	if (p->log)
		printf("physmap: page 0x%05X mapped to physical 0x%08X\n", page, phys << MEM_PAGE_SHIFT);
	return true;
}
