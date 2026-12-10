#!/usr/bin/env python3
"""Compare hy320f-keystone's plan with the vendor code; offline only.

For the identity and random corner sets: the vendor chain is libksc.so
(ksc-native.py) for the SET state, then the module's ksc_reg_update_all
(ksc-ko-regs.py) on a register dump of the KSC as the bootloader leaves
it. Ours is `hy320f-keystone plan`. Compared: every register our plan
writes, the grid region and stride, where the filter tables start, and
the filter taps (ours are our own design: reported, not required equal).

    check-ksc-apply.py LIBKSC KO LIVE_REGS [--cases N] [--seed S]

Needs the private libksc.so and sunxi_ksc.ko (not tracked), Unicorn,
pyelftools and cc. Nothing here touches a device.
"""
import argparse
import importlib.util
import random
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
PANEL_W, PANEL_H = 1920, 1080
LUT_PHYS = 0x7BC00000
# Live status and counters, and 0xdc, which the vendor code always sets.
IGNORE = {0x08, 0x0C, 0xDC, 0xFC, 0x100}


def load(name, file):
    spec = importlib.util.spec_from_file_location(name, HERE / file)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


native = load("ksc_native", "ksc-native.py")
ko = load("ksc_ko_regs", "ksc-ko-regs.py")


def driver_state():
    """The driver context as ksc_online_enable(..., 1920, 1080, 8 bit) and
    the bootloader's frame banks leave it (docs/keystone.md)."""
    c = bytearray(0x1C0)
    for offset, value in ((0x38, PANEL_W), (0x3C, PANEL_H), (0x40, PANEL_W),
                          (0x44, PANEL_H), (0x48, PANEL_W), (0x4C, PANEL_H),
                          (0x50, 12), (0x54, 6), (0x58, 12), (0xA8, 0x800000),
                          (0xAC, 0x80), (0x160, 0x7AD26000), (0x168, 0x7B11C000),
                          (0x170, PANEL_W * PANEL_H)):
        struct.pack_into("<I", c, offset, value)
    c[0x60] = 8
    c[0x8C] = 1
    struct.pack_into("<HH", c, 0xC0, PANEL_W - 1, PANEL_H - 1)
    return c


def vendor(lib_path, module, live, points):
    state = driver_state()
    lib = native.Libksc(lib_path, bytes(state[:0x154]))
    if native.set_coordinates(lib, 100.0, 100.0, points):
        raise RuntimeError("libksc_set_para failed")
    state[:0x154] = lib.sets[-1]
    struct.pack_into("<I", state, 0x17C, LUT_PHYS)
    return module.update_all(bytes(state), live), lib.lut()


def ours(tool, points, out):
    args = [str(v) for p in points for v in p]
    text = subprocess.run([tool, "plan", str(out), *args], check=True,
                          capture_output=True, text=True).stdout
    return [tuple(int(x, 16) for x in line.split()) for line in text.splitlines()]


def corners(rng):
    """Each panel corner moved inwards by up to a quarter of the panel."""
    qx, qy = PANEL_W // 4 - 1, PANEL_H // 4 - 1
    return [(rng.randint(0, qx), rng.randint(0, qy)),
            (PANEL_W - 1 - rng.randint(0, qx), rng.randint(0, qy)),
            (rng.randint(0, qx), PANEL_H - 1 - rng.randint(0, qy)),
            (PANEL_W - 1 - rng.randint(0, qx), PANEL_H - 1 - rng.randint(0, qy))]


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("library", type=Path)
    parser.add_argument("module", type=Path)
    parser.add_argument("live", type=Path)
    parser.add_argument("--cases", type=int, default=20)
    parser.add_argument("--seed", type=int, default=726)
    args = parser.parse_args()
    rng = random.Random(args.seed)
    live = ko.read_regs(args.live)
    module = ko.Module(args.module)
    bad = 0
    worst_tap = 0
    with tempfile.TemporaryDirectory() as tmp:
        tool = Path(tmp) / "hy320f-keystone"
        subprocess.run(["cc", "-O2", "-Wall", "-Werror", "-o", str(tool),
                        str(HERE / "hy320f-keystone.c"), str(HERE / "ksc-lut.c"), "-lm"],
                       check=True)
        sets = [[(1, 0), (1918, 0), (0, 1079), (1919, 1079)]]
        sets += [corners(rng) for _ in range(args.cases)]
        for points in sets:
            after, vendor_lut = vendor(args.library, module, live, points)
            out = Path(tmp) / "lut.bin"
            plan = ours(tool, points, out)
            mine = out.read_bytes()
            problems = []
            for offset, value, clear in plan:
                if offset in IGNORE:
                    continue
                want = after[offset]
                got = (live.get(offset, 0) & ~clear & 0xFFFFFFFF) | value
                if got != want:
                    problems.append(f"{offset:03x} ours {got:08x} vendor {want:08x}")
            filter_at = after[0x94] - LUT_PHYS
            if (dict((o, v) for o, v, _ in plan)[0x94] - LUT_PHYS) != filter_at:
                problems.append("filter offset")
            theirs = struct.unpack("<192b", vendor_lut[filter_at:filter_at + 192]
                                   .ljust(192, b"\0"))
            taps = struct.unpack("<192b", mine[filter_at:filter_at + 192])
            worst_tap = max(worst_tap, max(abs(a - b) for a, b in zip(taps, theirs)))
            status = "ok" if not problems else "; ".join(problems)
            print(" ".join(f"{x},{y}" for x, y in points).ljust(48), status)
            bad += bool(problems)
    print(f"{len(sets) - bad}/{len(sets)} sets match the vendor registers; "
          f"filter taps differ by up to {worst_tap}/128")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
