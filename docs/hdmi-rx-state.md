# H726 receiver decisions and clock audit — 2026-11-12

The receiver's port/signal decision policy is implemented in
`kernel/drivers/media/platform/sunxi/hdmirx/h726-rx-state.h`. It is disconnected
from the hardware drivers. The #104 MCU test remains deferred; no flash,
reboot, MCU command, HPD/EDID change or live register access was performed.

## Signal transitions

The saved stock function `HdmirxPort::StateMachineTask` at `0xa068` provides
the reference. State-entry helpers are Sleep `0x9c8c`, Idle `0x9d6c`, Active
`0x9e24`, Running `0x9ecc`, Stable `0x9f88`. Their names do not establish that
all underlying hardware operations are safe to copy.

| Current state | Decision for a selected port |
|---|---|
| Initial (0) | Enter Sleep. |
| Sleep (1) | Enter Idle when source presence is detected. |
| Idle (2) | Loss of presence → Sleep; valid signal → Active. |
| Active (3) | Loss of presence → Sleep; invalid signal → Idle; CDR lock → Running. |
| Running (4) | Presence/signal/CDR loss selects recovery; otherwise process IRQs, then test stability and enter Stable when qualified. |
| Stable (5) | Presence/signal/CDR loss selects recovery; otherwise process IRQs and check stability. Instability → Running; still stable → audio/metadata monitoring. |

An unselected port produces no actions. Recovery preserves the stock
decision order, including SCDC reset on absence, audio-reset requests and
loss notification on signal loss from Running/Stable. These are returned
action descriptions; no action executor or register callback exists here.
The planned state must not be committed merely because planning succeeded.

`h726_rx_plan_link()` returns link/recovery actions. A healthy Running/Stable
port ends with PROCESS_IRQ followed by CHECK_STABILITY, retaining its current
state. IRQ processing may change metadata, so a future dispatcher must obtain
a fresh stability result and then call `h726_rx_plan_after_irq()`. The separate
`h726_rx_model_state()` composes these stages only for offline comparison with
supplied inputs; it is not a hardware dispatch API.

The caller must also qualify supported input timings/colour, own the hardware,
serialize source changes, and handle action errors before committing state.
The model does not add support for deep colour, interlace or protected input.

## Acquisition timing

The stock task samples source/link state every tenth selected-port invocation.
The saved board INI specifies a 10 ms task period, implying nominal 100 ms
sampling; this is not a measured scheduling guarantee. The new policy has no
scheduler and does not impose that polling cadence on a future driver.

`HdmirxPort::_IsSignalStable` at `0xa8a0` refreshes/computes signal metadata.
On change it saves the current monotonic millisecond time and returns false.
With unchanged metadata it requires status code at least 2 and a signed
32-bit elapsed time of at least 300 ms. `h726_rx_timing_stable()` expresses
the threshold with unsigned arithmetic, including the native signed-range
limit. The caller supplies elapsed time since the latest change.

This is a signal-acquisition/reacquisition delay. It does not show that every
displayed frame is buffered for 300 ms, nor establish steady-state input lag.
Real frame latency still depends on VINCAP/SVP routing and buffer retirement.

## Independent checks

`trace-rx-state.py` executes the saved task/stability ARM code in Unicorn.
It pins the vendor binary hash and permits only the expected code/imports.
There are no physical-register mappings. Hardware query results, signal-info
comparison and monotonic time are supplied. State-entry bodies, IRQ handling,
audio/metadata helpers and firmware/protection tasks are substituted or omitted.
This verifies decision logic, not those helpers or complete receiver behavior.

`check-rx-state-native.py` compares the independently compiled C model with:

- All 192 combinations of six states and five boolean inputs.
- 180 native stability cases covering 299/300/301 ms, status qualification,
  metadata changes, signed-range boundaries and millisecond wraparound.
- Nine pre-sampling task ticks to verify the observed polling cadence.

All pass. Sanitizer checks exercise plan bounds, invalid inputs and the split
IRQ/stability interface. The header compiles in an ARM64 kernel `W=1` object
and passes checkpatch without errors or warnings. Evidence and hashes are in
`docs/logs/2026-11-12-hdmi-state/`.

```bash
bash tools/hdmi/check-host.sh
# Requires the private saved library:
python3 tools/hdmi/check-rx-state-native.py \
  work/android-vendor/lib/lib_dp_hdmirx.so \
  --out work/hdmi/rx-state-conformance.json
```

## Capture clock discrepancy resolved offline

The saved board `clock_autogen.h` describes VINCAP at CCU offset `0xd74`
with a one-bit selector at bit 24 and two parents. The stock kernel disagrees:
its `vincap_dma_parents` at `0xc17ce128` contains **six** parent names, and
`vincap_dma_clk` at `0xc2615e98` describes a **three-bit** selector at bit 24.
Its gate is bit 31 and divider field is bits 0–4. No mux table remaps indices.

| Selector | Stock parent name |
|---|---|
| 0 | `pll-peri0-400m` |
| 1 | `pll-peri0-480m` |
| 2 | `pll-peri0-600m` |
| 3 | `pll-video0-4x` |
| 4 | `pll-video1-4x` |
| 5 | `pll-video2-4x` |

The saved HDMI clock summary places `vincap-dma` under `pll-peri0-400m` at
400 MHz. This agrees with the kernel table. Selectors 6/7 have no listed
parent and must not be treated as valid. TVCAP bus gate is CCU `0xd88` bit 0;
TVCAP DTL gate is `0xdb8` bit 30. They are shared by stock frontend/display
consumers, so ownership still matters.

The vendor structure offsets were checked against the saved native accessors:
`ccu_div_get_parent` at `0xc0d1dd5c` computes common at hw−0x2c and mux at
hw−0x44; `ccu_mux_helper_get_parent` at `0xc0d1f034` loads the selector shift
and width from that mux object. The clk-init record references the decoded
parent array and `ccu_div_ops`. Upstream
[divider](https://github.com/torvalds/linux/blob/v5.4/drivers/clk/sunxi-ng/ccu_div.h)
and [mux](https://github.com/torvalds/linux/blob/v5.4/drivers/clk/sunxi-ng/ccu_mux.h)
definitions provide context; their C structure offsets must not be assumed
for this modified vendor kernel.

`audit-stock-rx-clocks.py` reproduces the saved-data audit with a pinned kernel
hash and clk-init cross-check. Numeric results and source hashes are retained
in `clock-audit.json`. No CCU clock was added, enabled, reparented or retuned.
The header's VINCAP selector definition must not be copied into a future
mainline clock driver. This result does not validate all parent rates or
the clock/reset/power sequence needed for receiver activation.

Twelve control operations and the ordered IRQ sampler are now prepared separately;
see [receiver controls](hdmi-rx-controls.md). They remain disconnected from hardware.
The next implementation needs complete state-entry execution, shared clock/
reset/APLL ownership, firmware coordination, IRQ handling and capture/display
routing. The previously prepared MAC/PHY/phase/EQ fragments remain separate;
see [receiver setup](hdmi-rx-setup.md). Mainline HDMI input is still incomplete.
