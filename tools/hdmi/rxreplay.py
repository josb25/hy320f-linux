#!/usr/bin/env python3
"""Staged replay of stock Android's HDMI-receiver state on the HY320F (Debian, root).

Receiver first: nothing here touches capture DMA, AFBD or the SVP. Every
write logs the old value to /root/hdmi-undo.txt first; `restore` writes them
back in reverse order.

  rxreplay.py check     read-only: CCU gates/resets/clocks; receiver lock,
                        presence and tvtop only if their bus clocks are on
                        (an unclocked TV block may hang the SoC)
  rxreplay.py clocks    pll-video0 on, then stock sunxi_tvtop.ko's order:
                        tvfe clocks, demod + tvfe resets, 0x06000000 = 0x7f1f;
                        tvcap clocks, tvcap reset, 0x06e00000 init sequence
                        (27 MHz adc/tcd3 from pll-video0-1x, no pll-adc),
                        then `nsi`
  rxreplay.py nsi       stock NSI interconnect priorities (TV masters 3, VE 2)
  rxreplay.py rx        receiver PHY 0x06800/0x06801 + LINK 0x06840/0x06841
                        bytes: stock values that are identical in every
                        snapshot of RX_STATES (default hdmi-locked,
                        hdmi-locked2, hdmi-nosignal): configuration, not status
  rxreplay.py link      stock hdmirx_drv_phy_init + mac_init writes (offline
                        native traces, fixtures/rx-setup-*.json), port select
                        (LINK 0x376 = 2), release TMDS reset (0x000 bit 6) and
                        pd_idclk (bit 7). Needs HPD high on MCU port 1
                        (mcu-hpd.py 1 high) for the source to send TMDS.
  rxreplay.py cap       capture (MaCapW 0x06940): stock hdmi-locked config,
                        every ring slot -> one buffer at CAPBUF (reserved
                        fw@79000000, never used by Linux), enables last
  rxreplay.py capstop   clear the capture enables
  rxreplay.py capdump F 10-bit Y plane -> 8-bit PGM (F), 2560-byte lines,
                        10-bit samples packed LE, 4 per 5 bytes
  rxreplay.py lock [S]  poll lock/presence for S seconds (default 10)
  rxreplay.py restore   undo everything logged
  -n (first argument)   dry run: print, do not write

REF (default /root/hdmi-ref) holds the private stock snapshots:
  REF/hdmi-locked/, REF/hdmi-locked2/, REF/hdmi-nosignal/  (hdmidump.py output)
They stay out of Git and OneDrive.
"""
import contextlib
import mmap
import os
import struct
import sys
import time

REF = os.environ.get("REF", "/root/hdmi-ref")
# The undo log; hdmid.py keeps its own in /run.
UNDO = os.environ.get("HDMI_UNDO", "/root/hdmi-undo.txt")
CCU = 0x02001000
DRY = False

# (offset, value mask) - CCU bits the stock HDMI mode has set. Resets are the
# stock reset map entries 0x2d-0x36 used by the vendor tvtop node.
GATES = [
    (0x5c0, 0xc0),          # ahb sw-cfg: tvcap/tvfe
    (0x5e0, 0x06),          # mbus sw-cfg: tvcap/tvfe
    (0x804, 0x08),          # tvfe-mbus
    (0xd0c, 0x00000001),    # tvfe-axi-bus
    (0xd64, 0x00000080),    # mcsi-bus
    (0xd88, 0x00000001),    # tvcap-bus
    (0xdb8, 0x40000000),    # tvcap-dtl
]
# module clocks: gate bit 31, mux bits 24+, M-1 in bits 0-4 (Debian pll rates:
# pll-video0 1296 MHz, -1x 324 MHz; pll-peri0-400m 400 MHz)
MODCLK = [
    (0xd00, 0x80000000, "tvfe-axi   dcxo24M        24 MHz"),
    (0xd14, 0x80000000, "tsdm-ts    pll-peri0-600m 600 MHz"),
    (0xd10, 0x8100000b, "adc        pll-video0-1x/12 27 MHz"),
    (0xd20, 0x80000000, "tvfe1296m  pll-video0-4x  1296 MHz"),
    (0xd4c, 0x82000000, "mcsi       pll-peri0-400m 400 MHz"),
    (0xd6c, 0x8100000b, "tcd3       pll-video0-1x/12 27 MHz"),
    (0xd74, 0x80000000, "vincap-dma pll-peri0-400m 400 MHz"),
]
RESETS = [
    (0xd0c, 1 << 16),       # 0x2d tvfe_axi
    (0xd64, 0x00ff0000),    # 0x2e-0x35 mcsi, tvfe_ahb, tvfe_mbus, cgu_fa,
                            #   audio ahb/axi/core, demod
    (0xd88, 1 << 16),       # 0x36 tvcap
]
NEED = [(0xd0c, 0x10001), (0xd64, 0xff0080), (0xd88, 0x10001), (0xd14, 1 << 31)]
TVFE, TVCAP = 0x06000000, 0x06e00000   # before touching 0x06xxxxxx

