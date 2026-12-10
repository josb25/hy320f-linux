#!/usr/bin/env python3
"""Dump register-write records of an Allwinner dp *.TSE table file.

Record: 06 01 04 | page (3 bytes BE, address >> 8) | count (u32 BE) |
3 zero bytes | count word indices (u8) | count masks (u32 BE) |
count values (u32 BE).  register = (page << 8) + 4 * index.
Table names are NUL-terminated strings preceded by their length byte.

usage: tse.py file.TSE [regex on table name]
"""
import re
import struct
import sys

d = open(sys.argv[1], "rb").read()
filt = re.compile(sys.argv[2]) if len(sys.argv) > 2 else None
names = {m.start(1): m.group(1).decode()
         for m in re.finditer(rb"([A-Z][A-Z0-9_]{3,})\x00", d)}
events = []
for m in re.finditer(rb"\x06\x01\x04", d):
    o = m.start()
    if o + 13 > len(d):
        continue
    page = int.from_bytes(d[o + 3:o + 6], "big")
    n = struct.unpack_from(">I", d, o + 6)[0]
    if not 0 < n < 256 or d[o + 10:o + 13] != b"\0\0\0" or o + 13 + 9 * n > len(d):
        continue
    idx = d[o + 13:o + 13 + n]
    mk = struct.unpack_from(">%dI" % n, d, o + 13 + n)
    vl = struct.unpack_from(">%dI" % n, d, o + 13 + 5 * n)
    events.append((o, [((page << 8) + 4 * i, a, b) for i, a, b in zip(idx, mk, vl)]))
for o, nm in names.items():
    events.append((o, nm))
cur = None
for o, e in sorted(events, key=lambda x: x[0]):
    if isinstance(e, str):
        cur = e
        if not filt or filt.search(cur):
            print("\n[%s] @0x%x" % (cur, o))
        continue
    if filt and not (cur and filt.search(cur)):
        continue
    for a, mk, v in e:
        print("  %08x  mask %08x  val %08x" % (a, mk, v))
