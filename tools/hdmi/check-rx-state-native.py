#!/usr/bin/env python3
"""Independent native/C comparison of unconnected receiver decisions only."""
import argparse
import hashlib
import importlib.util
import itertools
import json
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
EVENT = {"enter_1": 1, "enter_2": 2, "enter_3": 3, "enter_4": 4, "enter_5": 5,
         "reset_audio": 6, "process_irq": 7, "monitor_audio": 8,
         "monitor_metadata": 9, "notify_loss": 10, "scdc_reset": 11}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("library", type=Path)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    spec = importlib.util.spec_from_file_location("rx_state_trace", ROOT / "tools/hdmi/trace-rx-state.py")
    native = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(native)
    source = ROOT / "tools/hdmi/test-rx-state.c"
    header = ROOT / "kernel/drivers/media/platform/sunxi/hdmirx/h726-rx-state.h"
    state_cases, stability_cases = [], []
    with tempfile.TemporaryDirectory(prefix="h726-rx-state-") as tmp:
        executable = Path(tmp) / "state"
        subprocess.run(["gcc", "-O2", "-Wall", "-Wextra", "-Werror", "-I" + str(header.parent),
                        str(source), "-o", str(executable)], check=True)
        for state in range(6):
            for bits in itertools.product(range(2), repeat=5):
                result = native.trace(args.library, state, *bits)
                command = [str(executable)] + [str(v) for v in (state, *bits)]
                actual = [int(v) for v in subprocess.check_output(command, text=True).split()]
                expected = [result["state"]] + [EVENT[e] for e in result["events"]]
                if actual != expected:
                    raise ValueError(f"state={state} inputs={bits}: C={actual}, native={expected}")
                state_cases.append({"state": state, "inputs": list(bits), "decision": actual})
        for elapsed, status, changed, baseline in itertools.product(
                [0, 1, 299, 300, 301, 1000, 0x7fffffff, 0x80000000, 0xffffffff],
                [0, 1, 2, 3, 0xffffffff], [0, 1], [0, 0xfffffff0]):
            expected = native.trace_stability(args.library, elapsed, status, changed, baseline)
            actual = int(subprocess.check_output([str(executable), "stable", str(elapsed), str(status), str(changed)], text=True))
            if actual != expected:
                raise ValueError(f"stability {elapsed=} {status=} {changed=} {baseline=}: C={actual}, native={expected}")
            stability_cases.append({"elapsed_ms": elapsed, "status": status, "changed": changed,
                                    "baseline_ms": baseline, "stable": actual})
        # The planner is evaluated per sample; it intentionally has no native
        # polling counter. Confirm the task really omits sampling before tick 10.
        for tick in range(9):
            result = native.trace(args.library, 5, 1, 1, 1, 1, 1, tick=tick)
            if result["events"] or result["queries"] or result["tick"] != tick + 1:
                raise ValueError("unexpected native polling cadence")
    files = [args.library, header, source, ROOT / "tools/hdmi/trace-rx-state.py", Path(__file__)]
    report = {"offline_only": True, "applied_to_hardware": False, "result": "PASS",
              "state_cases": len(state_cases), "stability_cases": len(stability_cases),
              "poll_cadence_cases": 9, "decisions": state_cases, "stability": stability_cases,
              "sha256": {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in files},
              "limits": ["state-entry bodies, queries, IRQ/audio/metadata helpers substituted",
                         "clock and signal-info changes supplied, not recovered hardware behavior",
                         "firmware/protection tasks omitted; no implementation or validation claimed",
                         "no scheduler, MMIO or complete receiver activation"]}
    args.out.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(f"PASS: {len(state_cases)} state decisions, {len(stability_cases)} native stability comparisons, 9 polling checks; offline only")


if __name__ == "__main__":
    main()
