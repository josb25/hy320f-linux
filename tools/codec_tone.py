#!/usr/bin/env python3
"""Play the H726 audio codec's built-in test sine (no driver, no DMA).

Usage: codec_tone.py [seconds] [clksel] [hp]
  clksel: "osc" (DAC_DEBUG CODEC_CLK_SEL = 24 MHz, default) or "pll"
          (PLL_AUDIO0 at 196.608 MHz, DAC module clock /8 at CCU 0xa60)
  hp:     also set HP_AN_CTL HPPA_EN (bit 15)

Register layout: A523 (sun55iw3) vendor codec header, which matches the
H726 analog block (POWER_AN_CTL at 0x348, size 0x34c). Speaker amp enable:
PL2 active high (vendor pa-pin-0). Everything is restored afterwards.
"""
import os, subprocess, sys, time

CCU, CODEC, RPIO = 0x02001000, 0x02030000, 0x07022000

LOG = open("/root/codec_tone.log", "a")


def log(*msg):
    msg = " ".join(str(m) for m in msg)
    print(msg, flush=True)
    LOG.write(msg + "\n")
    LOG.flush()
    os.fsync(LOG.fileno())


def rd(a):
    """32-bit access via busybox devmem; mmap+struct may split into bytes."""
    return int(subprocess.check_output(["busybox", "devmem", hex(a)]), 16)


def wr(a, v):
    log("wr %08x = %08x" % (a, v & 0xffffffff))
    subprocess.check_call(["busybox", "devmem", hex(a), "32", hex(v & 0xffffffff)])


def upd(a, mask, val):
    wr(a, (rd(a) & ~mask) | (val & mask))


secs = float(sys.argv[1]) if len(sys.argv) > 1 else 4
clk = sys.argv[2] if len(sys.argv) > 2 else "osc"
hp = len(sys.argv) > 3 and sys.argv[3] == "hp"

regs = [CCU + 0x078, CCU + 0x178, CCU + 0xa60, CODEC + 0x00, CODEC + 0x04,
        CODEC + 0x10, CODEC + 0x28, CODEC + 0x310, CODEC + 0x31c,
        CODEC + 0x324, CODEC + 0x348, RPIO + 0x00, RPIO + 0x10]
saved = {a: rd(a) for a in regs}
log("before:", " ".join("%x=%08x" % (a, v) for a, v in saved.items()))

try:
    if clk == "pll":
        wr(CCU + 0x178, 0xC001EB85)              # SDM pattern, 196.608 MHz
        # N=40 (39), M=5 (4), SDM on, output gate 27, en/ldo/lock-en 29..31
        wr(CCU + 0x078, (7 << 29) | (1 << 27) | (1 << 24) | (4 << 16) | (39 << 8))
        for _ in range(100):
            if rd(CCU + 0x078) & (1 << 28):
                break
            time.sleep(0.001)
        log("pll 078=%08x locked=%d" % (rd(CCU + 0x078), rd(CCU + 0x078) >> 28 & 1))
        wr(CCU + 0xa60, (1 << 31) | 7)           # gate, mux 0, M=8 -> 24.576 MHz
        upd(CODEC + 0x28, 1 << 8, 0)
    else:
        upd(CODEC + 0x28, 1 << 8, 1 << 8)        # CODEC_CLK_SEL = OSC24M

    # Analog power: ALDO_EN 31, VRP_LDO_EN 24
    upd(CODEC + 0x348, (1 << 31) | (1 << 24), (1 << 31) | (1 << 24))
    time.sleep(0.05)
    upd(CODEC + 0x31c, 1 << 1, 1 << 1)           # vendor init: RAMP bit 1
    # DAC_AN: CPLDO 1.2 V + en, DACL/R en, LINEOUTL/R en, unmute, gain 0x1a
    an = (3 << 24) | (1 << 7) | (1 << 15) | (1 << 14) | (1 << 13) | (1 << 12) \
        | (1 << 11) | (1 << 10) | 0x1a
    upd(CODEC + 0x310, (3 << 24) | 0xfcff | 0x1f, an)
    if hp:
        upd(CODEC + 0x324, 1 << 15, 1 << 15)
    upd(CODEC + 0x04, 0x1ffff, (1 << 16) | 0xa0a0)   # DAC_VOL_SEL, 0 dB
    upd(CODEC + 0x28, 3 << 9, 1 << 9)            # pattern: -6 dB sine
    upd(CODEC + 0x00, (1 << 31) | (0x3f << 12), 1 << 31)  # DAC_DIG_EN, DVOL 0
    # PA: PL2 output high
    upd(RPIO + 0x10, 1 << 2, 1 << 2)
    upd(RPIO + 0x00, 0xf << 8, 1 << 8)
    log("playing:", " ".join("%x=%08x" % (a, rd(a)) for a in regs))
    time.sleep(secs)
finally:
    upd(RPIO + 0x00, 0xf << 8, saved[RPIO + 0x00])
    upd(RPIO + 0x10, 1 << 2, saved[RPIO + 0x10])
    for a in (CODEC + 0x00, CODEC + 0x28, CODEC + 0x04, CODEC + 0x324,
              CODEC + 0x310, CODEC + 0x31c, CODEC + 0x348, CCU + 0xa60,
              CCU + 0x078, CCU + 0x178):
        wr(a, saved[a])
    log("restored")
