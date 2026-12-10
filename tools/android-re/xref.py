#!/usr/bin/env python3
"""Static xref for 32-bit Thumb-2 Android libs (lib_dp_app.so & co).

Splits .text into functions at push {...,lr}. Per function it reports the
strings it loads (PC-relative literal + add pc) and every register access
made through dp_reg_p2v(): movw/movt build a physical address, p2v turns it
into a pointer, ldr/str at [ptr, #off] touch register address + off.

usage: xref.py lib.so [regex on the function's strings] > out.txt
"""
import re
import struct
import sys

from capstone import CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_THUMB, Cs
from capstone.arm import (ARM_OP_IMM, ARM_OP_MEM, ARM_OP_REG, ARM_REG_PC,
                          ARM_REG_R0, ARM_REG_R1, ARM_REG_R2, ARM_REG_R3)
from elftools.elf.elffile import ELFFile
from elftools.elf.relocation import RelocationSection

import os
CALLS = os.environ.get("CALLS")
ONLY = os.environ.get("ONLY")
ARGS = (ARM_REG_R0, ARM_REG_R1, ARM_REG_R2, ARM_REG_R3)
path = sys.argv[1]
filt = re.compile(sys.argv[2], re.I) if len(sys.argv) > 2 else None
data = open(path, "rb").read()
elf = ELFFile(open(path, "rb"))


def v2o(va):
    for s in elf.iter_segments():
        if s["p_type"] == "PT_LOAD" and s["p_vaddr"] <= va < s["p_vaddr"] + s["p_filesz"]:
            return va - s["p_vaddr"] + s["p_offset"]
    return None


def u32(va):
    o = v2o(va)
    return struct.unpack_from("<I", data, o)[0] if o is not None and o + 4 <= len(data) else None


def cstr(va):
    o = v2o(va)
    if o is None:
        return None
    e = data.find(b"\0", o, o + 300)
    if e <= o:
        return None
    s = data[o:e]
    if len(s) < 3 or any((c < 0x20 or c > 0x7e) and c not in (9, 10) for c in s):
        return None
    return s.decode()


# PLT: decode ARM stubs (add ip,pc,#a / add ip,ip,#b / ldr pc,[ip,#c]!) to
# their GOT slot, map the slot to its R_ARM_JUMP_SLOT symbol.
slot2name = {}
for sec in elf.iter_sections():
    if isinstance(sec, RelocationSection):
        st = elf.get_section(sec["sh_link"])
        for r in sec.iter_relocations():
            if r["r_info_type"] == 22:
                slot2name[r["r_offset"]] = st.get_symbol(r["r_info_sym"]).name


def armimm(op_str):
    n = re.findall(r"#(-?0x[0-9a-f]+|-?\d+)(?:, (\d+))?", op_str)[0]
    v, rot = int(n[0], 0), int(n[1]) if n[1] else 0
    return ((v >> rot) | (v << (32 - rot))) & 0xffffffff if rot else v


plt = {}
ps = elf.get_section_by_name(".plt")
arm = Cs(CS_ARCH_ARM, CS_MODE_ARM)
pd, pa = ps.data(), ps["sh_addr"]
for off in range(0, len(pd) - 12, 4):
    i = list(arm.disasm(pd[off:off + 12], pa + off))
    if len(i) == 3 and i[0].mnemonic == "add" and "pc" in i[0].op_str and i[2].mnemonic == "ldr":
        slot = (pa + off + 8 + armimm(i[0].op_str) + armimm(i[1].op_str) + armimm(i[2].op_str)) & 0xffffffff
        if slot in slot2name:
            plt[pa + off] = slot2name[slot]

names = {}
for sec in elf.iter_sections():
    if sec.name in (".dynsym", ".symtab"):
        for sym in sec.iter_symbols():
            if sym["st_info"]["type"] == "STT_FUNC" and sym["st_value"]:
                names[sym["st_value"] & ~1] = sym.name

# Android mini-debug data often retains the local driver entry points.
# Bound decompression and use symbols as labels only, never as executable input.
debug_section = elf.get_section_by_name(".gnu_debugdata")
if debug_section:
    import io
    import lzma
    decoder = lzma.LZMADecompressor()
    debug_data = decoder.decompress(debug_section.data(), max_length=16 * 1024 * 1024)
    if not decoder.eof:
        raise ValueError("mini-debug data exceeds 16 MiB")
    debug_elf = ELFFile(io.BytesIO(debug_data))
    debug_symbols = debug_elf.get_section_by_name(".symtab")
    if debug_symbols:
        for sym in debug_symbols.iter_symbols():
            if sym["st_info"]["type"] == "STT_FUNC" and sym["st_value"]:
                names[sym["st_value"] & ~1] = sym.name

