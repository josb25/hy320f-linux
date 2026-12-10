#!/usr/bin/env python3
"""Offline decision trace of the stock receiver task; no physical I/O.

Hardware queries, transition bodies, audio/metadata helpers and firmware/
protection tasks are substituted. This validates decisions only, not those
helpers or any complete hardware state machine.
"""
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import struct

from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE
from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("rx_init_trace", ROOT / "tools/hdmi/trace-rx-init.py")
loader = importlib.util.module_from_spec(spec)
spec.loader.exec_module(loader)

STACK, OBJECT, CALLBACK, RETURN = 0x20000000, 0x20001000, 0x0ffe0000, 0x0fff0000
TASK, TASK_END = 0xa068, 0xa276
ENTRIES = {0x9c8c: 1, 0x9d6c: 2, 0x9e24: 3, 0x9ecc: 4, 0x9f88: 5}
SIMPLE = {0xead8: "scdc_reset", 0x9ae2: "reset_audio", 0xdb08: "reset_audio",
          0xa290: "process_irq", 0xa980: "monitor_audio", 0xa994: "monitor_metadata"}
# These are explicitly omitted, not represented as mainline implementations.
AUXILIARY = {0xc3e8, 0xcc90, 0x10eb4}
QUERIES = {0xed4c: "present", 0xed90: "signal", 0xedcc: "cdr", 0xa8a0: "stable"}
STOCK_SHA256 = "c4ba717c62aef0be59e9130365b5bcd40112c43b423eaf042dccd1f8103f7e39"


def image(path):
    result = loader.load_library(path)
    if hashlib.sha256(result[0]).hexdigest() != STOCK_SHA256:
        raise ValueError("unsupported stock library; fixed helper addresses require the recorded binary")
    return result


def trace(path, state, selected, present, signal, cdr, stable, tick=9):
    _, elf, symbols, plt = image(path)
    if symbols.get("_ZN10HdmirxPort16StateMachineTaskEv", 0) & ~1 != TASK:
        raise ValueError("unexpected task symbol: " + str([name for name, value in symbols.items() if value & ~1 == TASK]))
    uc = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    loads = [s for s in elf.iter_segments() if s["p_type"] == "PT_LOAD"]
    top = max(s["p_vaddr"] + s["p_memsz"] for s in loads)
    if top > 0x1000000:
        raise ValueError("library mapping exceeds bound")
    uc.mem_map(0, (top + 4095) & ~4095)
    for segment in loads:
        uc.mem_write(segment["p_vaddr"], segment.data())
    uc.mem_map(STACK, 0x10000)
    uc.mem_map(CALLBACK, 0x20000)
    def put(offset, value):
        uc.mem_write(OBJECT + offset, struct.pack("<I", value))
    put(0, 2)
    put(4, int(selected))
    put(8, state)
    put(0xc, tick)
    put(0x20, 0)
    put(0x28, 2)
    put(0x2c, 60000)
    put(0x44, 1920)
    put(0x48, 1080)
    put(0xe4, CALLBACK | 1)
    uc.reg_write(UC_ARM_REG_SP, STACK + 0xfff0)
    uc.reg_write(UC_ARM_REG_LR, RETURN | 1)
    uc.reg_write(UC_ARM_REG_R0, OBJECT)
    values = {"present": present, "signal": signal, "cdr": cdr, "stable": stable}
    events, queries = [], []
    def finish(value=0):
        uc.reg_write(UC_ARM_REG_R0, value)
        uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
    def hook(mu, address, size, user):
        if address in QUERIES:
            name = QUERIES[address]
            queries.append(name)
            finish(int(values[name]))
        elif address in ENTRIES:
            target = ENTRIES[address]
            events.append("enter_" + str(target))
            put(8, target)
            finish()
        elif address in SIMPLE:
            events.append(SIMPLE[address])
            finish()
        elif address in AUXILIARY:
            finish()
        elif address == 0x10a48:
            queries.append("irq")
            finish()
        elif address == CALLBACK:
            if bytes(mu.mem_read(OBJECT + 0x28, 4)) != bytes(4):
                raise ValueError("unexpected non-loss callback in task trace")
            events.append("notify_loss")
            finish()
        elif address in plt:
            name = plt[address]
            if name not in ("__strrchr_chk", "dp_log_info", "dp_log_debug"):
                raise ValueError("unexpected import: " + name)
            finish()
        elif not TASK <= address < TASK_END:
            raise ValueError(f"unexpected execution outside task: {address:#x}")
    uc.hook_add(UC_HOOK_CODE, hook)
    # No receiver mappings, helper library, device files or network transport.
    uc.emu_start(TASK | 1, RETURN, timeout=1000000, count=20000)
    if uc.reg_read(UC_ARM_REG_PC) & ~1 != RETURN:
        raise ValueError("task trace exceeded execution bound")
    return {"events": events, "queries": queries,
            "state": struct.unpack("<I", uc.mem_read(OBJECT + 8, 4))[0],
            "tick": struct.unpack("<I", uc.mem_read(OBJECT + 0xc, 4))[0]}


