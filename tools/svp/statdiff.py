#!/usr/bin/env python3
"""statdiff.py: read the SVP statistics registers (stat-regs.txt) with the
test frame as bars, all white and all black, and print those that follow the
input. Writes only the test frame memory (FRAME), no registers."""
import mmap, os, struct, time
HERE = os.path.dirname(os.path.abspath(__file__))
FRAME, N = 0x7a53c000, 1920 * 1088
regs = [int(l, 16) for l in open(os.path.join(HERE, "stat-regs.txt")) if l[0] != "#"]
fd = os.open("/dev/mem", os.O_RDWR | os.O_SYNC)
pages = {}
def rd(a):
    p = a & ~0xfff
    if p not in pages:
        pages[p] = mmap.mmap(fd, 0x1000, mmap.MAP_SHARED, mmap.PROT_READ, offset=p)
    return struct.unpack_from("<I", pages[p], a - p)[0]
def fill(y, c):
    mm = mmap.mmap(fd, N * 3 // 2, mmap.MAP_SHARED, mmap.PROT_READ | mmap.PROT_WRITE, offset=FRAME)
    mm[:N] = bytes([y]) * N; mm[N:] = bytes([c]) * (N // 2); mm.close()
def snap():
    time.sleep(0.5)
    return {a: rd(a) for a in regs}
res = {}
res["bars"] = snap()
fill(235, 128); res["white"] = snap()
fill(16, 128); res["black"] = snap()
fill(16, 128); res["black2"] = snap()
for a in regs:
    v = [res[k][a] for k in ("bars", "white", "black", "black2")]
    tag = "INPUT" if v[2] == v[3] and len(set(v[:3])) == 3 else ("const" if len(set(v)) == 1 else "")
    print("%08x %s %s" % (a, " ".join("%08x" % x for x in v), tag))
