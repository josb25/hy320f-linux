#!/usr/bin/env python3
"""Compare unconnected C setup fragments with saved ARM code; offline only.

Requires the private saved lib_dp_hdmirx.so and sibling lib_dp_reg.so, plus
Unicorn/pyelftools. No ADB, device nodes, sockets or physical MMIO are used.
The ordinary host checks do not require these proprietary libraries.
"""
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
BANKS = {"phy": 0, "link": 1, "apll": 2}
BASES = [0x06800000, 0x06840000, 0x06880000]


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def compare(executable, arguments, operations, writes, memory):
    output = subprocess.check_output([str(executable)] + arguments, text=True)
    c_ops, c_writes, c_memory = [], [], {}
    for line in output.splitlines():
        fields = line.split()
        if fields[0] == "O" and len(fields) == 5:
            c_ops.append(tuple(int(v, 16) for v in fields[1:]))
        elif fields[0] == "W" and len(fields) == 4:
            bank, offset, value = [int(v, 16) for v in fields[1:]]
            c_writes.append((BASES[bank] + offset, value))
        elif fields[0] == "B" and len(fields) == 4:
            bank, offset, value = [int(v, 16) for v in fields[1:]]
            c_memory[f"{BASES[bank] + offset:08x}"] = value
        else:
            raise ValueError("unexpected C trace line: " + line)
    for name, actual, expected in [("operations", c_ops, operations),
                                   ("intermediate writes", c_writes, writes),
                                   ("final bytes", c_memory, memory)]:
        if actual != expected:
            raise ValueError(f"{name} mismatch: {arguments}: C={actual}, native={expected}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("library", type=Path)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    spec = importlib.util.spec_from_file_location("rx_trace", ROOT / "tools/hdmi/trace-rx-init.py")
    native = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(native)
    source = ROOT / "tools/hdmi/test-rx-setup.c"
    include = ROOT / "kernel/drivers/media/platform/sunxi/hdmirx"
    cases = []
    with tempfile.TemporaryDirectory(prefix="h726-rx-native-") as tmp:
        executable = Path(tmp) / "setup"
        subprocess.run(["gcc", "-O2", "-Wall", "-Wextra", "-Werror",
                        "-I" + str(include), str(source), "-o", str(executable)], check=True)
        for mode in range(4):
            for average in [0, 1, 50, 63]:
                for seed in [0, 0x55, 0xaa, 0xff]:
                    memory, operations, writes = {}, [], []
                    for function, arguments in [("mac", []), ("phy", []), ("phase", [mode, average])]:
                        result = native.trace(args.library, function, arguments, seed, memory)
                        if result["reads"] or not result["native_register_helpers"]:
                            raise ValueError("unexpected standalone read or substituted register helper")
                        memory = result["final_bytes"]
                        operations += [(BANKS[o["bank"]], o["offset"], o["mask"], o["value"])
                                       for o in result["operations"]]
                        writes += [tuple(w) for w in result["native_writes"]]
                    compare(executable, [str(mode), str(average), str(seed)], operations, writes, memory)
                    cases.append({"mode": mode, "average": average, "seed": seed,
                                  "operations": len(operations), "native_byte_writes": len(writes),
                                  "touched_bytes": len(memory)})
        # Coefficient profiles exercise all 10 bits and both auto-EQ paths.
        profiles = [[0, 0, 0, 0], [1023, 1023, 1023, 1023],
                    [0, 876, 36, 42], [0, 762, 22, 46],
                    [0x100, 0x200, 0x300, 0xff], [0x155, 0x2aa, 1, 0x3fe]]
        for coefficients in profiles:
            for auto_eq in [0, 1]:
                for seed in [0, 0x55, 0xaa, 0xff]:
                    result = native.trace(args.library, "eq", [auto_eq], seed,
                                          eq_coefficients=coefficients)
                    operations = [(BANKS[o["bank"]], o["offset"], o["mask"], o["value"])
                                  for o in result["operations"]]
                    writes = [tuple(w) for w in result["native_writes"]]
                    arguments = ["eq", str(auto_eq), str(seed)] + [str(c) for c in coefficients]
                    compare(executable, arguments, operations, writes, result["final_bytes"])
                    cases.append({"coefficients": coefficients, "auto_eq": auto_eq, "seed": seed,
                                  "operations": len(operations), "native_byte_writes": len(writes),
                                  "touched_bytes": len(result["final_bytes"])})
    files = [args.library, args.library.with_name("lib_dp_reg.so"), source,
             include / "h726-rx-setup.h", include / "h726-rx-setup-data.h",
             ROOT / "tools/hdmi/trace-rx-init.py", Path(__file__)]
    report = {"offline_only": True, "applied_to_hardware": False,
              "result": "PASS", "case_count": len(cases), "cases": cases,
              "sha256": {p.name: digest(p) for p in files},
              "limits": ["simulated register RAM; no real clock/reset/PLL behavior",
                         "does not implement runtime EQ calibration, signal state machine, IRQs or video routing",
                         "not hardware bring-up or latency validation"]}
    args.out.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(f"PASS: {len(cases)} native/C comparisons of operation order, intermediate writes and final bytes; offline only")


if __name__ == "__main__":
    main()
