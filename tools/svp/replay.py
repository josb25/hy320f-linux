#!/usr/bin/env python3
"""Staged replay of Android's SVP video-path state on the HY320F (Debian, root).

WRITES REGISTERS. Every stage logs the old value of each register it changes
to /root/svp-undo.txt first; `restore` writes them back in reverse order.

  replay.py clocks            enable deint, vincap-dma, tvcap clocks (CCU)
  replay.py frame             NV12 1920x1088 test pattern -> FRAME (logo buffer)
  replay.py pages [STATE]     Android non-volatile values of the SVP pages
                              (STATE sdr|hdr10, default sdr), skipping the
                              memory-agent registers (ma-regs.txt) and AFBD
  replay.py ma [STATE]        memory agent: Android's MA registers with its
                              frame-store IOVAs moved to physical stores (STORES)
  replay.py afbd              AFBD video channel: Android SDR config, frame
                              queue -> FRAME (physical), start bits
  replay.py uihide / uishow   UI channel (AFBD 0x140 bit 0) off / on + latch
  replay.py restore           undo everything logged
  -n (first argument)         dry run: print, do not write
"""
import mmap
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REF = os.environ.get("REF", os.path.join(HERE, "ref"))     # copy of docs/logs/2026-11-11-android-svp-regs
UNDO = "/root/svp-undo.txt"
FRAME = 0x7a53c000          # old U-Boot logo buffer in reserved fw@79000000 (8 MB)
W, H, HP = 1920, 1080, 1088
SVP_PAGES = [0x05000, 0x05001, 0x05040, 0x050c0, 0x05140, 0x051c0, 0x05200, 0x0524c,
             0x052c0, 0x052ff, 0x05300]
CCU = 0x02001000
DRY = False
# Android SDR frame stores (IOVA, from lib_dp_ma register values << 4) -> physical
# 4 MB stores in the free part of fw@79000000 (U-Boot memreserve covers only
# 0x7a53c000, 0x7ad26000, 0x7b11c000). Each holds Y and C (C = Y + 0x1afe50).
STORE = 0x400000
STORES = {0x10f00000: 0x79000000,   # TNR slot 0
          0x11200000: 0x79400000,   # TNR slots 1-5
          0x12100000: 0x79800000}   # scaler write = proc read
DUMMY = 0x79c00000                  # agents Android leaves at 0 (not phys 0)


class Mem:
    def __init__(self):
        self.fd = os.open("/dev/mem", os.O_RDWR | os.O_SYNC)
        self.maps = {}

    def _m(self, a):
        pg = a & ~0xfff
        if pg not in self.maps:
            self.maps[pg] = mmap.mmap(self.fd, 0x1000, mmap.MAP_SHARED,
                                      mmap.PROT_READ | mmap.PROT_WRITE, offset=pg)
        return self.maps[pg], a - pg

    def r(self, a):
        m, o = self._m(a)
        return struct.unpack_from("<I", m, o)[0]

    def w(self, a, v, undo=True):
        old = self.r(a)
        if old == v:
            return
        print("  %08x: %08x -> %08x" % (a, old, v))
        if DRY:
            return
        if undo:
            with open(UNDO, "a") as u:
                u.write("%08x %08x\n" % (a, old))
                u.flush()
                os.fsync(u.fileno())
        m, o = self._m(a)
        struct.pack_into("<I", m, o, v)


def android(state, skip_ma=True):
    col = {"idle": 2, "sdr": 4, "hdr10": 6}[state]
    ma = {int(l, 16) for l in open(os.path.join(HERE, "ma-regs.txt")) if l[0] != "#"} if skip_ma else set()
    regs = {}
    for p in SVP_PAGES + [0x05600]:
        f = os.path.join(REF, "%05x.txt" % p)
        vals = {}
        for l in open(f):
            w = l.split()
            vals[int(w[0], 16)] = (int(w[col], 16), "volatile" in w)
        for i in range(1024):
            a = (p << 12) + 4 * i
            v, vol = vals.get(a, (0, False))
            if not vol and a not in ma:
                regs[a] = v
    return regs


def clocks(m):
    m.w(CCU + 0xdb0, m.r(CCU + 0xdb0) | 1 << 31)        # deint (pll-video1-4x / 8 = 148.5 MHz)
    m.w(CCU + 0xd74, m.r(CCU + 0xd74) | 1 << 31)        # vincap-dma (child of afbd in Android)
    m.w(CCU + 0xd88, m.r(CCU + 0xd88) | 1)              # tvcap-bus
    m.w(CCU + 0xdb8, m.r(CCU + 0xdb8) | 1 << 30)        # tvcap-dtl


