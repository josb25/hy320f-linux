# H726 receiver controls and interrupt sampling — 2026-11-12

Twelve receiver control routines and an ordered interrupt sampler are now
implemented as unconnected C helpers. They do not supply MMIO callbacks or
activate the receiver. The operator's #104 flash deferral remains in effect;
all work in this stage used saved files and simulated registers.

## Controls

`h726-rx-controls.h` uses generated numeric operation tables with the bounded
callback interface from `h726-rx-setup.h`. Supported controls are:

| Control | Accepted argument | Operations per call |
|---|---|---|
| Port select | 0–2 | 2 |
| PHY reset | 0, unused | 3 |
| AEC enable | 0/1 | 3 |
| Receiver interrupt enable | 0/1 | 8 |
| TMDS reset / release | 0, unused | 1 each |
| ID clock toggle | 0, unused | 2 |
| Sync output / video output | 0/1 | 1 each |
| Internal clock gating | 0/1 | 5 |
| PHY output channel | 0/1 | 1 |
| SCDC reset | 0, unused | 9 |

There are 20 accepted control/argument combinations. Output-channel values
retain the stock routine's numeric meaning; format-to-channel selection is
not yet implemented. Port numbering still needs an outgoing hardware check.
Internal clock gating here is the receiver's own register control, separate
from the CCU clock/reset and shared-power ownership work.

The complete operation list is validated before the first callback. Clock
gating and PHY/SCDC reset touch both LINK and PHY; missing either bank
ownership rejects the call before any write. Arguments and masks are bounded.
A callback error stops further operations and does not imply rollback.

The source is this unit's saved `lib_dp_hdmirx.so`, with the real
`lib_dp_reg.so` helper machine code executed against simulated byte RAM.
`collect-rx-controls.py` generates numeric evidence for seeds 0x00/0xff;
`gen-rx-controls.py` checks the exact variants and produces the C tables.
`check-rx-controls-native.py` independently compares compiled C against the
native functions across four initial-byte patterns: **80 cases pass** for
operation order, every intermediate byte written and final touched bytes.

## Interrupt sampler

`h726-rx-irq.h` translates native `hdmirx_check_irq` at `0x10a48` into an
ordered callback routine. It requires caller-declared LINK ownership and
exclusive interrupt ownership before the first read. LINK callbacks must
cover at least offset `0x422`. It is not connected to a Linux IRQ handler.

The native routine first reads summary byte `0x005`, then samples and writes
back selected status groups. Important ordering is preserved:

- Summary bit 7 samples `0x017`; its bit 0 also clears enable bit 0 at `0x016`.
- Summary bit 0 samples `0x007`, acknowledges it, then reads `0x0a9` even
  though the return value is discarded.
- Summary bits 2/3 sample their separate status bytes in native order.
- Summary bit 4 reads `0x013`, writes `0x16`, reads it again, writes `0x21`,
  reads `0x422`, and conditionally performs a third `0x013` read/write-1.

These acknowledgement writes must remain direct byte writes. They cannot
be replaced by a read/modify/write helper or by one cached status snapshot.
The implementation retains native numeric event bits. Their consumers and
hardware side effects still need verification; none is a proven capture or
display buffer-completion event.

The native emulator accepts explicit successive read values, while the
original register helpers still perform the byte accesses. This avoids
pretending that ordinary simulated RAM models hardware acknowledgement
behavior. **856 native/C cases pass**, comparing the interleaved semantic
accesses, every byte written and returned event mask. Cases include every
summary value, zero/full/random status bytes and individual status bits.

Sanitizer tests inject a callback error at each of the full path's 22 I/O
steps. The sampler stops immediately and leaves the caller's event output
unchanged on error. Earlier acknowledgements may already have happened.
Ownership failure rejects the call before any callback.

## Validation and remaining integration

All new headers compile in an ARM64 kernel `W=1` object and pass checkpatch
with zero errors/warnings. Existing 112 setup comparisons, 192 state/180
stability comparisons, nine polling checks and the host suite also pass.
Evidence and source hashes are in `docs/logs/2026-11-12-hdmi-controls/`.

```bash
bash tools/hdmi/check-host.sh
python3 tools/hdmi/gen-rx-controls.py --check
# Additional native checks require the private saved vendor libraries:
python3 tools/hdmi/check-rx-controls-native.py \
  work/android-vendor/lib/lib_dp_hdmirx.so --out work/hdmi/controls.json
python3 tools/hdmi/check-rx-irq-native.py \
  work/android-vendor/lib/lib_dp_hdmirx.so --out work/hdmi/irq.json
```

This prepares actual control operations for the [decision policy](hdmi-rx-state.md),
but the complete state-entry executor, shared CCU/reset/APLL ownership,
firmware/DDC coordination and hardware recovery remain incomplete. A future
dispatcher must process interrupts before obtaining fresh stability metadata.
No receiver node, build option or runtime path was enabled by these changes.

Pixel-path tracing also found the existing stock API chain:
`CDeviceControl::deviceHDMIGetIncapFrameBuffer` (`libvideo.so`, `0x854c`) →
`dp_hal_fb_cap_get_fb` (`lib_dp_hal.so`, `0x94ec`) → application message dispatch,
followed by framebuffer translation and reference release. This is a useful
lead, but it does not establish DMA programming, streaming ownership, buffer
retirement or the native low-latency route. No stock framebuffer address is
used as a Linux allocation.

Follow-on [entry and capture plans](hdmi-entry-capture.md) add 3,600 entry
comparisons and 214 capture field comparisons. The stock framebuffer API
does not pin frames, so it cannot supply Linux streaming ownership as-is.
HDR has a separate opt-in fixed-reference #107 bundle, built and unflashed;
general/adaptive mapping remains unfinished. See [HDR reference](hdr-reference.md).
