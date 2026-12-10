#!/usr/bin/env python3
"""VE speed test helpers (run as root on the HY320F, kernel with Cedrus).

  vetest.py show             DCDC1-3 voltages, VE clock register, PLL_VE
  vetest.py volt MV          set DCDC3 (stock ve-supply) to MV, 900..1000 only,
                             and only if it now reads 850..1000 mV (a logic
                             rail, not DRAM)
  vetest.py clk 400|480|576  VE clock: periph0 400M, periph0 480M, PLL_VE 576
                             (24 MHz x 48 / 2). Cedrus must be idle.

The PMIC (AXP1530 = AXP313A layout) is read and written through the bus
with I2C_SLAVE_FORCE, past the axp20x driver: test only. DCDC3 value
0..70 = 500 + 10 n mV, 71..102 = 1220 + 20 (n - 71) mV.
"""
import fcntl
import glob
import mmap
import os
import struct
import sys
import time

I2C_SLAVE_FORCE = 0x0706
ADDR = 0x36
REG = {"dcdc1": 0x13, "dcdc2": 0x14, "dcdc3": 0x15}
CCU = 0x02001000
VE_CLK, PLL_VE = 0x690, 0x058


def bus():
    for dev in glob.glob("/sys/bus/i2c/devices/*-0036"):
        n = os.path.basename(dev).split("-")[0]
        return f"/dev/i2c-{n}"
    sys.exit("no PMIC at 0x36")


def i2c(fn):
    fd = os.open(bus(), os.O_RDWR)
    try:
        fcntl.ioctl(fd, I2C_SLAVE_FORCE, ADDR)
        return fn(fd)
    finally:
        os.close(fd)


def rd(reg):
    def f(fd):
        os.write(fd, bytes([reg]))
        return os.read(fd, 1)[0]
    return i2c(f)


def wr(reg, val):
    i2c(lambda fd: os.write(fd, bytes([reg, val])))


def mv(code):
    code &= 0x7f
    return 500 + 10 * code if code <= 70 else 1220 + 20 * (code - 71)


class Ccu:
    def __init__(self):
        self.fd = os.open("/dev/mem", os.O_RDWR | os.O_SYNC)
        self.m = mmap.mmap(self.fd, 0x1000, offset=CCU)
        self.v = memoryview(self.m).cast("I")  # 32-bit accesses only

    def __getitem__(self, off):
        return self.v[off // 4]

    def __setitem__(self, off, val):
        self.v[off // 4] = val & 0xffffffff


def show():
    for name, reg in REG.items():
        raw = rd(reg)
        print(f"{name}: 0x{raw:02x} = {mv(raw)} mV")
    c = Ccu()
    ve, pll = c[VE_CLK], c[PLL_VE]
    src = {0: "pll-ve", 1: "periph0-480M", 2: "periph0-400M", 3: "periph0-300M"}
    print(f"VE_CLK 0x{ve:08x}: gate {ve >> 31}, {src.get(ve >> 24 & 7, '?')}, M {(ve & 31) + 1}")
    n, p0 = (pll >> 8 & 0xff) + 1, (pll >> 20 & 7) + 1
    print(f"PLL_VE 0x{pll:08x}: en {pll >> 31}, lock {pll >> 28 & 1}, 24*{n}/{p0} = {24 * n // p0} MHz")


def volt(target):
    if not 900 <= target <= 1000:
        sys.exit("only 900..1000 mV")
    raw = rd(REG["dcdc3"])
    now = mv(raw)
    if not 850 <= now <= 1000:
        sys.exit(f"DCDC3 reads {now} mV: not a VE/logic level, not touching it")
    code = (target - 500) // 10
    # step 10 mV at a time, like the stock regulator-step-delay (25 us)
    cur = raw & 0x7f
    while cur != code:
        cur += 1 if code > cur else -1
        wr(REG["dcdc3"], (raw & 0x80) | cur)
        time.sleep(0.001)
    print(f"DCDC3 {now} -> {mv(rd(REG['dcdc3']))} mV")


def clk(mhz):
    c = Ccu()
    ve = c[VE_CLK]
    gate = ve & (1 << 31)
    if mhz in (400, 480):
        c[VE_CLK] = gate | ((2 if mhz == 400 else 1) << 24)
    elif mhz == 576:
        pll = c[PLL_VE]
        if not pll >> 28 & 1 or (pll >> 8 & 0xff) != 47:
            # EN, LDO, LOCK_EN, output gate off; N = 48, P0 = 2
            c[PLL_VE] = (7 << 29) | (1 << 20) | (47 << 8)
            for _ in range(100):
                if c[PLL_VE] >> 28 & 1:
                    break
                time.sleep(0.001)
            else:
                sys.exit(f"PLL_VE did not lock: 0x{c[PLL_VE]:08x}")
            c[PLL_VE] = c[PLL_VE] | (1 << 27)
        c[VE_CLK] = gate
    else:
        sys.exit("400, 480 or 576")
    show()


if __name__ == "__main__":
    cmd = sys.argv[1] if len(sys.argv) > 1 else "show"
    if cmd == "show":
        show()
    elif cmd == "volt":
        volt(int(sys.argv[2]))
    elif cmd == "clk":
        clk(int(sys.argv[2]))
    else:
        sys.exit(__doc__)
