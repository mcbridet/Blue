/*
 * Blue Platinum, the window's font. tools/fonts.py draws the lettering
 * and uses ChicagoFLF (third_party/fonts) for the rest of the character set.
 */
#ifndef BLUE_FONT_H
#define BLUE_FONT_H

#include <stddef.h>
#include <stdint.h>

/* The TrueType file, unpacked (to free(); *size is its length); NULL if it doesn't unpack */
uint8_t *font_ttf(size_t *size);

/*
 * What a size (its height from ascent to descent, as Dear ImGui has it) is
 * scaled by to be the font's em: Blue Platinum uses a grid of 12 to the
 * em, so at 12 pixels to the em (24 on high-density displays) its strokes
 * are whole pixels.
 */
extern const float font_em_scale;

#endif
