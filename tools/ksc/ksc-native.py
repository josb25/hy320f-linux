#!/usr/bin/env python3
"""Run Android's libksc.so (keystone math) under Unicorn; offline only.

Calls the library as libdisplayconfig.so's keystoneSetCoordinates does:
libksc_init, libksc_get_para, four corner points and the panel size into
the 0x108-byte para struct, libksc_set_para. /dev/ksc is simulated: the
GET ioctl answers with a given (default zero) 0x154-byte driver state,
mmap gives the 1 MiB LUT window, the SET ioctl's struct is recorded.

Needs the private saved libksc.so (not tracked), Unicorn and pyelftools.
No device nodes, sockets or ADB are used.

    ksc-native.py LIBKSC ZOOM_H ZOOM_V X0 Y0 X1 Y1 X2 Y2 X3 Y3 [--state FILE] [--out DIR]

writes DIR/set.bin (the committed driver struct), DIR/lut.bin (the LUT
window up to its last non-zero byte) and prints a summary.
"""
import argparse
import ctypes
import ctypes.util
import importlib.util
import math
import struct
import sys
from pathlib import Path

from elftools.elf.elffile import ELFFile
from unicorn import UC_ARCH_ARM, UC_HOOK_CODE, UC_HOOK_MEM_UNMAPPED, UC_MODE_ARM, Uc
from unicorn.arm_const import (UC_ARM_REG_C1_C0_2, UC_ARM_REG_FPEXC, UC_ARM_REG_LR,
                               UC_ARM_REG_PC, UC_ARM_REG_R0, UC_ARM_REG_R1,
                               UC_ARM_REG_R2, UC_ARM_REG_R3, UC_ARM_REG_SP)

HERE = Path(__file__).resolve().parent
STUB, DATA, STACK, HEAP, LUT, RET = (0x10000000, 0x11000000, 0x20000000, 0x30000000,
                                     0x40000000, 0x0fff0000)
LUT_SIZE = 0x100000
STATE_SIZE = 0x154
PARA_SIZE = 0x108
FD = 3
IOC_SET = 0x41546B00   # _IOW('k', 0, 0x154)
IOC_GET = 0x41546B01   # _IOW('k', 1, 0x154)
IOC_ONLINE = 0x401C6B02

_libm = ctypes.CDLL(ctypes.util.find_library("m") or "libm.so.6")
for _name, _n in (("floor", 1), ("sin", 1), ("cos", 1), ("hypot", 2)):
    _fn = getattr(_libm, _name)
    _fn.argtypes = [ctypes.c_double] * _n
    _fn.restype = ctypes.c_double


