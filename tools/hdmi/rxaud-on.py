#!/usr/bin/env python3
"""Replay the emulated stock HDMI-rx audio bring-up (reset_audio_block,
set_apll for N=6144 CTS=148500, i2s_enable_output, enable_output) as byte
writes. APLL page is write-only (reads 0), so its values are written blind."""
import mmap, os, struct, sys
LINK, APLL = 0x06840000, 0x06880000
fd = os.open("/dev/mem", os.O_RDWR | os.O_SYNC)
maps = {b: mmap.mmap(fd, 0x1000, mmap.MAP_SHARED, mmap.PROT_READ | mmap.PROT_WRITE, offset=b) for b in (LINK, APLL)}
def r(b, o): return struct.unpack_from("<B", maps[b], o)[0]
def w(b, o, v):
    old = r(b, o); struct.pack_into("<B", maps[b], o, v)
    print("  %s+%03x %02x -> %02x (rb %02x)" % ("link" if b == LINK else "apll", o, old, v, r(b, o)))
def w32(o, v):
    for i in (3, 2, 1, 0): w(APLL, o + i, v >> (8 * i) & 255)
def upd(b, o, m, v): w(b, o, r(b, o) & ~m | v & m)
print("reset_audio_block")
w(LINK, 2, 0x27); upd(LINK, 2, 0x40, 0x40)
w32(4, 0x00000003); w32(0xc, 0x80000000); w32(0x18, 0)
upd(LINK, 2, 0x40, 0); upd(LINK, 2, 0x20, 0)
print("set_apll")
w32(4, 0x00000003); w32(0xc, 0x80000000); w32(0x18, 0)
w32(4, 0x50000003); w32(0, 0x0d326667)
w32(4, 0x50001013); w32(4, 0x50001012)   # wm8 bit0 clear
w(APLL, 0x10, 0x03)
w32(4, 0x50001010)
w32(0xc, 0x40180000); w32(0xc, 0x60180000)
print("outputs")
upd(LINK, 0x40, 0x04, 0x04); upd(LINK, 0x40, 0x07, 0x07)
print("link 04b=%02x 040=%02x 002=%02x" % (r(LINK, 0x4b), r(LINK, 0x40), r(LINK, 2)))
