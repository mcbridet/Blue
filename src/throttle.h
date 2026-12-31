#ifndef BLUE_THROTTLE_H
#define BLUE_THROTTLE_H

#include <stdint.h>

/* Saved by nominal MHz, so menu order can change without affecting a Mac. */
static const struct cpu_preset {
	unsigned mhz;
	const char *label;
} cpu_presets[] = {
	{ 0, "Unlimited" },
	{ 8, "68k: 8 MHz - Macintosh SE / Plus" },
	{ 16, "68k: 16 MHz - Macintosh II" },
	{ 25, "68k: 25 MHz - Macintosh IIci" },
	{ 33, "68k: 33 MHz - Quadra 650" },
	{ 40, "68k: 40 MHz - Macintosh IIfx" },
	{ 60, "PowerPC: 60 MHz - Power Mac 6100" },
	{ 66, "PowerPC: 66 MHz - Power Mac 7100" },
	{ 80, "PowerPC: 80 MHz - Power Mac 8100" },
	{ 100, "PowerPC: 100 MHz - Power Mac 7500" },
	{ 120, "PowerPC: 120 MHz - Power Mac 8500" },
	{ 150, "PowerPC: 150 MHz - Power Mac 8500" },
	{ 180, "PowerPC: 180 MHz - Power Mac 9500" },
	{ 200, "PowerPC: 200 MHz - Power Mac 9600" },
	{ 233, "PowerPC: 233 MHz - iMac G3" },
	{ 266, "PowerPC: 266 MHz - iMac G3" },
	{ 300, "PowerPC: 300 MHz - Power Mac G3" },
	{ 350, "PowerPC: 350 MHz - Blue & White G3" },
	{ 400, "PowerPC: 400 MHz - Power Mac G4" },
	{ 450, "PowerPC: 450 MHz - Power Mac G4" },
	{ 500, "PowerPC: 500 MHz - Power Mac G4" },
	{ 733, "PowerPC: 733 MHz - Power Mac G4" },
	{ 1000, "PowerPC: 1 GHz - Power Mac G4" },
};

enum { CPU_PRESETS = sizeof cpu_presets / sizeof cpu_presets[0] };

static inline int cpu_preset_index(unsigned mhz)
{
	for (int k = 0; k < CPU_PRESETS; k++)
		if (cpu_presets[k].mhz == mhz)
			return k;
	return -1;
}

/* The SE budget is 5 million guest PPC instructions/second. Scale the
 * other 68k presets by clock ratio. For PowerPC allow one instruction
 * per nominal cycle. Carry fractions across short kernel calls. */
static inline uint64_t throttle_ns(unsigned mhz, uint64_t instructions, unsigned *fraction)
{
	if (!mhz)
		return 0;
	uint64_t ticks = instructions * (mhz <= 40 ? 1600 : 1000) + *fraction;
	*fraction = (unsigned)(ticks % mhz);
	return ticks / mhz;
}

#endif
