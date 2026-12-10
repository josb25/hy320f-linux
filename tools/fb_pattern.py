#!/usr/bin/env python3
"""Write a 1920x1080x32bpp raw test pattern: 8 horizontal bands, top to bottom.

Pixel values are little-endian u32 as written to /dev/fb0:
 1 0xFFFF0000  red    if ARGB8888 (alpha high byte)
 2 0xFF00FF00  green
 3 0xFF0000FF  blue   (red here => R/B swapped, i.e. ABGR)
 4 0xFFFFFFFF  white, opaque
 5 0x00FFFFFF  white, alpha 0  (invisible => per-pixel alpha in the high byte is used)
 6 0x80FFFFFF  white, alpha 0x80
 7 0xFF808080  grey
 8 0x000000FF  only the low byte set (visible blue/white => format with alpha low, e.g. RGBA)
"""
import struct, sys
W, H = 1920, 1080
vals = [0xFFFF0000, 0xFF00FF00, 0xFF0000FF, 0xFFFFFFFF,
        0x00FFFFFF, 0x80FFFFFF, 0xFF808080, 0x000000FF]
band = H // len(vals)
with open(sys.argv[1], 'wb') as f:
    for v in vals:
        f.write(struct.pack('<I', v) * W * band)
