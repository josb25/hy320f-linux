#!/usr/bin/env python3
"""Decode vendor CCU clock definitions from the raw stock zImage (32-bit,
loaded at 0xc0008000): name -> clk_init_data -> clk_hw, then dump the words
before the hw (common.reg, mux shift/width, div fields) and the parent names.

usage: stock-clk.py zImage name...
"""
import struct
import sys

BASE = 0xc0008000
d = open(sys.argv[1], "rb").read()
u32 = lambda o: struct.unpack_from("<I", d, o)[0]


def cstr(va):
    o = va - BASE
    if not 0 <= o < len(d):
        return None
    e = d.find(b"\0", o)
    s = d[o:e]
    return s.decode() if s and all(32 <= c < 127 for c in s) else None


def find_all(pat):
    i = d.find(pat)
    while i >= 0:
        yield i
        i = d.find(pat, i + 1)


for name in sys.argv[2:]:
    for so in find_all(b"\0" + name.encode() + b"\0"):
        sva = so + 1 + BASE
        for io in find_all(struct.pack("<I", sva)):
            if io % 4:
                continue
            init = io + BASE
            nparents = d[io + 20]             # u8 num_parents (5.x clk_init_data)
            pp = u32(io + 8)                   # parent_names
            if not 0 < nparents < 16:
                continue
            if 0 <= pp - BASE < len(d):
                parents = [cstr(u32(pp - BASE + 4 * k)) for k in range(nparents)]
                if None in parents:
                    continue
            else:
                parents = ["(parent_data/hws)"] * nparents
            for ho in find_all(struct.pack("<I", init)):
                if ho % 4:
                    continue
                words = [u32(ho - 0x60 + 4 * k) for k in range(0x18)]
                print("%s init %08x hw %08x parents %s" % (name, init, ho + BASE, parents))
                print("   hw-0x60..: " + " ".join("%08x" % w for w in words))
