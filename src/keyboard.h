/*
 * The Apple keyboards the Mac can have. ADB tells them apart by their handler ID, which Mac OS reads as it starts
 * up, and picks its key map by. An ISO keyboard has a key more than an ANSI one, and the two next to left Shift
 * and left of 1 have each other's codes (Mac OS's keyboard layouts are made for that).
 */
#ifndef BLUE_KEYBOARD_H
#define BLUE_KEYBOARD_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

enum { KEYBOARD_DEFAULT = 2 };  /* (a handler ID, as all of these) */

/* Saved by name, so menu order can change without affecting a Mac. */
static const struct keyboard_kind {
	uint8_t handler;
	const char *name;
	const char *label;
} keyboard_kinds[] = {
	{ 2, "extended", "US (ANSI) - Apple Extended Keyboard" },
	{ 1, "standard", "US (ANSI) - Apple Standard Keyboard" },
	{ 5, "extended-iso", "International (ISO) - Extended" },
	{ 4, "standard-iso", "International (ISO) - Standard" },
};

enum { KEYBOARD_KINDS = sizeof keyboard_kinds / sizeof keyboard_kinds[0] };

/* (0, not given, is the default) */
static inline int keyboard_index(unsigned handler)
{
	if (!handler)
		handler = KEYBOARD_DEFAULT;
	for (int k = 0; k < KEYBOARD_KINDS; k++)
		if (keyboard_kinds[k].handler == handler)
			return k;
	return -1;
}

static inline bool keyboard_is_iso(unsigned handler)
{
	return handler == 4 || handler == 5;
}

#endif
