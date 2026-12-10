#!/usr/bin/env python3
"""Run functions of Android's 32-bit lib_dp_app.so under Unicorn and log
the display registers they program (dynamic trace without Android).

Imports become stubs (ARM "bx lr") with Python handlers; dp_reg_p2v is the
identity, physical 0x05000000-0x07000000 is plain RAM with a write log.
"""
import math
import ctypes
import ctypes.util
import os
import struct
import sys

from elftools.elf.elffile import ELFFile
from elftools.elf.relocation import RelocationSection
from unicorn import (UC_ARCH_ARM, UC_HOOK_CODE, UC_HOOK_MEM_UNMAPPED,
                     UC_HOOK_MEM_WRITE, UC_MODE_ARM, Uc)
from unicorn.arm_const import *

LIB = os.environ.get("DPLIB", "lib/lib_dp_app.so")
REG0, REG1 = 0x05000000, 0x07000000
STUB, DATA, STACK, HEAP = 0x10000000, 0x11000000, 0x20000000, 0x30000000
RET = 0x0fff0000          # return trap
STRICT = os.environ.get("DP_EMU_STRICT") == "1"
# Native libm provides IEEE infinity/NaN behavior that Python's integer
# floor/ceil operations do not. ARM internal arithmetic still runs in Unicorn.
_libm = ctypes.CDLL(ctypes.util.find_library("m") or "libm.so.6")
_float_math = {}
for _name in ("roundf", "floorf", "ceilf", "powf", "log2f", "expf", "logf", "sqrtf", "fabsf", "log10f", "exp2f"):
    _fn = getattr(_libm, _name)
    _fn.argtypes = [ctypes.c_float] * (2 if _name == "powf" else 1)
    _fn.restype = ctypes.c_float
    _float_math[_name] = _fn
_double_math = {}
for _name in ("log10", "floor", "pow", "log", "exp"):
    _fn = getattr(_libm, _name)
    _fn.argtypes = [ctypes.c_double] * (2 if _name == "pow" else 1)
    _fn.restype = ctypes.c_double
    _double_math[_name] = _fn

mu = Uc(UC_ARCH_ARM, UC_MODE_ARM)
elf = ELFFile(open(LIB, "rb"))
raw = open(LIB, "rb").read()
top = 0
for s in elf.iter_segments():
    if s["p_type"] == "PT_LOAD":
        top = max(top, s["p_vaddr"] + s["p_memsz"])
mu.mem_map(0, (top + 0xfff) & ~0xfff)
for s in elf.iter_segments():
    if s["p_type"] == "PT_LOAD":
        mu.mem_write(s["p_vaddr"], raw[s["p_offset"]:s["p_offset"] + s["p_filesz"]])
mu.mem_map(REG0, REG1 - REG0)
mu.mem_map(STUB, 0x100000)
mu.mem_map(DATA, 0x100000)
mu.mem_map(STACK, 0x100000)
mu.mem_map(HEAP, 0x1000000)
mu.mem_map(RET, 0x1000)
mu.mem_write(RET, b"\xfe\xff\xff\xea")        # b .

stubs, syms = {}, {}
nstub = 0
# Android uses APS2-packed dynamic REL entries for local vtables as well as
# ordinary PLT relocations. Decode both; base-zero RELATIVE/RELR need no bias.
import importlib.util
from pathlib import Path
_rspec = importlib.util.spec_from_file_location("elf_relocs", Path(__file__).with_name("elf-relocs.py"))
_relocs = importlib.util.module_from_spec(_rspec)
_rspec.loader.exec_module(_relocs)
for offset, t, sym in _relocs.arm32_rel(elf):
    if t == 23:  # R_ARM_RELATIVE, load bias is zero
        continue
    if t == 0:   # R_ARM_NONE
        continue
    if t not in (21, 22, 2):
        raise ValueError("unsupported ARM relocation type: " + str(t))
    name = sym.name
    if sym["st_shndx"] != "SHN_UNDEF":
        val = sym["st_value"]
    elif name not in syms:
        if t == 22 or sym["st_info"]["type"] == "STT_FUNC":
            a = STUB + 4 * nstub
            mu.mem_write(a, b"\x1e\xff\x2f\xe1")
            stubs[a] = name
        else:
            a = DATA + 0x100 * nstub
        nstub += 1
        syms[name] = val = a
    else:
        val = syms[name]
    if t == 2:
        val += struct.unpack("<I", mu.mem_read(offset, 4))[0]
    mu.mem_write(offset, struct.pack("<I", val & 0xffffffff))