BYTE_PAGES = [0x06800, 0x06801, 0x06840, 0x06841]
WORD_PAGES = []          # 0x068c0 is TSE, not the receiver
# Snapshots whose common bytes `rx` replays. RX_STATES overrides, e.g.
# "hdmi-locked8,hdmi-locked8b,hdmi-nosignal" (stock, 1080p60 8-bit input).
STATES = os.environ.get("RX_STATES", "hdmi-locked,hdmi-locked2,hdmi-nosignal").split(",")
LINK, PHY = 0x06840000, 0x06800000


class Mem:
    def __init__(self):
        self.fd = os.open("/dev/mem", os.O_RDWR | os.O_SYNC)
        self.maps = {}
        self._undo = None
        self._quiet = False

    @contextlib.contextmanager
    def batch_undo(self, quiet=False):
        """Keep the undo log open across bulk register writes and sync once at exit."""
        prev_u, prev_q = self._undo, self._quiet
        self._quiet = quiet
        if prev_u is None and not DRY:
            u = open(UNDO, "a")
            self._undo = u
            try:
                yield
            finally:
                u.flush()
                os.fsync(u.fileno())
                u.close()
                self._undo = None
                self._quiet = prev_q
        else:
            try:
                yield
            finally:
                self._quiet = prev_q

    def _m(self, a):
        pg = a & ~0xfff
        if pg not in self.maps:
            self.maps[pg] = mmap.mmap(self.fd, 0x1000, mmap.MAP_SHARED,
                                      mmap.PROT_READ | mmap.PROT_WRITE, offset=pg)
        return self.maps[pg], a - pg

    def r(self, a, w=4):
        m, o = self._m(a)
        return struct.unpack_from("<I" if w == 4 else "<B", m, o)[0]

    def w(self, a, v, w=4, old=None):
        """old= given: blind write (the register is not read first)."""
        if old is None:
            old = self.r(a, w)
        if old == v:
            return False
        if not self._quiet:
            print("  %08x: %0*x -> %0*x" % (a, 2 * w, old, 2 * w, v))
        if DRY:
            return True
        line = "%08x %d %0*x\n" % (a, w, 2 * w, old)
        if self._undo is not None:
            self._undo.write(line)
        else:
            with open(UNDO, "a") as u:
                u.write(line)
                u.flush()
                os.fsync(u.fileno())
        m, o = self._m(a)
        struct.pack_into("<I" if w == 4 else "<B", m, o, v)
        return True


# NSI interconnect (0x02020000, one 0x200 block per master port). The stock
# DT node nsi-controller@2020000 gives the masters priorities (mode 0,
# select 1 as the reset values): ve_r/ve (ports 2, 3) 2; tvd_ksc, tvd_dec,
# tvdisp, tvcap, iommu (ports 5-9) 3; cpu/gpu 0. Debian boots with every
# priority 0, which starves the TV display path: one-frame white/green
# flashes about 3 per minute at 1080p60 8-bit, about 7 per second under a
# memory-copy load. With the stock priorities: none in either test.
# Port register +0x14: read priority bits 3:2, write priority bits 1:0.
NSI = 0x02020000
NSI_PRI = {2: 2, 3: 2, 5: 3, 6: 3, 7: 3, 8: 3, 9: 3}


def nsi(m):
    for port, pri in NSI_PRI.items():
        m.w(NSI + 0x200 * port + 0x14, pri << 2 | pri)