def frame(m):
    """Colour bars (top 2/3) and a grey ramp (bottom), BT.709 limited range."""
    bars = [(180, 128, 128), (168, 44, 136), (145, 147, 44), (133, 63, 52),
            (63, 193, 204), (51, 109, 212), (28, 212, 120), (16, 128, 128)]
    y = bytearray(W * HP)
    uv = bytearray(W * HP // 2)
    for row in range(H):
        if row < H * 2 // 3:
            line = bytes(b[0] for b in bars for _ in range(W // 8))
        else:
            line = bytes(16 + (219 * x) // (W - 1) for x in range(W))
        y[row * W:(row + 1) * W] = line
    for row in range(H // 2):
        if row < H // 3:
            line = bytes(c for b in bars for _ in range(W // 16) for c in (b[1], b[2]))
        else:
            line = bytes([128, 128]) * (W // 2)
        uv[row * W:(row + 1) * W] = line
    print("  NV12 test frame -> 0x%08x (Y) / 0x%08x (UV)" % (FRAME, FRAME + W * HP))
    if DRY:
        return
    fd = os.open("/dev/mem", os.O_RDWR | os.O_SYNC)
    mm = mmap.mmap(fd, W * HP * 3 // 2, mmap.MAP_SHARED, mmap.PROT_READ | mmap.PROT_WRITE, offset=FRAME)
    mm[:W * HP] = bytes(y)
    mm[W * HP:] = bytes(uv)
    mm.close()
    os.close(fd)


def pages(m, state):
    regs = android(state)
    only = os.environ.get("PAGES")          # e.g. PAGES=05000,05140 to bisect
    sel = {int(x, 16) for x in only.split(",")} if only else set(SVP_PAGES)
    for a in sorted(regs):
        if a >> 12 != 0x05600 and a >> 12 in sel:
            m.w(a, regs[a])


def ma_phys(v):
    iova = (v & 0x0fffffff) << 4
    if iova == 0:
        return DUMMY
    base = max((b for b in STORES if b <= iova), default=None)
    if base is not None and iova < base + STORE:
        return STORES[base] + iova - base
    raise SystemExit("unknown frame store IOVA 0x%08x" % iova)


def ma(m, state):
    regs = android(state, skip_ma=False)
    addr = [int(l, 16) for l in open(os.path.join(HERE, "ma-addr.txt")) if l[0] != "#"]
    rest = [int(l, 16) for l in open(os.path.join(HERE, "ma-regs.txt")) if l[0] != "#"]
    vals = {}
    for p in SVP_PAGES:
        for l in open(os.path.join(REF, "%05x.txt" % p)):
            w = l.split()
            vals[int(w[0], 16)] = int(w[{"idle": 2, "sdr": 4, "hdr10": 6}[state]], 16)
    for a in addr:                                  # addresses first, then enables
        if a >> 12 in SVP_PAGES:
            v = vals.get(a, 0)
            m.w(a, (v & 0xf0000000) | (ma_phys(v) >> 4))
    for a in rest:
        if a >> 12 in SVP_PAGES and a not in addr:
            m.w(a, regs[a])


def afbd(m):
    regs = android("sdr", skip_ma=False)
    for a in sorted(regs):
        if 0x05600000 <= a < 0x05600140 and a not in (0x05600060, 0x05600068, 0x05600070):
            m.w(a, regs[a])
    for k in range(8):
        m.w(0x05600074 + 4 * k, FRAME)
        m.w(0x05600098 + 4 * k, FRAME + W * HP)
    m.w(0x05600064, 0x11)
    m.w(0x05600014, m.r(0x05600014) | 1, undo=False)     # video channel latch (MaNrR::Enable)
    for a in (0x05600060, 0x05600068, 0x05600070):
        m.w(a, regs[a])


def push(m):
    """Frame handoff in lib_dp_vdec's order (func 0x4770 / 0x474a): slot
    addresses, per-slot flag nibbles 0x094/0x0b8 cleared, then the commit
    bits 0x064 bit 4 and 0x070 bit 0. 0x038 (0x10, reads back 0) last."""
    for k in range(8):
        m.w(0x05600074 + 4 * k, FRAME)
        m.w(0x05600098 + 4 * k, FRAME + W * HP)
    m.w(0x05600094, 0)
    m.w(0x056000b8, 0)
    m.w(0x05600038, 0x10)
    m.w(0x05600014, m.r(0x05600014) | 1, undo=False)     # video channel latch
    m.w(0x05600064, m.r(0x05600064) | 0x10)
    m.w(0x05600070, m.r(0x05600070) | 1)


def ui(m, on):
    c = m.r(0x05600140)
    m.w(0x05600140, (c | 1) if on else (c & ~1))
    m.w(0x05600144, m.r(0x05600144) | 1, undo=False)     # latch


def restore(m):
    if not os.path.exists(UNDO):
        print("nothing to restore")
        return
    lines = [l.split() for l in open(UNDO)]
    for a, v in reversed(lines):
        m.w(int(a, 16), int(v, 16), undo=False)
    m.w(0x05600144, m.r(0x05600144) | 1, undo=False)
    if not DRY:
        os.rename(UNDO, UNDO + ".done")


if __name__ == "__main__":
    args = sys.argv[1:]
    if args and args[0] == "-n":
        DRY = True
        args = args[1:]
    m = Mem()
    cmd = args[0]
    print(cmd)
    {"clocks": lambda: clocks(m), "frame": lambda: frame(m),
     "pages": lambda: pages(m, args[1] if len(args) > 1 else "sdr"),
     "ma": lambda: ma(m, args[1] if len(args) > 1 else "sdr"),
     "afbd": lambda: afbd(m), "push": lambda: push(m), "uihide": lambda: ui(m, False), "uishow": lambda: ui(m, True),
     "restore": lambda: restore(m)}[cmd]()
