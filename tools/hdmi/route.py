#!/usr/bin/env python3
"""Route the Debian HDMI capture ring to the panel the way stock does:
capture ring -> SVP memory agent (nr_r) -> AFBD channels 0x200/0x240/0x280 ->
SVP -> panel. Values come from the private hdmi-locked snapshot
(REF/hdmi-locked/<page>.txt). Registers that differ from hdmi-locked2 are
skipped as volatile. Run after rxreplay.py clocks/rx/link/cap with HPD high.

WRITES REGISTERS. Every write is logged to /root/hdmi-undo.txt (the
rxreplay.py undo log), so `rxreplay.py restore` undoes everything.

  route.py clocks  SVP deint clock (CCU 0xdb0 bit 31, as tools/svp/replay.py)
  route.py ma      memory-agent addresses (IOVA -> physical) then the rest
  route.py pages   SVP pages, non-volatile, without memory-agent registers
  route.py afbd    AFBD config (not the UI channel 0x140-0x17f), then the
                   video/capture channels enabled + latched
  -n (first argument)  dry run
"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import rxreplay as rr  # noqa: E402

SVP = os.path.join(HERE, "..", "svp") if os.path.isdir(os.path.join(HERE, "..", "svp")) else HERE
SVP_PAGES = [0x05000, 0x05001, 0x05040, 0x050c0, 0x05140, 0x051c0, 0x05200, 0x0524c,
             0x052c0, 0x052ff, 0x05300]
CAPY, CAPUV = rr.CAPBUF, rr.CAPBUF + rr.Y_SIZE
# Five 4 MB stores at IOVA 0x04600000 + n * 0x400000: n = 0, 1 are the TNR
# stores (tnr_w/tnr_r), n = 2..4 the scaler_w -> proc_r (PP) ring. Sharing one
# TNR store made TNR read its own output (white flashes), so they stay apart.
# The hardware fills 0x360000 bytes of each store (Y, then a full-height C
# plane at +0x1afe50; measured by marker fill). The PP ring keeps stock's
# three stores: one shared store gave colourful block specks (proc_r reading
# compressed blocks the scaler was rewriting). A PP store at 0x7b400000
# overlapped the DRM scanout buffer 0x7b11c000-0x7b510fff and fed about one
# white frame in six to VPROC. The reserved fw@79000000 region also holds
# DRM buffers at 0x7a53c000 and 0x7ad26000; the stores stay clear of all three.
TNR_IOVA, TNR_END = 0x04600000, 0x05a00000
TNR_PHYS = [0x79800000, 0x79c00000, 0x7a000000, 0x7b520000, 0x7b880000]
DUMMY = 0x7bc00000
UI = range(0x05600140, 0x05600180)
# The desktop's OSD layer: pixel format, VPANEL blend mode and alpha. They
# stay the desktop's (hdmid.py switches with the alpha); Android's values
# are for its compressed UI buffer and took our red as alpha.
OSD = {0x0524c01c, 0x051c006c, 0x051c0070}


def snap(state, page):
    return rr.load_ref(os.path.join(rr.REF, state, "%05x.txt" % page))


def stable(page):
    a, b = snap("hdmi-locked", page), snap("hdmi-locked2", page)
    return {k: v for k, v in a.items() if b.get(k) == v}, a


def listfile(name):
    return [int(l, 16) for l in open(os.path.join(SVP, name)) if l.strip() and l[0] != "#"]


def phys(v):
    iova = (v & 0x0fffffff) << 4
    if iova == 0:
        return DUMMY
    if iova < TNR_IOVA:
        # capture ring: Y slots on 1 MB boundaries (0x00100000, 0x00700000,
        # 0x02200000, ... not evenly spaced), UV at Y + 0x2a3000
        return CAPY if iova & 0xfffff == 0 else CAPUV
    if TNR_IOVA <= iova < TNR_END:
        n, off = divmod(iova - TNR_IOVA, 0x400000)
        return TNR_PHYS[n] + off
    raise SystemExit("unknown IOVA 0x%08x" % iova)


def ma(m):
    addr, rest = listfile("ma-addr.txt"), listfile("ma-regs.txt")
    for p in SVP_PAGES:
        s, full = stable(p)
        for a in addr:
            if a >> 12 == p:
                v = full.get(a, 0)
                m.w(a, (v & 0xf0000000) | (phys(v) >> 4))
        for a in rest:
            if a >> 12 == p and a not in addr and a in s:
                m.w(a, s[a])


def pages(m):
    skip = set(listfile("ma-regs.txt")) | set(listfile("ma-addr.txt"))
    for p in SVP_PAGES:
        s, _ = stable(p)
        for a in sorted(s):
            if a not in skip and a not in OSD:
                m.w(a, s[a])


def clocks(m):
    m.w(rr.CCU + 0xdb0, m.r(rr.CCU + 0xdb0) | 1 << 31)


EN = [0x05600010, 0x05600200, 0x05600240, 0x05600280]     # video + capture channels


def afbd(m):
    s, _ = stable(0x05600)
    for a in sorted(s):
        if a >= 0x05600480 or a in UI or a in EN or a in (0x05600060, 0x05600068, 0x05600070):
            continue
        m.w(a, s[a])
    m.w(0x05600060, m.r(0x05600060) | 1)                   # AFBD fetch on (else idle)
    for a in EN:                                           # MaNrR::Enable: |= 3, latch +4
        m.w(a, s[a])
        m.w(a + 4, 1)


def prepare():
    """Pre-parse the static SVP/AFBD register writes once in memory so first
    HDMI routing runs in-process in milliseconds instead of spawning 4 Python
    subprocesses."""
    addr, rest = listfile("ma-addr.txt"), listfile("ma-regs.txt")
    addr_set = set(addr)
    skip = set(rest) | addr_set
    ma_writes, page_writes = [], []
    for p in SVP_PAGES:
        s, full = stable(p)
        for a in addr:
            if a >> 12 == p:
                v = full.get(a, 0)
                ma_writes.append((a, (v & 0xf0000000) | (phys(v) >> 4)))
        for a in rest:
            if a >> 12 == p and a not in addr_set and a in s:
                ma_writes.append((a, s[a]))
        for a in sorted(s):
            if a not in skip and a not in OSD:
                page_writes.append((a, s[a]))
    afbd_s, _ = stable(0x05600)
    afbd_pre = [
        (a, afbd_s[a]) for a in sorted(afbd_s)
        if not (a >= 0x05600480 or a in UI or a in EN or a in (0x05600060, 0x05600068, 0x05600070))
    ]
    afbd_en = [(a, afbd_s[a]) for a in EN]
    return (ma_writes, page_writes, afbd_pre, afbd_en)


def apply_all(m, plan=None):
    """Run clocks + ma + pages + afbd in-process with batched undo logging."""
    ma_writes, page_writes, afbd_pre, afbd_en = plan if plan is not None else prepare()
    batch = getattr(m, "batch_undo", None)
    ctx = batch(quiet=True) if batch is not None else _null_ctx()
    with ctx:
        clocks(m)
        for a, v in ma_writes:
            m.w(a, v)
        for a, v in page_writes:
            m.w(a, v)
        for a, v in afbd_pre:
            m.w(a, v)
        m.w(0x05600060, m.r(0x05600060) | 1)
        for a, v in afbd_en:
            m.w(a, v)
            m.w(a + 4, 1)


class _null_ctx:
    def __enter__(self):
        return None

    def __exit__(self, *exc):
        return False


if __name__ == "__main__":
    args = sys.argv[1:]
    if args[:1] == ["-n"]:
        rr.DRY, args = True, args[1:]
    m = rr.Mem()
    if not rr.tv_clocked(m):
        sys.exit("TV block not clocked: run rxreplay.py clocks first")
    {"clocks": clocks, "ma": ma, "pages": pages, "afbd": afbd}[args[0]](m)
