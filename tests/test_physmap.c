#include <string.h>

#include "../src/mem.h"
#include "../src/physmap.h"
#include "test.h"

#define RAM_SIZE 0x10000u

/* A fake physical memory: pages 0x100 and 0x101, the rest reads as zero */
static uint8_t phys[2][MEM_PAGE_SIZE];
static unsigned writes;

static void fake_read(void *ctx, uint32_t page, uint8_t *buf)
{
	(void)ctx;
	if (page == 0x100 || page == 0x101)
		memcpy(buf, phys[page - 0x100], MEM_PAGE_SIZE);
	else
		memset(buf, 0, MEM_PAGE_SIZE);
}

static void fake_write(void *ctx, uint32_t page, uint32_t off, const uint8_t *data, uint32_t len)
{
	(void)ctx;
	writes++;
	if (page == 0x100 || page == 0x101)
		memcpy(phys[page - 0x100] + off, data, len);
}

void test_physmap(void)
{
	struct mem mem;
	if (mem_init(&mem)) {
		CHECK(!"mem_init failed");
		return;
	}
	mem_map(&mem, 0, RAM_SIZE, MEM_RWX);
	static struct physmap pm;
	const struct physmap_ops ops = { fake_read, fake_write, NULL };
	memset(phys, 0x11, sizeof phys);
	memset(mem_ptr(&mem, 0x3000), 0xAA, MEM_PAGE_SIZE);

	/* Unaliased pages are their own physical pages; mapping a page to itself does nothing */
	CHECK_EQ(physmap_phys(&pm, 3), 3u);
	CHECK(physmap_map(&pm, &mem, &ops, 3, 3));
	CHECK_EQ(pm.maps, 0ul);
	physmap_unmap(&pm, &mem, &ops, 3);
	CHECK_EQ(pm.unmaps, 0ul);

	/* Mapped elsewhere, the page holds that physical page; written, the write goes there when it's put back */
	CHECK(physmap_map(&pm, &mem, &ops, 3, 0x100));
	CHECK_EQ(physmap_phys(&pm, 3), 0x100u);
	CHECK_EQ(mem_r32(&mem, 0x3450), 0x11111111u);
	mem_w32(&mem, 0x3450, 0x12345678u);
	CHECK(physmap_map(&pm, &mem, &ops, 3, 3));
	CHECK_EQ(physmap_phys(&pm, 3), 3u);
	CHECK_EQ(writes, 1u);
	CHECK_EQ(be32(phys[0] + 0x450), 0x12345678u);
	CHECK_EQ(be32(phys[0] + 0x454), 0x11111111u);
	CHECK_EQ(mem_r32(&mem, 0x3450), 0xAAAAAAAAu);

	/* Remapped straight to another physical page: the first gets its writes, the page the second's contents */
	CHECK(physmap_map(&pm, &mem, &ops, 3, 0x100));
	mem_w8(&mem, 0x3000, 0x55);
	CHECK(physmap_map(&pm, &mem, &ops, 3, 0x101));
	CHECK_EQ(phys[0][0], 0x55);
	CHECK_EQ(mem_r8(&mem, 0x3000), 0x11);
	physmap_unmap(&pm, &mem, &ops, 3);      /* (MarkBacking) */
	CHECK_EQ(mem_r8(&mem, 0x3000), 0xAA);
	CHECK_EQ(phys[1][0], 0x11);

	/* Only so many pages at once */
	for (uint32_t k = 0; k < PHYSMAP_SLOTS; k++)
		CHECK(physmap_map(&pm, &mem, &ops, k + 4, 0x100));
	CHECK(!physmap_map(&pm, &mem, &ops, 2, 0x100));
	for (uint32_t k = 0; k < PHYSMAP_SLOTS; k++)
		physmap_unmap(&pm, &mem, &ops, k + 4);
	CHECK(physmap_map(&pm, &mem, &ops, 2, 0x100));
	physmap_unmap(&pm, &mem, &ops, 2);
	mem_free(&mem);
}