def trace_stability(path, elapsed_ms, status, changed, baseline_ms=0):
    """Run the native 300 ms decision with substituted metadata and clock."""
    _, elf, symbols, plt = image(path)
    if symbols.get("_ZN10HdmirxPort15_IsSignalStableEv", 0) & ~1 != 0xa8a0:
        raise ValueError("unexpected stability symbol")
    uc = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    loads = [s for s in elf.iter_segments() if s["p_type"] == "PT_LOAD"]
    top = max(s["p_vaddr"] + s["p_memsz"] for s in loads)
    if top > 0x1000000:
        raise ValueError("library mapping exceeds bound")
    uc.mem_map(0, (top + 4095) & ~4095)
    for segment in loads:
        uc.mem_write(segment["p_vaddr"], segment.data())
    uc.mem_map(STACK, 0x10000)
    uc.mem_map(RETURN, 0x1000)
    uc.mem_write(OBJECT + 0x28, struct.pack("<I", status))
    uc.mem_write(OBJECT + 0xc4, struct.pack("<I", baseline_ms))
    uc.reg_write(UC_ARM_REG_SP, STACK + 0xfff0)
    uc.reg_write(UC_ARM_REG_LR, RETURN | 1)
    uc.reg_write(UC_ARM_REG_R0, OBJECT)
    now_ms = (baseline_ms + elapsed_ms) & 0xffffffff
    def finish(value=0):
        uc.reg_write(UC_ARM_REG_R0, value)
        uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
    def hook(mu, address, size, user):
        if address == 0xac20:  # _UpdateSignalInfo: supplied metadata unchanged
            finish()
        elif address == 0xb00c:  # _IsSignalChanged: supplied comparison result
            finish(int(changed))
        elif address in plt or address == 0x11bfc:
            name = "__aeabi_memcpy8" if address == 0x11bfc else plt[address]
            r0, r1, r2 = [mu.reg_read(r) for r in (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2)]
            if name == "__aeabi_memcpy8":
                if r2 != 0xa0 or not all(STACK <= p <= STACK + 0x10000 - r2 for p in (r0, r1)):
                    raise ValueError("unexpected signal-info copy")
                mu.mem_write(r0, bytes(mu.mem_read(r1, r2)))
            elif name == "clock_gettime":
                if r0 != 1 or not STACK <= r1 < STACK + 0xfff8:
                    raise ValueError("unexpected clock request")
                seconds, milliseconds = divmod(now_ms, 1000)
                mu.mem_write(r1, struct.pack("<II", seconds, milliseconds * 1000000))
            else:
                raise ValueError("unexpected stability import: " + name)
            finish()
        elif not 0xa8a0 <= address < 0xa976:
            raise ValueError(f"unexpected stability execution: {address:#x}")
    uc.hook_add(UC_HOOK_CODE, hook)
    uc.emu_start(0xa8a1, RETURN, timeout=1000000, count=20000)
    if uc.reg_read(UC_ARM_REG_PC) & ~1 != RETURN:
        raise ValueError("stability trace exceeded execution bound")
    return uc.reg_read(UC_ARM_REG_R0)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("library", type=Path)
    parser.add_argument("--state", type=int, choices=range(6), required=True)
    parser.add_argument("--inputs", type=int, nargs=5, choices=[0, 1], default=[1, 1, 1, 1, 1],
                        metavar=("SELECTED", "PRESENT", "SIGNAL", "CDR", "STABLE"))
    args = parser.parse_args()
    print(json.dumps(trace(args.library, args.state, *args.inputs), indent=2))


if __name__ == "__main__":
    main()
