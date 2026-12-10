#!/usr/bin/env python3
"""SVP video path state on the HY320F under Debian (/dev/mem, root).

  svpstate.py dump OUT        read-only: display CCU registers, tvtop, tvdisp
                              top and the 15 dp register pages -> OUT
  svpstate.py diff OUT REF    compare a dump with Android's snapshot tables
                              (docs/logs/2026-11-11-android-svp-regs/<page>.txt,
                              column sdr/hdr10/idle chosen with STATE=)

The page list and the CCU offsets come from Android (docs/svp-video.md).
Nothing here writes registers.
"""
import mmap
import os
import struct
import sys

PAGES = [0x05000, 0x05001, 0x05040, 0x050bf, 0x050c0, 0x05100, 0x05140, 0x051c0,
         0x05200, 0x0524c, 0x052c0, 0x052ff, 0x05300, 0x05600, 0x06940]
CCU = 0x02001000
# display / TV clocks of the vendor ccu-sun50iw15 (offsets from the stock kernel)
CCU_REGS = {0x040: "pll-video0", 0x050: "pll-video1", 0x058: "pll-ve", 0x068: "pll-video2",
            0x5c0: "ahb-sw-cfg gates", 0x5e0: "mbus-sw-cfg gates", 0x690: "ve", 0x69c: "ve-bus",
            0x804: "mbus gates", 0xd00: "tvfe-axi", 0xd0c: "tvfe-axi-bus", 0xd10: "adc",
            0xd20: "tvfe1296m", 0xd4c: "mcsi", 0xd64: "mcsi-bus", 0xd74: "vincap-dma",
            0xd80: "cap-300m/hdmi-audio", 0xd88: "tvcap-bus", 0xdb0: "deint", 0xdb4: "panel",
            0xdb8: "svp-dtl/tvcap-dtl", 0xdbc: "ksc", 0xdc0: "afbd", 0xdc8: "svp-pclk-deint",
            0xdcc: "svp-pclk-nr-meter", 0xdd8: "disp-bus"}
# read last: blocks not touched from Debian before (a gated block could hang)
EXTRA = [(0x05700000, 0x400, "tvdisp top"), (0x06000000, 0x100, "tvtop"),
         (0x06e00000, 0x100, "tvtop2/soc")]


def read_range(fd, base, size):
    pg = base & ~0xfff
    off = base - pg
    m = mmap.mmap(fd, (off + size + 0xfff) & ~0xfff, mmap.MAP_SHARED, mmap.PROT_READ, offset=pg)
    vals = [struct.unpack_from("<I", m, off + i)[0] for i in range(0, size, 4)]
    m.close()
    return vals


def dump(out):
    fd = os.open("/dev/mem", os.O_RDONLY | os.O_SYNC)
    with open(out, "w") as o:
        o.write("# ccu\n")
        for r in sorted(CCU_REGS):
            o.write("%08x %08x  %s\n" % (CCU + r, read_range(fd, CCU + r, 4)[0], CCU_REGS[r]))
        blocks = [(p << 12, 0x1000, "page %05x" % p) for p in PAGES[:-1]]
        blocks += EXTRA + [(PAGES[-1] << 12, 0x1000, "page %05x" % PAGES[-1])]
        for base, size, name in blocks:
            o.write("# %s\n" % name)
            for i, v in enumerate(read_range(fd, base, size)):
                o.write("%08x %08x\n" % (base + 4 * i, v))
            o.flush()
            os.fsync(o.fileno())
            print(name, flush=True)
    os.close(fd)


def load_dump(f):
    return {int(a, 16): int(v, 16) for a, v, *_ in (l.split() for l in open(f) if l[0] != "#")}


def diff(out, ref):
    state = os.environ.get("STATE", "sdr")
    deb = load_dump(out)
    col = {"idle": 2, "sdr": 4, "hdr10": 6}[state]
    for p in PAGES:
        f = os.path.join(ref, "%05x.txt" % p)
        android = {}
        for l in open(f):
            w = l.split()
            android[int(w[0], 16)] = (int(w[col], 16), "volatile" in w)
        regs = [(p << 12) + 4 * i for i in range(1024)]
        same = sum(1 for a in regs if deb.get(a, 0) == android.get(a, (0, 0))[0])
        diffs = [a for a in regs if deb.get(a, 0) != android.get(a, (0, 0))[0]
                 and not android.get(a, (0, False))[1]]
        print("%05x: same %4d  differ %4d (non-volatile)" % (p, same, len(diffs)))
        for a in diffs[:int(os.environ.get("SHOW", "0"))]:
            print("    %08x debian %08x android %08x" % (a, deb.get(a, 0), android[a][0] if a in android else 0))


if __name__ == "__main__":
    if sys.argv[1] == "dump":
        dump(sys.argv[2])
    elif sys.argv[1] == "diff":
        diff(sys.argv[2], sys.argv[3])