heap = [HEAP]


def rd(r):
    return mu.reg_read(r)


def f(r):
    return struct.unpack("<f", struct.pack("<I", rd(r)))[0]


def retf(x):
    mu.reg_write(UC_ARM_REG_R0, struct.unpack("<I", struct.pack("<f", x))[0])


def retd(x):
    lo, hi = struct.unpack("<II", struct.pack("<d", x))
    mu.reg_write(UC_ARM_REG_R0, lo)
    mu.reg_write(UC_ARM_REG_R1, hi)


def d01():
    return struct.unpack("<d", struct.pack("<II", rd(UC_ARM_REG_R0), rd(UC_ARM_REG_R1)))[0]


def cstr(a):
    s = bytes(mu.mem_read(a, 256))
    return s[:s.find(b"\0")].decode(errors="replace")


log = []
calls = []
unknown = set()


def h_stub(uc, addr, size, _):
    name = stubs.get(addr)
    if name is None:
        return
    r0, r1, r2 = rd(UC_ARM_REG_R0), rd(UC_ARM_REG_R1), rd(UC_ARM_REG_R2)
    calls.append(name)
    if name == "dp_reg_p2v":
        if STRICT and not REG0 <= r0 < REG1:
            raise ValueError("register translation outside simulated aperture")
        # identity into simulated RAM
    elif name == "_dp_reg_w32":
        uc.mem_write(r0, struct.pack("<I", r1))
        log.append(("w32", r0, r1))
    elif name == "_dp_reg_r32":
        uc.reg_write(UC_ARM_REG_R0, struct.unpack("<I", uc.mem_read(r0, 4))[0])
    elif name in ("memset", "__aeabi_memset"):
        if name == "__aeabi_memset":
            r1, r2 = r2, r1
        uc.mem_write(r0, bytes([r1 & 0xff]) * r2)
    elif name in ("__aeabi_memclr", "__aeabi_memclr4", "__aeabi_memclr8"):
        uc.mem_write(r0, b"\0" * r1)
    elif name in ("memcpy", "memmove", "__aeabi_memcpy", "__aeabi_memcpy4", "__aeabi_memcpy8",
                  "__aeabi_memmove", "__memcpy_chk"):
        uc.mem_write(r0, bytes(uc.mem_read(r1, r2)))
    elif name in ("roundf", "floorf", "ceilf", "powf", "log2f", "expf", "logf", "sqrtf", "fabsf",
                  "log10f", "exp2f"):
        x = f(UC_ARM_REG_R0)
        y = f(UC_ARM_REG_R1)
        retf(_float_math[name](x, y) if name == "powf" else _float_math[name](x))
    elif name in ("log10", "floor", "pow", "log", "exp"):
        x = d01()
        if name == "pow":
            y = struct.unpack("<d", struct.pack("<II", rd(UC_ARM_REG_R2), rd(UC_ARM_REG_R3)))[0]
            retd(_double_math[name](x, y))
        else:
            retd(_double_math[name](x))
    elif name in ("_Znwj", "malloc", "_Znaj"):
        uc.reg_write(UC_ARM_REG_R0, heap[0])
        heap[0] += (r0 + 15) & ~15
    elif name in ("__strrchr_chk", "strrchr"):
        s = cstr(r0)
        i = s.rfind(chr(r1))
        uc.reg_write(UC_ARM_REG_R0, r0 + i if i >= 0 else 0)
    elif name in ("dp_log_info", "dp_log_err", "dp_log_error", "dp_log_warn", "dp_log_debug", "__android_log_print"):
        if VERBOSE:
            print("   log:", cstr(rd(UC_ARM_REG_R2)) if name.startswith("dp_") else "")
    elif name == "__stack_chk_fail":
        raise SystemExit("stack_chk_fail")
    else:
        unknown.add(name)
        if STRICT:
            raise RuntimeError("unmodelled native import: " + name)
        uc.reg_write(UC_ARM_REG_R0, 0)


