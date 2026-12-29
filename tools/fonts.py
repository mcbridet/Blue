#!/usr/bin/env python3
"""
Makes src/font_data.inc, the window's font, from
third_party/fonts/ChicagoFLF.ttf with Blue's own lettering. The TrueType file is LZSS-packed as
lzss_decode() reads it (src/font.c unpacks it). The output is committed,
so building Blue needs nothing more.

  tools/fonts.py    # regeneration only: pip install fonttools
"""

import io
import os
import struct
import sys

from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.ttLib import TTFont

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from icons import ROOT, c_bytes, lzss_decode, lzss_encode  # noqa: E402

FONT = os.path.join('third_party', 'fonts', 'ChicagoFLF.ttf')

# Blue's interpretation of the Platinum system lettering. Each hex byte is
# one scanline, most significant occupied column first. Caps are nine pixels
# tall, lowercase seven, with two more rows for descenders. Narrow strokes
# on the diagonals and crossbars keep the counters open at actual size.
LETTERS = {
    'A': '1c366363637f636363', 'B': '3e3333333e3333333e',
    'C': '0f183060606030180f', 'D': '7c666363636363667c',
    'E': '3f3030303e3030303f', 'F': '3f3030303e30303030',
    'G': '1f306060676363331f', 'H': '636363637f63636363',
    'I': '030303030303030303', 'J': '03030303030303331e',
    'K': '63666c7870786c6663', 'L': '30303030303030303f',
    'M': 'c3e7e7dbdbdbc3c3c3', 'N': '6373737b6b6f676763',
    'O': '3c66c3c3c3c3c3663c', 'P': '3e3333333e30303030',
    'Q': '3c66c3c3c3c3cb663c0603', 'R': '7c6666667c6c666663',
    'S': '1f3030301e0303033e', 'T': '3f0c0c0c0c0c0c0c0c',
    'U': '63636363636363633e', 'V': '63636333331e1e0c0c',
    'W': 'c3c3c3dbdbdb7e6666', 'X': '6363361c1c1c366363',
    'Y': '3333331e0c0c0c0c0c', 'Z': '3f0306060c1818303f',
    'a': '00001e03031f33331f', 'b': '30303e33333333333e',
    'c': '00000f18181818180f', 'd': '03031f33333333331f',
    'e': '00001e33333f30301f', 'f': '070c1f0c0c0c0c0c0c',
    'g': '00001f33333333331f031e', 'h': '30303e333333333333',
    'i': '030003030303030303', 'j': '030003030303030303031e',
    'k': '303033363c383c3633', 'l': '030303030303030303',
    'm': '0000fedbdbdbdbdbdb', 'n': '00003e333333333333',
    'o': '00001e33333333331e', 'p': '00003e33333333333e3030',
    'q': '00001f33333333331f0303', 'r': '00001f181818181818',
    's': '00000f18180e03031e', 't': '0c0c1f0c0c0c0c0c07',
    'u': '00003333333333331f', 'v': '00003333331e1e0c0c',
    'w': '0000c3c3dbdbdb7e66', 'x': '000033331e0c1e3333',
    'y': '00003333333333331f031e', 'z': '00001f03060c18181f',
    '0': '1e333333333333331e', '1': '03070f030303030303',
    '2': '1e330303060c18303f', '3': '3e0303031e0303033e',
    '4': '060e1e1636263f0606', '5': '3f3030303e0303033e',
    '6': '0e1830303e3333331e', '7': '3f030306060c0c1818',
    '8': '1e3333331e3333331e', '9': '1e3333331f0303061c',
}


def platinum():
    font = TTFont(os.path.join(ROOT, FONT), recalcTimestamp=False)
    cmap = font.getBestCmap()
    units = font['head'].unitsPerEm

    def point(x, y):
        return round(x * units / 12), round((9 - y) * units / 12)

    for char, pattern in LETTERS.items():
        rows = bytes.fromhex(pattern)
        width = max(rows).bit_length()
        advance = 7 if char.isdigit() else width + (2 if char in 'Iil' else 1)
        left = (advance - width) // 2
        pen = TTGlyphPen(None)
        for y, row in enumerate(rows):
            x = 0
            while x < width:
                if not row & (1 << (width - x - 1)):
                    x += 1
                    continue
                start = x
                while x < width and row & (1 << (width - x - 1)):
                    x += 1
                pen.moveTo(point(left + start, y))
                pen.lineTo(point(left + x, y))
                pen.lineTo(point(left + x, y + 1))
                pen.lineTo(point(left + start, y + 1))
                pen.closePath()
        glyph = cmap[ord(char)]
        font['glyf'][glyph] = pen.glyph()
        font['hmtx'][glyph] = point(advance, 0)[0], point(left, 0)[0]
    names = {1: 'Blue Platinum', 3: 'Blue Platinum 1.0', 4: 'Blue Platinum', 5: 'Version 1.0', 6: 'BluePlatinum'}
    for record in font['name'].names:
        if record.nameID in names:
            record.string = names[record.nameID].encode(record.getEncoding())
    result = io.BytesIO()
    font.save(result)
    return result.getvalue()


def em_scale(ttf):
    """
    Its em over its height from ascent to descent, what Dear ImGui sizes
    fonts by: what size n is scaled by to have an em of n pixels
    """
    tables = {}
    for k in range(struct.unpack('>H', ttf[4:6])[0]):
        tag, _, at, _ = struct.unpack('>4sIII', ttf[12 + 16 * k:28 + 16 * k])
        tables[tag] = at
    units = struct.unpack('>H', ttf[tables[b'head'] + 18:tables[b'head'] + 20])[0]
    ascent, descent = struct.unpack('>hh', ttf[tables[b'hhea'] + 4:tables[b'hhea'] + 8])
    return (ascent - descent) / units


def main():
    ttf = platinum()
    packed = lzss_encode(ttf)
    assert lzss_decode(packed, len(ttf)) == ttf
    out = os.path.join(ROOT, 'src', 'font_data.inc')
    with open(out, 'w') as f:
        f.write(f'/* Generated by tools/fonts.py from {FONT}: not to be edited. */\n')
        f.write('/* Blue Platinum, based on ChicagoFLF (see third_party/fonts/README), LZSS-packed */\n')
        f.write(f'#define FONT_TTF_SIZE {len(ttf)}u\n')
        f.write(f'#define FONT_EM_SCALE {em_scale(ttf):.6g}f\n')
        f.write(c_bytes('font_lzss', packed))
    print(f'fonts: {os.path.relpath(out, ROOT)} ({len(packed)} bytes for {len(ttf)})')


if __name__ == '__main__':
    main()
