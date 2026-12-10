#!/usr/bin/env python3
"""Run the vendor KSC module's ksc_reg_update_all under Unicorn; offline only.

ksc_reg_update_all(regs, ctx) turns the driver's keystone state (the
0x154-byte struct libksc sends with SET, followed by the driver's own
buffer fields) into the register file at 0x05900000. It calls only
ksc_reg_other_setting, ksc_reg_pq_setting and a udelay, so the module's
.text can run on its own: the register file is plain memory that starts
from given values (a live dump) and every store is logged.

Needs the private saved sunxi_ksc.ko (not tracked), Unicorn and
pyelftools. Nothing here touches a device.

    ksc-ko-regs.py KO CTX REGS [--reads]

CTX is the driver state (at least 0x1a4 bytes, shorter is zero-padded),
REGS a text dump "OFF VALUE" per line (hex), as read from the device.
Prints every register whose value changed and, with --reads, the context
offsets the function read.
"""
import argparse
import struct
import sys
from pathlib import Path

from elftools.elf.elffile import ELFFile
from elftools.elf.relocation import RelocationSection
from unicorn import (UC_ARCH_ARM, UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE,
                     UC_MODE_ARM, Uc)
from unicorn.arm_const import (UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_R0,
                               UC_ARM_REG_R1, UC_ARM_REG_SP)

TEXT, STUB, DATA, STACK, REGS, CTX, RET = (0x00100000, 0x00200000, 0x00300000,
                                           0x20000000, 0x30000000, 0x31000000,
                                           0x0fff0000)
REG_SIZE = 0x200
CTX_SIZE = 0x400
# Stubs stay within a branch's reach of TEXT.
# __gnu_mcount_nc: the caller pushed lr; pop it and return.
MCOUNT = bytes.fromhex("0ec0a0e1" "04e09de4" "1cff2fe1")
BX_LR = bytes.fromhex("1eff2fe1")


def _imm16(insn, value):
    return (insn & 0xFFF0F000) | ((value >> 12) & 0xF) << 16 | (value & 0xFFF)


