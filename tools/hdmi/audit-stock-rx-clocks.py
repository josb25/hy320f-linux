#!/usr/bin/env python3
"""Audit saved H726 clock metadata; files only, no device/register access.

Offsets below are specific to the pinned ARM32 stock kernel. The native
ccu_div_get_parent accessor locates common at hw-0x2c and mux at hw-0x44;
the saved VINCAP object places hw at +0x60. Do not use upstream C struct
offsets for this vendor binary.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct

from elftools.elf.elffile import ELFFile

SHA = "4d8fcd7d67144a06cb1510b9fdf8dc702f3d820716d4861af45c7e88b3f564d9"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kernel", type=Path)
    parser.add_argument("--header", type=Path, required=True)
    parser.add_argument("--summary", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    if hashlib.sha256(args.kernel.read_bytes()).hexdigest() != SHA:
        parser.error("kernel hash differs; vendor-specific offsets must be reviewed")
    with args.kernel.open("rb") as stream:
        elf = ELFFile(stream)
        if elf.elfclass != 32 or not elf.little_endian:
            parser.error("need the saved ARM32 little-endian ELF")
        symbols = elf.get_section_by_name(".symtab")
        def address(name):
            matches = symbols.get_symbol_by_name(name)
            if not matches or len(matches) != 1:
                raise ValueError("missing/ambiguous clock symbol: " + name)
            return matches[0]["st_value"]
        loads = [s for s in elf.iter_segments() if s["p_type"] == "PT_LOAD"]
        def read(va, size):
            for segment in loads:
                if segment["p_vaddr"] <= va and va + size <= segment["p_vaddr"] + segment["p_filesz"]:
                    stream.seek(segment["p_offset"] + va - segment["p_vaddr"])
                    return stream.read(size)
            raise ValueError(f"unmapped saved address: {va:#x}")
        def u32(va):
            return struct.unpack("<I", read(va, 4))[0]
        def string(va):
            data = read(va, 100)
            if b"\0" not in data:
                raise ValueError("unbounded clock name")
            return data.split(b"\0", 1)[0].decode("ascii")
        obj = address("vincap_dma_clk")
        parents = address("vincap_dma_parents")
        names = [string(u32(parents + i * 4)) for i in range(6)]
        expected = ["pll-peri0-400m", "pll-peri0-480m", "pll-peri0-600m",
                    "pll-video0-4x", "pll-video1-4x", "pll-video2-4x"]
        if names != expected:
            raise ValueError("unexpected saved parent array")
        init = u32(obj + 0x68)
        if (string(u32(init)) != "vincap-dma" or u32(init + 4) != address("ccu_div_ops")
                or u32(init + 8) != parents):
            raise ValueError("VINCAP clk_init_data does not reference the decoded object")
        data = read(obj, 0x78)
        vincap = {"object": obj, "parent_array": parents, "init": init, "parents": names,
                  "gate_mask": u32(obj), "register": struct.unpack_from("<H", data, 0x38)[0],
                  "divider_shift": data[4], "divider_width": data[5],
                  "mux_shift": data[0x1c], "mux_width": data[0x1d],
                  "mux_table": u32(obj + 0x20)}
        if (vincap["gate_mask"], vincap["register"], vincap["divider_shift"], vincap["divider_width"],
            vincap["mux_shift"], vincap["mux_width"], vincap["mux_table"]) != (0x80000000, 0xd74, 0, 5, 24, 3, 0):
            raise ValueError("unexpected VINCAP clock fields")
        gates = {}
        for name, reg, mask in [("tvcap_bus_clk", 0xd88, 1), ("tvcap_dtl_clk", 0xdb8, 1 << 30)]:
            va = address(name)
            found_reg = struct.unpack("<H", read(va + 0xc, 2))[0]
            if found_reg != reg or u32(va) != mask:
                raise ValueError("unexpected gate fields: " + name)
            gates[name] = {"object": va, "register": reg, "gate_mask": mask}
    header = args.header.read_text(encoding="utf-8")
    match = re.search(r"#define VINCAP_DMA_CLK_REG_CLK_SRC_SEL_CLEAR_MASK 0b([0-9a-fA-F]+)", header)
    if not match:
        raise ValueError("saved header VINCAP mask not found")
    # This generated vendor header spells hex masks with a nonstandard 0b prefix.
    header_mask = int(match[1], 16)
    if header_mask != 0x01000000:
        raise ValueError("header conflict has changed; review it")
    lines = [line for line in args.summary.read_text(encoding="utf-8").splitlines()
             if re.match(r"\s*(vincap-dma|pll-peri0-400m|tvcap-bus|tvcap-dtl)\s", line)]
    if len(lines) != 4:
        raise ValueError("required saved clock-summary rows missing")
    report = {"offline_only": True, "applied_to_hardware": False,
              "vincap": vincap, "gates": gates, "summary_rows": lines,
              "header_conflict": {"source_mask": header_mask, "kernel_mask": 7 << 24,
                                  "header_parent_count": 2, "kernel_parent_count": 6},
              "accessors_checked": {"ccu_div_get_parent": "0xc0d1dd5c", "ccu_mux_helper_get_parent": "0xc0d1f034"},
              "sha256": {p.name: hashlib.sha256(p.read_bytes()).hexdigest()
                         for p in [args.kernel, args.header, args.summary, Path(__file__)]},
              "limits": ["saved metadata only; no fresh clock or reset observation",
                         "no CCU clock added, enabled, reparented or reprogrammed",
                         "six named parents do not validate all parent rates or power sequencing"]}
    args.out.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print("Verified saved VINCAP: six parents, mux 24:3, divider 0:5, gate31 at CCU+d74; header conflict confirmed")


if __name__ == "__main__":
    main()
