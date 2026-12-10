#!/usr/bin/env python3
"""Live CPU frequency test: raise vdd-cpu, raise PLL_CPU, stress, restore.

Usage: cpufreq_test.py <mhz> <millivolt> [stress_seconds] [keep]

PLL_CPU at 0x2001080 (vendor "pll_cpu"): en/ldo/lock-en 31..29, lock 28,
output 27, update 26 (self-clearing, as the sun55iw6 cpupll driver uses),
P 17..16, N 15..8, rate = 24 MHz * N (P = 0).
vdd-cpu = AXP1530 DCDC2, reg 0x14: bit 7 DVM, 6..0 = n,
0.5 V + 10 mV * n up to n = 70. Voltage goes up before the clock and
down after it.
"""
import fcntl, hashlib, multiprocessing, os, subprocess, sys, time

PLL = 0x02001080
I2C_SLAVE_FORCE = 0x0706


def rd32(a):
    """32-bit read via busybox devmem (mmap+struct may split into byte
    accesses, which is the suspected cause of the earlier hangs)."""
    return int(subprocess.check_output(["busybox", "devmem", hex(a)]), 16)


def wr32(a, v):
    subprocess.check_call(["busybox", "devmem", hex(a), "32", hex(v & 0xffffffff)])


LOG = open("/root/cpufreq_test.log", "a")


def log(*msg):
    msg = " ".join(str(m) for m in msg)
    print(msg, flush=True)
    LOG.write(msg + "\n")
    LOG.flush()
    os.fsync(LOG.fileno())


def pll_rd():
    return rd32(PLL)


def pll_wr(v):
    wr32(PLL, v)


SSC = 0x02001404           # "pll_cpu_ssc"


def ssc_rd():
    return rd32(SSC)


def ssc_wr(v):
    wr32(SSC, v)


def set_n(n):
    """The stock kernel's sequence (sun50iw15 cpupll + vendor ccu_nkmp):
    PRE_RATE_CHANGE sets SSC bit 31 so the PLL ramps (pll_step) instead of
    jumping; write N; write N | BIT(26) and poll until the update bit
    clears; POST_RATE_CHANGE clears SSC bit 31 and waits for lock. The CPU
    stays on the PLL the whole time (the stock driver never reparents)."""
    log("set_n %d: ssc on" % n)
    ssc_wr(ssc_rd() | (1 << 31))
    log("set_n: write N")
    v = (pll_rd() & ~(0xff << 8)) | (n << 8)
    pll_wr(v)
    log("set_n: update bit")
    pll_wr(v | (1 << 26))
    ok = False
    for _ in range(200):
        if not pll_rd() & (1 << 26):
            ok = True
            break
    ssc_wr(ssc_rd() & ~(1 << 31))
    for _ in range(200):
        if pll_rd() & (1 << 28):
            break
    if not ok:
        raise RuntimeError("PLL update timeout %08x" % pll_rd())


i2c = os.open("/dev/i2c-0", os.O_RDWR)
fcntl.ioctl(i2c, I2C_SLAVE_FORCE, 0x36)


def axp_rd(reg):
    os.write(i2c, bytes([reg]))
    return os.read(i2c, 1)[0]


def axp_wr(reg, val):
    os.write(i2c, bytes([reg, val]))


def mv_to_n(mv):
    assert 500 <= mv <= 1200
    return (mv - 500) // 10


def set_mv(mv):
    log("set_mv %d: read" % mv)
    cur = axp_rd(0x14)
    n0, n1 = cur & 0x7f, mv_to_n(mv)
    step = 1 if n1 > n0 else -1
    for n in range(n0, n1 + step, step) if n0 != n1 else []:
        axp_wr(0x14, (cur & 0x80) | n)
        time.sleep(0.002)
    time.sleep(0.01)
    return axp_rd(0x14)


def cur_mhz():
    return 24 * ((pll_rd() >> 8) & 0xff)


def set_mhz(mhz):
    n1 = mhz // 24
    n0 = (pll_rd() >> 8) & 0xff
    if n1 != n0:
        set_n(n1)


def worker(secs, ref, q):
    data = bytes(range(256)) * 4096
    end, bad, rounds = time.time() + secs, 0, 0
    while time.time() < end:
        if hashlib.sha256(data).hexdigest() != ref:
            bad += 1
        rounds += 1
    q.put((rounds, bad))


def stress(secs):
    data = bytes(range(256)) * 4096
    ref = hashlib.sha256(data).hexdigest()
    ctx = multiprocessing.get_context("fork")
    q = ctx.Queue()
    ps = [ctx.Process(target=worker, args=(secs, ref, q)) for _ in range(4)]
    t = time.time()
    for p in ps:
        p.start()
    for p in ps:
        p.join()
    res = [q.get() for _ in ps]
    return time.time() - t, sum(r for r, _ in res), sum(b for _, b in res)


mhz, mv = int(sys.argv[1]), int(sys.argv[2])
secs = float(sys.argv[3]) if len(sys.argv) > 3 else 30
keep = len(sys.argv) > 4 and sys.argv[4] == "keep"

pll0, vreg0 = pll_rd(), axp_rd(0x14)
log("start: pll %08x (%d MHz) vdd reg %02x (%d mV)" %
      (pll0, cur_mhz(), vreg0, 500 + 10 * (vreg0 & 0x7f)))
base = stress(5)
log("baseline 5 s: %d rounds, %d bad" % base[1:])
try:
    if mhz > cur_mhz():
        log("vdd -> %02x" % set_mv(mv))
        set_mhz(mhz)
    else:
        set_mhz(mhz)
        log("vdd -> %02x" % set_mv(mv))
    log("now: pll %08x (%d MHz)" % (pll_rd(), cur_mhz()))
    dt, rounds, bad = stress(secs)
    log("stress %.0f s: %d rounds (%.2fx baseline rate), %d bad" %
          (dt, rounds, rounds / dt / (base[1] / base[0]), bad))
finally:
    if not keep:
        set_mhz(24 * ((pll0 >> 8) & 0xff))
        set_mv(500 + 10 * (vreg0 & 0x7f))
        log("restored: pll %08x vdd %02x" % (pll_rd(), axp_rd(0x14)))
