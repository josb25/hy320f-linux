#!/usr/bin/env python3
"""Compare the open KSC grid (ksc-lut.c) with Android's libksc.so; offline.

Runs libksc under Unicorn (ksc-native.py) and the C build (ksc-grid) for
the same corners and compares where the grid lies (region, row stride)
and the coordinate grids entry by entry.
Needs the private saved libksc.so (not tracked), Unicorn, pyelftools, cc.

    check-ksc-native.py LIBKSC [--cases N] [--seed S] [--tolerance T]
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
SRC_W, SRC_H = 1920, 1080


def native_module():
    spec = importlib.util.spec_from_file_location("ksc_native", HERE / "ksc-native.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def driver_state(w, h):
    """The driver's state as GET returns it: source and panel windows."""
    state = bytearray(0x154)
    struct.pack_into("<ii", state, 0x38, w, h)
    struct.pack_into("<ii", state, 0x48, w, h)
    return bytes(state)


def build(tmp):
    exe = Path(tmp) / "ksc-grid"
    subprocess.check_call(["cc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                           str(HERE / "ksc-grid.c"), str(HERE / "ksc-lut.c"),
                           "-lm", "-o", str(exe)])
    return exe


def corners(rng):
    """Random corners as a keystone menu would set them: each corner moved
    inwards by up to a quarter of the panel."""
    dx, dy = SRC_W // 4, SRC_H // 4
    w, h = SRC_W - 1, SRC_H - 1
    return [(rng.randint(0, dx), rng.randint(0, dy)),
            (w - rng.randint(0, dx), rng.randint(0, dy)),
            (rng.randint(0, dx), h - rng.randint(0, dy)),
            (w - rng.randint(0, dx), h - rng.randint(0, dy))]


def native_layout(lib):
    """Hooks ksc_cal_lut, the grid fill, to read the region and the row
    stride from its context: (x0, y0, x1, y1, stride)."""
    from unicorn import UC_HOOK_CODE
    from unicorn.arm_const import UC_ARM_REG_R0
    seen = []
    entry = lib.exports["ksc_cal_lut"] & ~1
    lib.mu.hook_add(UC_HOOK_CODE, lambda uc, a, s, _: seen.append(lib.rd(UC_ARM_REG_R0)),
                    begin=entry, end=entry + 1)

    def read():
        raw = lib.read(seen[-1], 0x48)
        return struct.unpack_from("<hhhh", raw, 0x40) + struct.unpack_from("<H", raw, 0x36)
    return read


def words(data, count):
    return struct.unpack(f"<{count}I", data[:4 * count].ljust(4 * count, b"\0"))


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("library", type=Path)
    parser.add_argument("--cases", type=int, default=40)
    parser.add_argument("--seed", type=int, default=726)
    parser.add_argument("--tolerance", type=int, default=1,
                        help="largest allowed difference per coordinate, 1/16 px")
    args = parser.parse_args()
    native = native_module()
    rng = random.Random(args.seed)
    cases = [[(0, 0), (SRC_W - 1, 0), (0, SRC_H - 1), (SRC_W - 1, SRC_H - 1)]]
    cases += [corners(rng) for _ in range(args.cases)]
    worst_all, exact_all, total_all, failed = 0, 0, 0, 0
    with tempfile.TemporaryDirectory() as tmp:
        exe = build(tmp)
        for points in cases:
            lib = native.Libksc(args.library, driver_state(SRC_W, SRC_H))
            layout = native_layout(lib)
            if native.set_coordinates(lib, 100.0, 100.0, points):
                raise SystemExit(f"libksc refused {points}")
            x0, y0, x1, y1, stride = layout()
            flat = [str(v) for p in points for v in p]
            run = subprocess.run([str(exe), str(SRC_W), str(SRC_H)] + flat,
                                 capture_output=True, check=True)
            ox0, oy0, ox1, oy1, columns, rows, ostride = map(int, run.stderr.split())
            if (x0, y0, x1, y1, stride) != (ox0, oy0, ox1, oy1, ostride):
                print(f"FAIL {points}: native region {(x0, y0, x1, y1)} stride {stride}, "
                      f"open {(ox0, oy0, ox1, oy1)} stride {ostride}")
                failed += 1
                continue
            count = rows * stride
            want = words(lib.lut(), count)
            # The filter tables follow on the next 4 KiB page.
            lut = lib.lut()
            if any(lut[4 * count:(4 * count + 0xFFF) & ~0xFFF]):
                raise SystemExit(f"native grid longer than {rows} rows for {points}")
            got = words(run.stdout, count)
            worst, exact = 0, 0
            for j in range(rows):
                for i in range(stride):
                    a, b = want[j * stride + i], got[j * stride + i]
                    if i >= columns:
                        if a or b:
                            raise SystemExit(f"padding not zero at row {j} column {i}: native {a:#x} open {b:#x}")
                        continue
                    d = max(abs((a >> 16) - (b >> 16)), abs((a & 0xFFFF) - (b & 0xFFFF)))
                    worst = max(worst, d)
                    exact += d == 0
            total = rows * columns
            worst_all = max(worst_all, worst)
            exact_all += exact
            total_all += total
            if worst > args.tolerance:
                failed += 1
                print(f"FAIL {points}: worst {worst}/16 px, {exact}/{total} exact")
    print(f"{len(cases)} corner sets, {total_all} grid points: "
          f"{100 * exact_all / total_all:.2f} % exact, worst {worst_all}/16 px, "
          f"{failed} over tolerance {args.tolerance}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