def tv_clocked(m):
    bad = [(o, b) for o, b in NEED if m.r(CCU + o) & b != b]
    for o, b in bad:
        print("  CCU %03x = %08x, needs %08x" % (o, m.r(CCU + o), b))
    return not bad


def setb(m, off, bits):
    m.w(CCU + off, m.r(CCU + off) | bits)


def settle():
    if not DRY:
        time.sleep(0.015)          # stock usleep_range(10000, 15000)


def tvtop_enable(m):
    """sunxi_tvtop.ko tvtop_tvfe_enable + tvtop_tvcap_enable, in order."""
    # tvfe clock list: tvfe-axi, tsdm-ts, mcsi, tvfe1296m, tcd3, tvfe-axi-bus,
    # mcsi-bus, tvfe-mbus, tvfe ahb/mbus sw-cfg
    for o, v in ((0xd00, 0x80000000), (0xd14, 0x80000000), (0xd4c, 0x82000000),
                 (0xd20, 0x80000000), (0xd6c, 0x8100000b)):
        m.w(CCU + o, v)
    for o, b in ((0xd0c, 1), (0xd64, 0x80), (0x804, 0x08), (0x5c0, 0x40), (0x5e0, 0x02)):
        setb(m, o, b)
    settle()
    setb(m, 0xd64, 1 << 16)                     # reset_bus_demod
    setb(m, 0xd0c, 1 << 16)                     # tvfe_axi
    setb(m, 0xd64, 0x00fe0000)                  # mcsi .. audio_core
    settle()
    m.w(TVFE, 0x7f1f, old=0)                    # stock never reads it; undo -> 0
    # tvcap clock list: adc 27 MHz, vincap-dma, tvcap ahb/mbus sw-cfg; then
    # clk_bus_tvcap, reset_bus_tvcap
    m.w(CCU + 0xd10, 0x8100000b)
    m.w(CCU + 0xd74, 0x80000000)
    setb(m, 0x5c0, 0x80)
    setb(m, 0x5e0, 0x04)
    setb(m, 0xdb8, 1 << 30)                     # tvcap-dtl (display driver)
    settle()
    setb(m, 0xd88, 1)
    setb(m, 0xd88, 1 << 16)
    settle()
    for o in (0, 4, 8):
        m.w(TVCAP + o, 0)
    settle()
    m.w(TVCAP + 0, 0x00111111)
    m.w(TVCAP + 4, 0x01111115)
    m.w(TVCAP + 8, 0x00000404)
    v = m.r(TVCAP + 0x258) | 0x10000
    m.w(TVCAP + 0x258, (v & ~(0x1f << 6)) | (0x11 << 6))
    settle()


def tmds_mhz(m):
    """LINK 0xc9 bit 5 starts a measurement (self-clearing); LE32 counter at 0xca."""
    if not DRY:
        mm, o = m._m(LINK + 0xc9)
        struct.pack_into("<B", mm, o, (m.r(LINK + 0xc9, 1) & 0x1f) | 0x20)
        time.sleep(0.2)
    c = sum(m.r(LINK + 0xca + i, 1) << (8 * i) for i in range(4))
    e = m.r(LINK + 0xc9, 1) & 31
    return (200 << e) * 1000000 // c / 1e6 if c else 0


def geometry(m):
    be = lambda o: (m.r(LINK + o, 1) << 8) | m.r(LINK + o + 1, 1)
    return dict(ht=be(0x28), w=be(0x2a), vt=be(0x34), h=be(0x36), hs=be(0x30),
                vs=be(0x3c), dc=m.r(LINK + 0x111, 1) >> 4)


