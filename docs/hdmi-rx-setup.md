# H726 receiver setup fragments — 2026-11-12

MAC, PHY, phase selection and equalizer setup are implemented as portable C
fragments in `kernel/drivers/media/platform/sunxi/hdmirx/h726-rx-setup.h`.
They are **not connected to a driver or hardware MMIO callbacks**. No new
boot image contains an active receiver initialization path.

The operator deferred the #104 MCU test with “Keep preparing without
flashing.” No flashing, reboot, MCU transmission, HPD/EDID change or live
register operation was performed during this preparation.

## Evidence and implementation

The saved stock `lib_dp_hdmirx.so` contains compressed local symbols:

| Function | Address | Prepared operations |
|---|---|---|
| `hdmirx_drv_mac_init` | `0xe128` | 9 byte updates |
| `hdmirx_drv_phy_init` | `0xe1e0` | 20 byte updates, including shared audio PLL |
| `hdmirx_drv_phy_set_phase` | `0xe318` | 2 updates; mode 0–3, averaging constant 0–63 |
| `hdmirx_drv_eq_init` | `0xe350` | 36 updates without auto EQ, 39 with it; four 10-bit coefficients |

The MAC/PHY arrays are generated from numeric offline fixtures. The EQ
fragment preserves coefficient selection, low-byte/high-two-bit writes and
the original latch pulses. It accepts explicit coefficients; it does not
select a board AB/C profile or implement runtime calibration. The saved INI
contains AB values `[0, 876, 36, 42]` and C values `[0, 762, 22, 46]`; their
selection in the complete receiver lifecycle still needs verification.

PHY init reaches a separate audio PLL bank at `0x06880000`. Its stock helper
writes `0x50000003` to offset 4 as **four byte stores to offsets 7, 6, 5, 4**.
Replacing these with an assumed 32-bit access would change the sequence.
APLL ownership is required even for the fragment called “PHY init.”

The callback interface checks the whole operation list before its first
callback: bank bounds, caller-declared ownership of every touched bank,
nonzero masks and masked values. MAC/PHY/phase uses 31 operations and
requires PHY, LINK and APLL; EQ alone needs PHY. Invalid parameters fail
before any callback. A callback error stops further operations; previous
writes are not rolled back. These declarations do not establish real
clock/reset ownership or exclusivity; a future hardware driver must do so.

## Independent offline comparison

`trace-rx-init.py` runs the selected original ARM functions in Unicorn with
simulated register RAM. The original `lib_dp_reg.so` byte-register helper
machine code also executes: byte masking is not reimplemented as the native
reference. Only address translation to simulated RAM and logging/string
imports are substituted. Unknown imports, non-byte register accesses and
direct accesses bypassing the register helper are rejected. Execution is
bounded. Vendor constructors, threads and real device interfaces never run.

`check-rx-native.py` compiles the C fragment with fake register callbacks and
compares three independent outputs: semantic operation order, every actual
intermediate byte written, and final touched bytes.

- 64 MAC/PHY/phase cases: four phase modes, constants 0/1/50/63 and initial
  bytes 0x00/0x55/0xaa/0xff.
- 48 EQ cases: six coefficient profiles including both saved INI sets,
  boundary/bit patterns, both auto-EQ settings and the same initial bytes.
- All 112 comparisons pass. Sanitized host checks also cover ownership,
  bounds, invalid masks/values, parameter limits and stopping on errors.
- An ARM64 kernel `W=1` object compile passes. Both fragment headers pass
  checkpatch with zero errors/warnings. Existing HDMI/RPM host checks pass.

The comparison caught and removed an extra coefficient-selector write from
the first C draft. The final implementation matches the stock sequence;
final register values alone would not have detected that difference.

Logs and hashes: `docs/logs/2026-11-12-hdmi-rx-setup/`. Proprietary libraries
and disassembly remain in ignored private working files. The tracked
fixtures contain numeric operation traces and binary hashes only.

```bash
bash tools/hdmi/check-host.sh
# Additional independent check requires the private saved libraries:
python3 tools/hdmi/check-rx-native.py \
  work/android-vendor/lib/lib_dp_hdmirx.so \
  --out work/hdmi/rx-setup-conformance.json
python3 tools/hdmi/gen-rx-setup.py --check
```

## Remaining before receiver activation

These are constructor fragments, not a complete initialization sequence.
The stock constructor first calls `hdmirx_drv_mv_init` at `0x10cbc`, which
also accesses PHY/LINK offsets above `0x1000`. Its wider purpose and ordering
must be established before including it. The setup fragments do not model
hardware register side effects, clock/reset sequencing, PLL lock, settling
times, shared audio ownership or restoration after failure.

The port decision policy is now prepared separately, including split IRQ and
stability decisions; see [receiver decisions and clock audit](hdmi-rx-state.md).
Its state-entry operations and hardware dispatcher remain unfinished.
The remaining work includes the receiver power/port execution path, HPD/DDC
and firmware coordination, source-loss/debounce handling, interrupts, colour
metadata, runtime EQ behavior, and Linux-owned capture or verified native
VINCAP-to-SVP routing. The MCU test remains deferred. Neither working mainline
HDMI input nor a physical latency or panel-refresh result is claimed here.