def h_write(uc, access, addr, size, value, _):
    if REG0 <= addr < REG1:
        log.append(("w", addr, value & ((1 << (8 * size)) - 1)))


def h_unmapped(uc, access, addr, size, value, _):
    print("unmapped access 0x%x (pc 0x%x)" % (addr, rd(UC_ARM_REG_PC)))
    return False


mu.hook_add(UC_HOOK_MEM_WRITE, h_write, begin=REG0, end=REG1)
mu.hook_add(UC_HOOK_MEM_UNMAPPED, h_unmapped)
VERBOSE = False

# VFP on
try:
    mu.reg_write(UC_ARM_REG_C1_C0_2, mu.reg_read(UC_ARM_REG_C1_C0_2) | (0xf << 20))
except Exception:
    pass
mu.reg_write(UC_ARM_REG_FPEXC, 0x40000000)


def call(fn, *args, sp=STACK + 0xff000):
    regs = (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3)
    stack = list(args[4:])
    sp -= 4 * len(stack)
    for i, a in enumerate(stack):
        mu.mem_write(sp + 4 * i, struct.pack("<I", a & 0xffffffff))
    for r, a in zip(regs, args):
        mu.reg_write(r, a & 0xffffffff)
    mu.reg_write(UC_ARM_REG_SP, sp)
    mu.reg_write(UC_ARM_REG_LR, RET)
    mu.emu_start(fn | 1, RET, count=50_000_000, timeout=5_000_000)
    if rd(UC_ARM_REG_PC) & ~1 != RET:
        raise RuntimeError("native call exceeded instruction/time budget")
    return rd(UC_ARM_REG_R0)


def w8(a, v): mu.mem_write(a, bytes([v & 0xff]))
def w16(a, v): mu.mem_write(a, struct.pack("<H", v & 0xffff))
def w32(a, v): mu.mem_write(a, struct.pack("<I", v & 0xffffffff))
def r32(a): return struct.unpack("<I", mu.mem_read(a, 4))[0]


def regs_final(entries):
    """Last value per register, from byte/half/word writes."""
    out = {}
    for kind, a, v in entries:
        out[a & ~3] = r32(a & ~3)
    return out


# fake get_system_cfg(): object whose vtable[0x14](obj, key, int *out) answers
# from Android's /vendor/etc/tvconfig/panel_config/panel_config.ini
PANEL = {"panel.gamut:tmax": 3199000, "panel.gamut:tmin": 1228, "panel.gamut:gamma": 22000,
         "panel.gamut:rx": 6180, "panel.gamut:ry": 3238, "panel.gamut:gx": 3000,
         "panel.gamut:gy": 6068, "panel.gamut:bx": 1566, "panel.gamut:by": 381,
         "panel.gamut:wx": 3127, "panel.gamut:wy": 3290}
CFG_GET = STUB + 0xff000
mu.mem_write(CFG_GET, b"\x1e\xff\x2f\xe1")
stubs[CFG_GET] = "cfg_get"
CFG_OBJ, CFG_VT = DATA + 0xf0000, DATA + 0xf0100
mu.mem_write(CFG_OBJ, struct.pack("<I", CFG_VT))
for i in range(32):
    mu.mem_write(CFG_VT + 4 * i, struct.pack("<I", CFG_GET))
cfg_seen = []


def h_cfg(uc, addr, size, _):
    if addr == CFG_GET:
        key = cstr(rd(UC_ARM_REG_R1))
        cfg_seen.append(key)
        if key in PANEL:
            uc.mem_write(rd(UC_ARM_REG_R2), struct.pack("<i", PANEL[key]))
            uc.reg_write(UC_ARM_REG_R0, 1)
        else:
            uc.reg_write(UC_ARM_REG_R0, 0)
    elif stubs.get(addr) == "_Z14get_system_cfgv":
        uc.reg_write(UC_ARM_REG_R0, CFG_OBJ)


_old = h_stub


def h_stub2(uc, addr, size, x):
    if addr == CFG_GET or stubs.get(addr) == "_Z14get_system_cfgv":
        calls.append(stubs[addr])
        return h_cfg(uc, addr, size, x)
    return _old(uc, addr, size, x)


mu.hook_add(UC_HOOK_CODE, h_stub2, begin=STUB, end=STUB + 0x100000)
