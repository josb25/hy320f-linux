# HDMI state-entry and capture-ring preparation — 2026-11-12

Mainline HDMI input is still unavailable. This work adds offline-verified
building blocks; it does not activate a receiver, change clocks/EDID/HPD,
allocate capture buffers or start DMA. The #104 MCU test remains user-deferred.

## State-entry plans

`h726-rx-entry.h` supplies pure entry plans for Sleep, Idle, Active, Running
and Stable. **3,600 native/C comparisons pass** across prior/destination
states, selected/callback/pending flags, colour formats and depth values.
Checks preserve helper order, state writes, pending-flag clearing and callback
order. Re-entering the same state does nothing.

The Sleep entry disables VRR, requests DDC/HDCP reset, disables IRQ/AEC and
conditionally powers down shared audio PLL/clears signal status. Idle requests
DDC/HDCP release, TMDS reset, AEC enable and a conditional audio power-domain
reset. Active enables IRQ. Running releases TMDS, toggles IDCLK and conditionally
clears a pending frequency-detection flag before requesting detection. Stable
commits its state **before** sync enable, output-channel selection and signal
notification; the other transitions commit state at the end.

These are explicit dependencies, not silently successful stubs. In particular
DDC/HDCP/shared APLL, audio reset and frequency-detection helpers still lack an
owned mainline implementation. A future executor must preflight the whole
plan before its first write, handle partial failures and serialize the IRQ
and metadata state. No executor is connected to these plans.

A realistic ARM64 module typecheck also exposed a collision between the
portable policy's old `current` parameter and Linux's `current` macro. The
state helpers now use a different parameter name and compile with `W=1`
and `-Werror` after including normal module headers.

## Actual framebuffer API and capture block

The previously found HAL API does retrieve memory-agent **3**:

```text
libvideo deviceHDMIGetIncapFrameBuffer (0x854c)
  → lib_dp_hal dp_hal_fb_cap_get_fb (0x94ec), agent argument 3
  → AppBase::OnEventGetFb (0x15604)
  → relocated MaMgr vtable slot 0xf0ec: GetFb(ma_id, ...) (0x4ab1)
  → MaMgr agent 3 at object+0xddc: MaCapW (constructor 0x56a0)
```

These vtables use Android APS2-packed dynamic relocations, omitted by the
earlier plain-REL reader. `tools/android-re/elf-relocs.py` now decodes the
bounded ARM32 REL format, rejecting malformed/truncated groups, unsupported
flags, duplicate/unaligned targets and oversized streams. Ordinary and packed
relocations are applied by the offline emulator; no constructors run.

`h726-cap-plan.h` models `MaCapW::SetFbAddr` and `SetBufCmd`, without a real
register callback or start function. Its caller supplies its own device
addresses, aligned to 16 bytes and fitting 32 bits. The address plan preserves
upper register bits and fills nine Y/UV slots, repeating the final provided
buffer when the input ring is smaller. The physical slot order is unusual:
Y offsets `8f0,8f4,8f8,8fc,900,904,92c,918,91c` from `0x06940000`;
UV is each Y register plus `0x40`. Fields contain address >> 4 in 28 bits.

Four ordered masked updates at `0x069408d0` reproduce command fields: mode
bits 1:0, depth field 11:8, clear 15:12, index 7:4. Field agreement does not
prove their complete runtime semantics. **54 address cases and 160 command
cases match native writes**, including preserved bits and repeated slots.
Sanitizers check zero/oversized rings, address alignment/width and no output
change on rejected inputs.

## Why this is not a streaming backend yet

Stock `MaMgr::ReturnFb` at `0x4f0c` returns constant success. It neither pins
nor retires a capture buffer. `GetFb` chooses a position in an automatically
advancing ring; holding the returned reference does not stop incoming DMA
from overwriting its pixels. This API cannot simply become a DMA-BUF export
or a V4L2 completion contract.

The remaining hard requirements are:

* Decode the live-confirmed packed 10-bit YUV422 payload and establish a Linux
  format/conversion contract; the stock layout is incompatible with the existing
  NV12 consumer (see the new live evidence below).
* Establish frame-done IRQ/ack semantics, write-index latching, stop/drain and
  source-loss behavior. Replacing old ring addresses is unsafe before DMA
  quiescence and ownership are proven.