class Module:
    """The module's executable code, linked at TEXT, with stubbed imports."""

    def __init__(self, path):
        elf = ELFFile(open(path, "rb"))
        mu = self.mu = Uc(UC_ARCH_ARM, UC_MODE_ARM)
        for base, size in ((TEXT, 0x100000), (STUB, 0x10000), (DATA, 0x10000),
                           (STACK, 0x10000), (REGS, 0x1000), (CTX, 0x1000), (RET, 0x1000)):
            mu.mem_map(base, size)
        mu.mem_write(RET, b"\xfe\xff\xff\xea")  # b .
        text_index = next(i for i, s in enumerate(elf.iter_sections()) if s.name == ".text")
        text = elf.get_section(text_index)
        mu.mem_write(TEXT, text.data())
        self.functions = {}
        symtab = elf.get_section_by_name(".symtab")
        for sym in symtab.iter_symbols():
            if sym["st_shndx"] == text_index and sym["st_info"]["type"] == "STT_FUNC":
                self.functions[sym.name] = TEXT + sym["st_value"]
        imports = {}
        for section in elf.iter_sections():
            if not isinstance(section, RelocationSection) or section["sh_info"] != text_index:
                continue
            for rel in section.iter_relocations():
                sym = symtab.get_symbol(rel["r_info_sym"])
                where = TEXT + rel["r_offset"]
                kind = rel["r_info_type"]
                if sym["st_shndx"] == text_index:
                    target = TEXT + sym["st_value"]
                elif sym["st_shndx"] == "SHN_UNDEF" or sym["st_info"]["type"] == "STT_SECTION":
                    name = sym.name or f"section{sym['st_shndx']}"
                    if name not in imports:
                        if name == "__gnu_mcount_nc":
                            imports[name] = STUB + 0x10 * len(imports)
                            mu.mem_write(imports[name], MCOUNT)
                        elif name == "arm_delay_ops":
                            # struct arm_delay_ops: four function pointers.
                            delay = STUB + 0x10 * len(imports)
                            mu.mem_write(delay, BX_LR)
                            imports[name] = DATA + 0x100 * len(imports)
                            mu.mem_write(imports[name], struct.pack("<4I", *[delay] * 4))
                        else:
                            imports[name] = DATA + 0x100 * len(imports)
                    target = imports[name]
                else:
                    target = DATA + 0x8000 + sym["st_value"]
                insn = struct.unpack("<I", mu.mem_read(where, 4))[0]
                if kind == 2:  # ABS32
                    value = (insn + target) & 0xFFFFFFFF
                elif kind in (28, 29):  # CALL, JUMP24
                    addend = ((insn & 0xFFFFFF) ^ 0x800000) - 0x800000
                    offset = (target + addend * 4 - where) >> 2
                    value = (insn & 0xFF000000) | (offset & 0xFFFFFF)
                elif kind == 43:  # MOVW_ABS_NC
                    value = _imm16(insn, target & 0xFFFF)
                elif kind == 44:  # MOVT_ABS
                    value = _imm16(insn, target >> 16)
                else:
                    continue
                mu.mem_write(where, struct.pack("<I", value))
        self.writes = []
        self.reads = set()
        mu.hook_add(UC_HOOK_MEM_WRITE, self._write, begin=REGS, end=REGS + REG_SIZE)
        mu.hook_add(UC_HOOK_MEM_READ, self._read, begin=CTX, end=CTX + CTX_SIZE)

    def _write(self, uc, access, addr, size, value, _):
        self.writes.append((addr - REGS, size, value & 0xFFFFFFFF))

    def _read(self, uc, access, addr, size, value, _):
        self.reads.add((addr - CTX, size))

    def update_all(self, ctx, regs):
        """ksc_reg_update_all on a register file regs (offset -> value) and
        a context ctx (bytes); returns the register file afterwards."""
        mu = self.mu
        image = bytearray(REG_SIZE)
        for offset, value in regs.items():
            image[offset:offset + 4] = struct.pack("<I", value)
        mu.mem_write(REGS, bytes(image))
        mu.mem_write(CTX, bytes(ctx).ljust(CTX_SIZE, b"\0")[:CTX_SIZE])
        self.writes.clear()
        self.reads.clear()
        mu.reg_write(UC_ARM_REG_R0, REGS)
        mu.reg_write(UC_ARM_REG_R1, CTX)
        mu.reg_write(UC_ARM_REG_SP, STACK + 0xF000)
        mu.reg_write(UC_ARM_REG_LR, RET)
        mu.emu_start(self.functions["ksc_reg_update_all"], RET, count=1_000_000)
        if mu.reg_read(UC_ARM_REG_PC) != RET:
            raise RuntimeError("ksc_reg_update_all did not return")
        data = bytes(mu.mem_read(REGS, REG_SIZE))
        return {o: struct.unpack_from("<I", data, o)[0] for o in range(0, REG_SIZE, 4)}


def read_regs(path):
    regs = {}
    for line in Path(path).read_text().splitlines():
        parts = line.split()
        if len(parts) >= 2:
            regs[int(parts[0], 16)] = int(parts[1], 16)
    return regs


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("module", type=Path)
    parser.add_argument("ctx", type=Path)
    parser.add_argument("regs", type=Path)
    parser.add_argument("--reads", action="store_true")
    args = parser.parse_args()
    module = Module(args.module)
    before = read_regs(args.regs)
    after = module.update_all(args.ctx.read_bytes(), before)
    for offset in sorted(after):
        old = before.get(offset, 0)
        if after[offset] != old:
            print(f"{offset:03x} {old:08x} -> {after[offset]:08x}")
    if args.reads:
        print("ctx reads:", " ".join(f"{o:#x}/{s}" for o, s in sorted(module.reads)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