def _load_relocs():
    spec = importlib.util.spec_from_file_location(
        "elf_relocs", HERE.parent / "android-re" / "elf-relocs.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


class Libksc:
    """libksc.so loaded into Unicorn, with a simulated /dev/ksc."""

    def __init__(self, path, state=b""):
        self.state = bytes(state).ljust(STATE_SIZE, b"\0")[:STATE_SIZE]
        self.sets = []
        self.ioctls = []
        self.prints = []
        self.unknown = set()
        raw = Path(path).read_bytes()
        elf = ELFFile(open(path, "rb"))
        mu = self.mu = Uc(UC_ARCH_ARM, UC_MODE_ARM)
        top = max(s["p_vaddr"] + s["p_memsz"] for s in elf.iter_segments()
                  if s["p_type"] == "PT_LOAD")
        mu.mem_map(0, (top + 0xfff) & ~0xfff)
        for s in elf.iter_segments():
            if s["p_type"] == "PT_LOAD":
                mu.mem_write(s["p_vaddr"], raw[s["p_offset"]:s["p_offset"] + s["p_filesz"]])
        for base, size in ((STUB, 0x100000), (DATA, 0x100000), (STACK, 0x100000),
                           (HEAP, 0x1000000), (LUT, LUT_SIZE), (RET, 0x1000)):
            mu.mem_map(base, size)
        mu.mem_write(RET, b"\xfe\xff\xff\xea")  # b .
        self.heap = HEAP
        self.stubs = {}
        self.exports = {}
        for sym in elf.get_section_by_name(".dynsym").iter_symbols():
            if sym["st_shndx"] != "SHN_UNDEF" and sym["st_info"]["type"] == "STT_FUNC":
                self.exports[sym.name] = sym["st_value"]
        syms = {}
        for offset, kind, sym in _load_relocs().arm32_rel(elf):
            if kind in (0, 23):  # NONE, RELATIVE (bias zero)
                continue
            if kind not in (2, 21, 22):
                raise ValueError(f"unsupported ARM relocation {kind}")
            if sym["st_shndx"] != "SHN_UNDEF":
                value = sym["st_value"]
            elif sym.name in syms:
                value = syms[sym.name]
            else:
                if kind == 22 or sym["st_info"]["type"] == "STT_FUNC":
                    value = STUB + 4 * len(syms)
                    mu.mem_write(value, b"\x1e\xff\x2f\xe1")  # bx lr
                    self.stubs[value] = sym.name
                else:
                    value = DATA + 0x100 * len(syms)
                syms[sym.name] = value
            if kind == 2:
                value += struct.unpack("<I", mu.mem_read(offset, 4))[0]
            mu.mem_write(offset, struct.pack("<I", value & 0xFFFFFFFF))
        # The stack guard: any constant works.
        if "__stack_chk_guard" in syms:
            mu.mem_write(syms["__stack_chk_guard"], struct.pack("<I", 0x5A5A1234))
        mu.hook_add(UC_HOOK_CODE, self._stub, begin=STUB, end=STUB + 0x100000)
        mu.hook_add(UC_HOOK_MEM_UNMAPPED, self._unmapped)
        try:
            mu.reg_write(UC_ARM_REG_C1_C0_2, mu.reg_read(UC_ARM_REG_C1_C0_2) | (0xF << 20))
        except Exception:
            pass
        mu.reg_write(UC_ARM_REG_FPEXC, 0x40000000)

    # -- memory helpers
    def rd(self, reg):
        return self.mu.reg_read(reg)

    def read(self, addr, size):
        return bytes(self.mu.mem_read(addr, size))

    def write(self, addr, data):
        self.mu.mem_write(addr, bytes(data))

    def u32(self, addr):
        return struct.unpack("<I", self.read(addr, 4))[0]

    def alloc(self, size):
        addr = self.heap
        self.heap += (size + 15) & ~15
        self.write(addr, b"\0" * size)
        return addr

    def cstr(self, addr):
        data = self.read(addr, 256)
        return data[:data.find(b"\0")].decode(errors="replace")

    def _double(self, lo_reg, hi_reg):
        return struct.unpack("<d", struct.pack("<II", self.rd(lo_reg), self.rd(hi_reg)))[0]

    def _ret_double(self, value):
        lo, hi = struct.unpack("<II", struct.pack("<d", value))
        self.mu.reg_write(UC_ARM_REG_R0, lo)
        self.mu.reg_write(UC_ARM_REG_R1, hi)

    def _ret(self, value):
        self.mu.reg_write(UC_ARM_REG_R0, value & 0xFFFFFFFF)

    # -- imports
    def _stub(self, uc, addr, size, _):
        name = self.stubs.get(addr)
        if name is None:
            return
        r0, r1, r2, r3 = (self.rd(r) for r in (UC_ARM_REG_R0, UC_ARM_REG_R1,
                                                UC_ARM_REG_R2, UC_ARM_REG_R3))
        if name in ("memset", "__aeabi_memset", "__aeabi_memset4", "__aeabi_memset8"):
            if name != "memset":
                r1, r2 = r2, r1
            self.write(r0, bytes([r1 & 0xFF]) * r2)
        elif name in ("__aeabi_memclr", "__aeabi_memclr4", "__aeabi_memclr8"):
            self.write(r0, b"\0" * r1)
        elif name in ("memcpy", "__aeabi_memcpy", "__aeabi_memcpy4", "__aeabi_memcpy8"):
            self.write(r0, self.read(r1, r2))
        elif name == "malloc":
            self._ret(self.alloc(r0))
        elif name in ("sem_init", "sem_wait", "sem_post", "close", "munmap"):
            self._ret(0)
        elif name == "__open_2":
            path = self.cstr(r0)
            if path != "/dev/ksc":
                raise RuntimeError("open of " + path)
            self._ret(FD)
        elif name == "ioctl":
            self._ioctl(r0, r1, r2)
        elif name == "mmap":
            if r1 != LUT_SIZE:
                raise RuntimeError(f"mmap of {r1:#x} bytes")
            self._ret(LUT)
        elif name == "floor":
            self._ret_double(_libm.floor(self._double(UC_ARM_REG_R0, UC_ARM_REG_R1)))
        elif name == "sin":
            self._ret_double(_libm.sin(self._double(UC_ARM_REG_R0, UC_ARM_REG_R1)))
        elif name == "hypot":
            self._ret_double(_libm.hypot(self._double(UC_ARM_REG_R0, UC_ARM_REG_R1),
                                         self._double(UC_ARM_REG_R2, UC_ARM_REG_R3)))
        elif name == "sincos":
            x = self._double(UC_ARM_REG_R0, UC_ARM_REG_R1)
            self.write(r2, struct.pack("<d", _libm.sin(x)))
            self.write(r3, struct.pack("<d", _libm.cos(x)))
        elif name in ("printf", "puts", "perror"):
            caller = (self.rd(UC_ARM_REG_LR) & ~1) - 4
            self.prints.append(f"{caller:#06x} {self.cstr(r0)}")
        elif name == "__errno":
            self._ret(DATA + 0xFF000)
        elif name == "strerror":
            self._ret(DATA + 0xFF100)
        elif name == "__stack_chk_fail":
            raise RuntimeError("stack check failed")
        else:
            self.unknown.add(name)
            raise RuntimeError("unmodelled import " + name)

    def _ioctl(self, fd, cmd, arg):
        if fd != FD:
            raise RuntimeError(f"ioctl on fd {fd}")
        self.ioctls.append(cmd)
        if cmd in (IOC_GET, IOC_SET):
            buffer = self.u32(arg)
            if cmd == IOC_GET:
                self.write(buffer, self.state)
            else:
                self.sets.append(self.read(buffer, STATE_SIZE))
                self.state = self.sets[-1]
        elif cmd != IOC_ONLINE:
            raise RuntimeError(f"ioctl {cmd:#x}")
        self._ret(0)

    def _unmapped(self, uc, access, addr, size, value, _):
        raise RuntimeError(f"unmapped access {addr:#x} at pc {self.rd(UC_ARM_REG_PC):#x}")

    # -- calls
    def call(self, name, *args):
        if len(args) > 4:
            raise ValueError("stack arguments are not needed here")
        for reg, value in zip((UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3), args):
            self.mu.reg_write(reg, value & 0xFFFFFFFF)
        self.mu.reg_write(UC_ARM_REG_SP, STACK + 0xFF000)
        self.mu.reg_write(UC_ARM_REG_LR, RET)
        self.mu.emu_start(self.exports[name] | 1, RET, count=400_000_000)
        if self.rd(UC_ARM_REG_PC) & ~1 != RET:
            raise RuntimeError(name + " did not return")
        return struct.unpack("<i", struct.pack("<I", self.rd(UC_ARM_REG_R0)))[0]

    def lut(self):
        data = self.read(LUT, LUT_SIZE)
        return data[:len(data.rstrip(b"\0"))]


def set_coordinates(lib, zoom_h, zoom_v, points):
    """keystoneSetCoordinates(zoom_h, zoom_v, p0, p1, p2, p3) as
    libdisplayconfig.so does it: two zoom percentages (floats, 100 is
    none) and four integer corner points in panel pixels, in its
    argument order."""
    if lib.call("libksc_init"):
        raise RuntimeError("libksc_init failed")
    para = lib.alloc(PARA_SIZE)
    if lib.call("libksc_get_para", para):
        raise RuntimeError("libksc_get_para failed")
    lib.write(para + 0x00, b"\1")
    lib.write(para + 0x03, b"\1")
    for i, (x, y) in enumerate(points):
        lib.write(para + 0x08 + 8 * i, struct.pack("<ii", x, y))
    lib.write(para + 0x38, struct.pack("<ff", zoom_h, zoom_v))
    lib.write(para + 0xD4, b"\0")
    return lib.call("libksc_set_para", para)


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("library", type=Path)
    parser.add_argument("zoom", type=float, nargs=2, help="zoom percentages (100: none)")
    parser.add_argument("points", type=int, nargs=8, help="X Y of the four points")
    parser.add_argument("--state", type=Path, help="the driver's 0x154-byte state for GET")
    parser.add_argument("--out", type=Path)
    args = parser.parse_args()
    points = list(zip(args.points[::2], args.points[1::2]))
    lib = Libksc(args.library, args.state.read_bytes() if args.state else b"")
    result = set_coordinates(lib, *args.zoom, points)
    lut = lib.lut()
    print(f"set_para -> {result}; ioctls {[hex(c) for c in lib.ioctls]}; "
          f"LUT {len(lut)} bytes; prints {len(lib.prints)}")
    for line in lib.prints:
        print("  |", line.rstrip())
    if args.out:
        args.out.mkdir(parents=True, exist_ok=True)
        if lib.sets:
            (args.out / "set.bin").write_bytes(lib.sets[-1])
        (args.out / "lut.bin").write_bytes(lut)
    return 0 if result == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
