#!/usr/bin/env python3
"""The icon an Intel Mac's startup manager (Option at startup) shows for the stick: .VolumeIcon.icns on its EFI
partition, Blue's icon from art/png. Older Macs' firmware draws only the 128-pixel RGB and mask (it32, t8mk); newer
ones the PNGs (ic07, ic08: 128 and 256, for Retina displays).

    mkicns.py ART_PNG_DIR OUT.icns"""
import os
import struct
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../package/blue-splash/src"))
from png2h import decode  # noqa: E402


def packbits(channel):
    """it32's run-length encoding of one channel: runs of 3 to 130 as 0x80 + n - 3, other bytes as n - 1 and them"""
    out, k, n = bytearray(), 0, len(channel)
    while k < n:
        run = 1
        while k + run < n and run < 130 and channel[k + run] == channel[k]:
            run += 1
        if run >= 3:
            out += bytes((0x80 + run - 3, channel[k]))
            k += run
            continue
        start = k
        while k < n and k - start < 128:
            if k + 2 < n and channel[k] == channel[k + 1] == channel[k + 2]:
                break
            k += 1
        out.append(k - start - 1)
        out += channel[start:k]
    return bytes(out)


def entry(kind, data):
    return kind + struct.pack(">I", 8 + len(data)) + data


def main():
    art, out = sys.argv[1], sys.argv[2]
    width, height, rgba = decode(os.path.join(art, "blue-128.png"))
    if (width, height) != (128, 128):
        sys.exit("blue-128.png isn't 128 by 128")
    it32 = b"\0\0\0\0" + b"".join(packbits(rgba[c::4]) for c in range(3))
    body = entry(b"it32", it32) + entry(b"t8mk", rgba[3::4])
    for kind, size in ((b"ic07", 128), (b"ic08", 256)):
        body += entry(kind, open(os.path.join(art, f"blue-{size}.png"), "rb").read())
    with open(out, "wb") as f:
        f.write(b"icns" + struct.pack(">I", 8 + len(body)) + body)


if __name__ == "__main__":
    main()