LINK_INIT = [   # hdmirx_drv_phy_init then hdmirx_drv_mac_init: (addr, mask, value)
    (0x068400c1, 0x10, 0x10), (0x068400d0, 0x40, 0x00), (0x068403a9, 0x01, 0x00),
    (0x068008fc, 0x08, 0x00), (0x06880007, 0xff, 0x50), (0x06880006, 0xff, 0x00),
    (0x06880005, 0xff, 0x00), (0x06880004, 0xff, 0x03), (0x068008fc, 0x04, 0x00),
    (0x068400fc, 0x08, 0x00), (0x068400b9, 0xff, 0x71), (0x068008f4, 0x80, 0x00),
    (0x068400c9, 0x20, 0x20), (0x0684035e, 0x01, 0x00), (0x0684035e, 0x02, 0x02),
    (0x0684035e, 0x04, 0x00), (0x0684035e, 0x08, 0x08), (0x0684035e, 0x10, 0x10),
    (0x068009bd, 0x0f, 0x0f), (0x068008fb, 0xff, 0x0b),
    (0x0684001a, 0x01, 0x00), (0x068400c9, 0x1f, 0x14), (0x06840310, 0x60, 0x60),
    (0x06840187, 0xff, 0x00), (0x06840186, 0xff, 0x00), (0x06840023, 0x08, 0x00),
    (0x06840064, 0xff, 0x02), (0x06840065, 0xff, 0x02), (0x06840103, 0x08, 0x08),
]


def link(m):
    for a, mask, v in LINK_INIT:
        if a >> 12 == 0x06880:      # APLL page reads as zero: blind write
            m.w(a, v, 1, old=0)
        else:
            m.w(a, (m.r(a, 1) & ~mask) | v, 1)
    m.w(LINK + 0x376, (m.r(LINK + 0x376, 1) & ~3) | 2, 1)     # port_select(2)
    settle()
    m.w(LINK, m.r(LINK, 1) & ~0x40, 1)                        # release_tmds
    settle()
    m.w(LINK, m.r(LINK, 1) & ~0x80, 1)                        # pd_idclk


CAP = 0x06940000
CAPBUF = 0x79000000                 # Y; UV at +Y_SIZE; ends below 0x7a53c000
STRIDE, LINES = 2560, 1080
Y_SIZE = STRIDE * LINES             # 0x2a3000
CAP_SKIP = {0x104} | set(range(0x540, 0x560, 4)) | {0xa0c, 0xa28}
Y_SLOTS = list(range(0x8f0, 0x920, 4)) + [0x92c]
UV_SLOTS = list(range(0x930, 0x960, 4)) + [0x96c]
CAP_EN = (0x928, 0x968)