text = elf.get_section_by_name(".text")
cs = Cs(CS_ARCH_ARM, CS_MODE_THUMB)
cs.detail = True
cs.skipdata = True

funcs = []      # [start, strings, events]  event: (addr, kind, value)
cur, regs = None, {}


def isint(v):
    return isinstance(v, int)


starts = set()
for ins in cs.disasm(text.data(), text["sh_addr"]):
    if ins.mnemonic == "bl" and ins.op_str.startswith("#"):
        starts.add(int(ins.op_str[1:], 16))
for ins in cs.disasm(text.data(), text["sh_addr"]):
    mn = ins.mnemonic
    if ins.address in starts and not mn.startswith("push"):
        cur, regs = [ins.address, [], []], {}
        funcs.append(cur)
    ops = ins.operands if ins.id else []
    if mn.startswith("push") and "lr" in ins.op_str:
        cur, regs = [ins.address, [], []], {}
        funcs.append(cur)
    if cur is None or not ops:
        continue
    d = ops[0].reg if ops[0].type == ARM_OP_REG else None
    try:
        if mn.startswith("ldr") and len(ops) == 2 and ops[1].type == ARM_OP_MEM and ops[1].mem.base == ARM_REG_PC:
            regs[d] = u32(((ins.address + 4) & ~3) + ops[1].mem.disp)
        elif mn.startswith(("ldr", "str")) and ops[-1].type == ARM_OP_MEM \
                and isinstance(regs.get(ops[-1].mem.base), tuple):
            a = regs[ops[-1].mem.base][1] + ops[-1].mem.disp
            kind = "W" if mn.startswith("str") else "R"
            val = regs.get(d) if kind == "W" else None
            cur[2].append((ins.address, kind, a, val))
            if kind == "R":
                regs.pop(d, None)
        elif mn.startswith("add") and len(ops) == 2 and ops[1].type == ARM_OP_REG \
                and ops[1].reg == ARM_REG_PC and isint(regs.get(d)):
            regs[d] = (regs[d] + ins.address + 4) & 0xffffffff
            s = cstr(regs[d])
            if s:
                cur[1].append(s)
        elif mn.startswith("movt"):
            v = regs.get(d)
            regs[d] = ((v & 0xffff) | (ops[1].imm << 16)) if isint(v) else None
        elif mn.startswith("mov") and len(ops) == 2 and ops[1].type == ARM_OP_IMM:
            regs[d] = ops[1].imm & 0xffffffff
        elif mn.startswith("mov") and len(ops) == 2 and ops[1].type == ARM_OP_REG:
            regs[d] = regs.get(ops[1].reg)
        elif mn.startswith(("add", "sub")) and len(ops) == 3 and ops[2].type == ARM_OP_IMM \
                and ops[1].type == ARM_OP_REG and isint(regs.get(ops[1].reg)):
            sign = 1 if mn.startswith("add") else -1
            regs[d] = (regs[ops[1].reg] + sign * ops[2].imm) & 0xffffffff
        elif mn in ("bl", "blx") and ops[0].type == ARM_OP_IMM:
            tgt = ops[0].imm
            name = plt.get(tgt) or names.get(tgt & ~1) or "sub_%x" % tgt
            a = [regs.get(r) for r in ARGS]
            for r in ARGS:
                regs.pop(r, None)
            if name == "dp_reg_p2v" and isint(a[0]):
                regs[ARM_REG_R0] = ("P", a[0])
            else:
                cur[2].append((ins.address, "C", name, a))
        elif d is not None and not mn.startswith(("cmp", "cmn", "tst", "teq", "str", "cb", "b", "it", "push", "pop", "ldm", "stm")):
            regs.pop(d, None)
    except Exception:
        pass


def fmt(v):
    return "0x%x" % v if isint(v) else "?"


for start, strs, evs in funcs:
    if filt and not any(filt.search(s) for s in strs):
        continue
    if ONLY and not (int(ONLY.split("-")[0], 16) <= start < int(ONLY.split("-")[1], 16)):
        continue
    print("\n### func 0x%x %s" % (start, names.get(start, "")))
    for s in dict.fromkeys(strs):
        print("   str: %r" % s[:120])
    for e in evs:
        if e[1] in "WR":
            print("   0x%x %s 0x%08x%s" % (e[0], e[1], e[2], (" = " + fmt(e[3])) if e[1] == "W" and isint(e[3]) else ""))
        elif e[2].startswith("_dp_reg") or CALLS:
            print("   0x%x call %s(%s)" % (e[0], e[2], ", ".join(fmt(x) for x in e[3])))
