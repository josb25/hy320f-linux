#!/usr/bin/env python3
"""HDMI audio capture by hand: stock snd_alsa_trid register sequence
(docs/hdmi-audio.md) on a CMA buffer. Needs HDMI up (rxreplay: audio resets
deasserted, TVFE clocks on). Root only. Development test, not a driver.

  audcap-test.py [seconds] [out.raw]
"""
import mmap
import os
import struct
import sys
import time

SECS = float(sys.argv[1]) if len(sys.argv) > 1 else 3
OUT = sys.argv[2] if len(sys.argv) > 2 else None
SIZE = 0x1000          # stock ostream ring (end = start + 0xfff)
MSP, AUDIF, BRG, TOP = 0x06400000, 0x06402000, 0x06404000, 0x06406000
OST = BRG + 0x100      # ostream 0

fd = os.open("/dev/mem", os.O_RDWR | os.O_SYNC)
maps = {}


def _m(a):
    pg = a & ~0xfff
    if pg not in maps:
        maps[pg] = mmap.mmap(fd, 0x1000, mmap.MAP_SHARED,
                             mmap.PROT_READ | mmap.PROT_WRITE, offset=pg)
    return maps[pg], a - pg


def rd(a):
    m, o = _m(a)
    return struct.unpack("<I", m[o:o + 4])[0]


def wr(a, v):
    m, o = _m(a)
    m[o:o + 4] = struct.pack("<I", v & 0xffffffff)


# CCU: audio resets + TVFE clocks must be on (rxreplay NEED)
need = [(0x02001d64, 0xff0080), (0x02001d0c, 0x10001), (0x02001d20, 1 << 31)]
for a, b in need:
    if rd(a) & b != b:
        sys.exit("CCU %08x = %08x lacks %08x: start HDMI first" % (a, rd(a), b))

# buffer: kernel/drivers/sound/audcap-buf (coherent, below 4 GiB)
D = "/sys/kernel/debug/audcap"
if not os.path.exists(D):
    sys.exit("load audcap_buf.ko first")
phys = int(open(D + "/phys").read(), 0)
print("buffer phys %08x" % phys)
if phys & 0x0f000000 or phys >> 32:
    sys.exit("bridge can't reach it: needs phys[27:24] = 0 (24-bit address + 0x390 nibble)")


def ring():
    with open(D + "/buf", "rb") as f:
        return f.read(SIZE)


# block clocks (stock AudioIO_Init) + MSP control (from stock Android trid-dump)
wr(TOP + 0x0, rd(TOP + 0x0) | 0x700)
if rd(TOP + 0xc) & 0x01000000 == 0:
    wr(TOP + 0xc, 0x001a5e00)
    wr(TOP + 0xc, 0x011a5e00)
wr(MSP + 0x0, 0x00000024)
wr(MSP + 0x4, 0x002103ff)
wr(MSP + 0x8, 0x00000004)
wr(MSP + 0xc, 0x005a0000)
wr(BRG + 0x384, rd(BRG + 0x384) | 1)

# open (stock Alsa_Audio_Open, capture port 0)
wr(AUDIF + 0x34, 0)
wr(AUDIF + 0x38, 0)
wr(AUDIF + 0x00, 0x00300052)
wr(AUDIF + 0x08, 0x00000000)
wr(AUDIF + 0x04, rd(AUDIF + 0x04) | 0x00300052)
# start (stock Thal_Alsa_Audio_Capture_Start(0, 1))
wr(BRG + 0x390, (rd(BRG + 0x390) & 0x0f) | ((phys >> 24) & 0xf0))
wr(OST + 0x00, phys & 0xffffff)
wr(OST + 0x04, (phys & 0xffffff) + SIZE - 1)
wr(OST + 0x0c, 0x40)
wr(OST + 0x10, 0x2207)
wr(BRG + 0x390, 0)
wr(BRG + 0x388, rd(BRG + 0x388) | 0x10)
wr(BRG + 0x38c, 0x10)
wr(OST + 0x14, 1)
wr(OST + 0x14, 0)
wr(AUDIF + 0x38, 0x3000)
wr(AUDIF + 0x34, 0x90000000)


def snap():
    return ("brg 38c=%08x ost18=%08x | msp %08x %08x %08x %08x | audif 00=%08x 10=%08x 34=%08x"
            % (rd(BRG + 0x38c), rd(OST + 0x18),
               rd(MSP + 0), rd(MSP + 4), rd(MSP + 8), rd(MSP + 0xc),
               rd(AUDIF), rd(AUDIF + 0x10), rd(AUDIF + 0x34)))


raw = bytearray()
t0 = time.time()
try:
    while time.time() - t0 < SECS:
        print("%.2f %s" % (time.time() - t0, snap()))
        time.sleep(0.5)
finally:
    data = ring()
    # close (stock Thal_Alsa_Audio_Close)
    wr(BRG + 0x388, rd(BRG + 0x388) & ~0x10)
    wr(BRG + 0x38c, 0x10)
    wr(AUDIF + 0x34, 0x10000000)
    wr(AUDIF + 0x38, 0x3000)
    wr(AUDIF + 0x34, 0)
    wr(AUDIF + 0x38, 0)
    wr(AUDIF + 0x04, 0)
    wr(OST + 0x14, 1)
    wr(OST + 0x14, 0)
untouched = data.count(b"\xa5")
zeros = data.count(b"\0")
print("ring: %d bytes untouched (0xa5), %d zero, %d other" % (untouched, zeros, len(data) - untouched - zeros))
print("first 64:", data[:64].hex())
if OUT:
    open(OUT, "wb").write(data)