* Allocate Linux DMA/IOMMU buffers, configure capture after full validation,
  complete vb2 buffers only after DMA finishes, and keep the displayed buffer
  out of the producer queue until real display retirement.
* Finish shared CCU/reset/APLL ownership, receiver/firmware/DDC coordination
  and recovery. Then test receiver acquisition before connecting pixel DMA.

`collect-stock.py --capture-ring` prepares 67 whitelisted read-only commands,
adding capture controls, window fields, ring addresses and write-pointer
status to the existing receiver/latency reads. Its default remains offline
listing; actual capture retains the exact-build, active-owner, explicit serial
and private-new-directory requirements. Snapshots are sequential, not coherent
frames, and stock Android addresses must never be reused as Linux allocations.

The native streaming route may avoid the diagnostic capture/display queue,
but its bypasses and synchronization still need hardware evidence. The
existing 40 ms display hold cannot be removed on the strength of these models.

## Reproduce offline checks

```sh
bash tools/hdmi/check-host.sh
python3 tools/hdmi/check-rx-entry-native.py \
 work/android-vendor/lib/lib_dp_hdmirx.so --out work/hdmi/entry-native.json
python3 tools/hdmi/check-cap-native.py --out work/hdmi/cap-native.json
```

Reports and hashes are retained in
`docs/logs/2026-11-12-hdmi-entry-capture/`. Private vendor libraries stay in
ignored `work/`; they are not redistributed. New headers pass ARM64 kernel
typechecking and checkpatch. For the earlier components see
[controls/IRQ](hdmi-rx-controls.md), [decisions/clocks](hdmi-rx-state.md) and
[MCU transport](hdmi-mcu.md). HDR reference preparation is described in
[hdr-reference.md](hdr-reference.md).

## Live stock capture evidence: 2026-11-13

With the source picture visible at 1080p60, HDR off, the receiver reported
RGB 12-bit full-range BT.709 SDR. Read-only native `ma dma cap` and `ma cap dump`
status correlated the capture ring with the register snapshots:

* `kColorFmt_YUV422_101010`, compression disabled, 1920 x 1080.
* Eight allocations of 5,529,600 bytes; both Y and C planes use 2560-byte
  stride and 1080 lines. C starts 2,764,800 bytes after Y.
* Nine hardware slots, with the ninth repeating buffer 7; register stride
  fields correspond to 16-byte units. The low-three-bit write pointer moved
  from 6 to 1 between sequential observations.

`tools/hdmi/inspect-capture.py` checks these correlations and emits a sanitized
report without Android addresses or file descriptors. The report is retained
in `docs/logs/2026-11-13-hdmi-capture/capture-inspection.json`.
This is not NV12, and the data has not been independently decoded as P010,
P210 or another standard packing. No Android IOVA may be reused by Linux.
Neither the moving write index nor the eight allocations establish DMA
completion, a frame pinning contract or measured input latency.

## Capture interrupt handshake recovered offline: 2026-11-13

`h726-cap-irq.h` reproduces the capture operation table's get_sub_interrupt
at vs-display.ko .text+0x38b0. It reads status 0x06940100 and seven ordered
control samples at 0x0694000c, then performs the native three-write low-byte
acknowledgement handshake. Exclusive powered capture ownership is required;
a partially attempted handshake poisons the adapter and preserves output.
It is unconnected: no IRQ request, MMIO adapter or DMA completion is added.

All ordered accesses and returned IDs match 384 ARM/native cases, including
128 changing-control cases. Sanitizers cover all 11 I/O failure positions.
ARM64 W=1/-Werror typechecking and checkpatch pass. The stock name table
labels IDs 0..4 as Cap_VDE, Cap_VS, Cap_ModeChange, Cap_VdeOut and Cap_VSOut.
These labels do not establish that writes to memory have finished. Stock's
shared handler also samples the low/high halves of 0x06940104 with separate
reads; this is not an atomic DMA retirement fence. MaCapW::Disable has no
exposed wait-for-idle method. Stop/drain and safe buffer reuse remain open.
See `docs/logs/2026-11-13-hdmi-capture/cap-irq-native.json`.