def packed10(y, c):
    """One Y plane and one interleaved C plane of a constant colour, in the
    capture's packed 10-bit format (4 samples per 5 bytes, LE)."""
    pat = lambda v: (v | v << 10 | v << 20 | v << 30).to_bytes(5, "little")
    return pat(y) * (Y_SIZE // 5) + pat(c) * (Y_SIZE // 5)


BLACK = (64, 512)                   # 10-bit video-range black


def capfill(data):
    if DRY:
        return
    fd = os.open("/dev/mem", os.O_RDWR | os.O_SYNC)
    mm = mmap.mmap(fd, 2 * Y_SIZE, mmap.MAP_SHARED,
                   mmap.PROT_READ | mmap.PROT_WRITE, offset=CAPBUF)
    mm[:len(data)] = data
    mm.close(); os.close(fd)


def cap(m, fill=None):
    """fill: buffer contents before the restart (default a 0xa5 marker that
    shows which bytes the DMA wrote; the watcher passes black)."""
    ref = load_ref(os.path.join(REF, "hdmi-locked", "06940.txt"))
    capfill(fill if fill is not None else b"\xa5" * (2 * Y_SIZE))
    for a in sorted(ref):
        o = a & 0xfff
        if o in CAP_SKIP or o in Y_SLOTS or o in UV_SLOTS or o in CAP_EN or o == 0:
            continue
        m.w(a, ref[a])
    for o in Y_SLOTS:
        m.w(CAP + o, CAPBUF >> 4)
    for o in UV_SLOTS:
        m.w(CAP + o, (CAPBUF + Y_SIZE) >> 4)
    for o in CAP_EN:
        m.w(CAP + o, ref[CAP + o] & ~(1 << 31))
    m.w(TVCAP + 8, m.r(TVCAP + 8) | 0x100)    # cap_clk_sel: HDMI pixel clock, not 27 MHz
    m.w(CAP, ref[CAP])
    for o in CAP_EN:
        m.w(CAP + o, ref[CAP + o])


# CEA-861 1080p totals (60/59.94/30/29.97: 2200, 50/25: 2640, 24/23.976: 2750).
# Sources send these in video range; other (VESA/CVT) timings in full range.
CEA_1080 = {(2200, 1125), (2640, 1125), (2750, 1125)}


def capwin(m):
    """Capture window and range from the live timing, as stock does:
    0x444 = vstart << 16 | 1080 (vstart = vsync + vbp),
    0x448 = hstart << 16 | 1920 (hstart = hsync + hbp - 9),
    0x804/0x808 gain (0x400 = 1.0; 0x36d = 219/256 full -> video range),
    0x80c/0x810 offset (0x40 = 64 for full -> video range)."""
    b = lambda o: (m.r(LINK + o, 1) << 8) | m.r(LINK + o + 1, 1)
    hs, hbp, vs, vbp = b(0x30), b(0x32), b(0x3c), b(0x3e)
    ht, vt, w, h = b(0x28), b(0x34), b(0x2a), b(0x36)
    if (w, h) != (1920, 1080) or not hs or not vs:
        sys.exit("unsupported or no timing: %dx%d total %dx%d" % (w, h, ht, vt))
    m.w(CAP + 0x444, (vs + vbp) << 16 | 1080)
    m.w(CAP + 0x448, (hs + hbp - 9) << 16 | 1920)
    # AVI InfoFrame at LINK 0x113 (82 02 0d, checksum, PB1..): PB1 bits 6:5
    # colour format (0 = RGB), PB3 bits 3:2 RGB range (0 default, 1 limited,
    # 2 full). Default follows CTA-861: limited for CE timings, else full.
    avi = [m.r(LINK + 0x113 + i, 1) for i in range(7)]
    q = avi[6] >> 2 & 3 if avi[:3] == [0x82, 2, 0x0d] else 0
    if avi[:3] == [0x82, 2, 0x0d] and avi[4] >> 5 & 3:
        print("warning: source sends YCbCr (AVI Y=%d), capture expects RGB" % (avi[4] >> 5 & 3))
    full = q == 2 or (q == 0 and (ht, vt) not in CEA_1080)
    g, off = (0x36d, 0x40) if full else (0x400, 0)
    m.w(CAP + 0x804, g << 16)
    m.w(CAP + 0x808, g << 16 | g)
    m.w(CAP + 0x80c, off << 16 | off)
    m.w(CAP + 0x810, off)
    print("capture window h %d v %d, %s range input (AVI Q=%d, total %dx%d)"
          % (hs + hbp - 9, vs + vbp, "full" if full else "video", q, ht, vt))


def capstop(m):
    for o in CAP_EN:
        m.w(CAP + o, m.r(CAP + o) & ~(1 << 31))


def capdump(path):
    fd = os.open("/dev/mem", os.O_RDONLY | os.O_SYNC)
    mm = mmap.mmap(fd, Y_SIZE, mmap.MAP_SHARED, mmap.PROT_READ, offset=CAPBUF)
    buf = bytes(mm[:]); mm.close(); os.close(fd)
    marker = buf.count(b"\xa5\xa5\xa5\xa5", 0, Y_SIZE) * 4
    out = bytearray()
    for y in range(LINES):               # 1920 samples, 10-bit LE contiguous (4 per 5 bytes)
        row = int.from_bytes(buf[y * STRIDE:y * STRIDE + 2400], "little")
        out += bytes((row >> (10 * x + 2)) & 0xff for x in range(1920))
    with open(path, "wb") as f:
        f.write(b"P5 1920 1080 255\n" + out)
    print("%s: %d of %d Y bytes still marker" % (path, marker, Y_SIZE))


def lockstate(m):
    l1, p, pres = m.r(LINK + 1, 1), m.r(PHY + 0x9ab, 1), m.r(LINK + 0x37a, 1)
    return bool(l1 & 0x20), bool(p & 0x04), pres & 0xf


def check(m):
    print("CCU:")
    for o, b in GATES + RESETS:
        v = m.r(CCU + o)
        print("  %03x = %08x  bits %08x %s" % (o, v, b, "ok" if v & b == b else "OFF"))
    for o, want, what in MODCLK:
        print("  %03x = %08x  stock-like %08x  %s" % (o, m.r(CCU + o), want, what))
    print("  040 = %08x  pll-video0" % m.r(CCU + 0x40))
    if not tv_clocked(m):
        print("TV block not clocked/out of reset: receiver not read")
        return
    print("tvcap: " + " ".join("%08x" % m.r(TVCAP + o) for o in (0, 4, 8, 0xc, 0x10, 0x14, 0x258)))
    print("  stock 00111111 01111115 00000404|504 00104200 0000033a 00000010 00010440")
    lk, pl, pres = lockstate(m)
    print("receiver: LINK[1].5=%d PHY[9ab].2=%d presence=%x" % (lk, pl, pres))
    print("tmds: %s MHz" % tmds_mhz(m))
    g = geometry(m)
    print("timing: %(w)dx%(h)d total %(ht)dx%(vt)d hsync %(hs)d vsync %(vs)d deep-colour code %(dc)d" % g)


_REF_CACHE = {}


def load_ref(path):
    cached = _REF_CACHE.get(path)
    if cached is not None:
        return cached
    regs = {}
    with open(path) as f:
        for line in f:
            a, v = line.split()
            if "-" not in v:
                regs[int(a, 16)] = int(v, 16)
    _REF_CACHE[path] = regs
    return regs


def rx_plan():
    plan = []
    for pages, w in ((BYTE_PAGES, 1), (WORD_PAGES, 4)):
        for p in pages:
            s = [load_ref(os.path.join(REF, st, "%05x.txt" % p)) for st in STATES]
            for a in sorted(s[0]):
                if all(a in x and x[a] == s[0][a] for x in s[1:]):
                    plan.append((a, s[0][a], w))
    return plan


def main():
    global DRY
    args = sys.argv[1:]
    if args[:1] == ["-n"]:
        DRY, args = True, args[1:]
    m = Mem()
    cmd = args[0] if args else "check"
    if cmd == "check":
        check(m)
    elif cmd == "clocks":
        # pll-video0 (0x040, 1296 MHz: N=54): EN 31, LDO 30, LOCK_EN 29,
        # LOCK 28, output gate 27. Debian leaves it off (not modelled).
        v = m.r(CCU + 0x40)
        if v & 0xff00 != 0x3500:
            sys.exit("pll-video0 N is not 54: %08x" % v)
        if not v & (1 << 31):
            m.w(CCU + 0x40, v | (1 << 30))
            m.w(CCU + 0x40, m.r(CCU + 0x40) | (1 << 31) | (1 << 29))
            t0 = time.time()
            while not DRY and not m.r(CCU + 0x40) & (1 << 28):
                if time.time() - t0 > 0.1:
                    sys.exit("pll-video0 did not lock: %08x" % m.r(CCU + 0x40))
            m.w(CCU + 0x40, m.r(CCU + 0x40) | (1 << 27))
        tvtop_enable(m)
        nsi(m)
    elif cmd == "nsi":
        nsi(m)
    elif cmd == "rx":
        if not tv_clocked(m):
            sys.exit("run `clocks` first")
        plan = rx_plan()
        n = sum(m.w(a, v, w) for a, v, w in plan)
        print("%d stable stock registers, %d changed" % (len(plan), n))
    elif cmd == "link":
        if not tv_clocked(m):
            sys.exit("run `clocks` first")
        link(m)
    elif cmd == "cap":
        if not tv_clocked(m):
            sys.exit("run `clocks` first")
        cap(m)
        capwin(m)
    elif cmd == "win":
        capwin(m)
    elif cmd == "capstop":
        capstop(m)
    elif cmd == "capdump":
        capdump(args[1])
    elif cmd == "lock":
        if not tv_clocked(m):
            sys.exit("TV block not clocked")
        end = time.time() + float(args[1] if len(args) > 1 else 10)
        last = None
        while time.time() < end:
            st = lockstate(m)
            if st != last:
                print("%.1f LINK[1].5=%d PHY[9ab].2=%d presence=%x" % ((time.time(),) + st))
                last = st
            time.sleep(0.2)
    elif cmd == "restore":
        if not os.path.exists(UNDO):
            sys.exit("nothing to restore")
        lines = [l.split() for l in open(UNDO)]
        for a, w, v in reversed(lines):
            a, w, v = int(a, 16), int(w), int(v, 16)
            print("  %08x <- %0*x" % (a, 2 * w, v))
            if not DRY:
                mm, o = m._m(a)
                struct.pack_into("<I" if w == 4 else "<B", mm, o, v)
        if not DRY:
            os.rename(UNDO, UNDO + ".done")
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()
