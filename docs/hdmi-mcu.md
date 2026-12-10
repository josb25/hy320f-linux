# H726 mainline HDMI MCU transport — 2026-11-12

The mainline prototype now implements the HDMI/MCU control transport and a
bounded one-request test. Separately approved #112 booted and adopted the
mailbox on 2026-11-13; one query transmitted, but the receive-type filter
discarded four messages. See the live result below.
HDMI video capture, complete receiver bring-up and low-latency SVP routing
remain unfinished. Offline MAC/PHY/phase/EQ fragments are now prepared and
validated against saved native code; see [receiver setup](hdmi-rx-setup.md).
Port decisions and stability gates now have separate native-code comparison
coverage; the stock VINCAP clock discrepancy is documented in
[receiver decisions and clocks](hdmi-rx-state.md).

The operator deferred the #104 test: **“Keep preparing without flashing.”**
The manifest is marked deferred. No flash, reboot, MCU query, HPD/EDID change
or live register operation was performed during this subsequent preparation.

## Evidence

The running Android system exposes `/dev/mcu_comm`, binds `sunxi-msgbox-amp`
at `3003000.msgbox`, and binds `sunxi_arisc_rpm` to endpoint
`3003000.msgbox.sunxi,cpus-msgbox.1.257`. This confirms active stock transport,
not merely unused symbols in a kernel image.

The saved stock kernel's 151,452-symbol table was recovered with
[vmlinux-to-elf](https://github.com/marin-m/vmlinux-to-elf) 1.4.0. Its guessed
base was checked against coherent ARM instructions and the following named
functions; tool warnings were not treated as hardware evidence:

| Stock kernel symbol | Address | Relevant verification |
|---|---|---|
| `sunxi_arisc_rpm_send` | `0xc0daa9dc` | Eight-byte allocation prefix, magic A5, count byte 3, type byte 2, sequence byte 1, payload offset 8, `rpmsg_send` |
| `sunxi_arisc_rpm_cb` | `0xc0daacac` | Four-byte FIFO input, A5 comparison, type/count extraction, reserved-word state |
| `sunxi_msgbox_probe` | `0xc0da980c` | Stock two-bank platform transport |
| `sunxi_msgbox_irq` | `0xc0da9f58` | RX/TX status/enable offsets and FIFO-status/data windows |

The matching public BSP implementations are
[sunxi_arisc_rpm.c](https://github.com/Noooooob233/tina-d1-linux-5.4/blob/2dc38b864259d85f5b72cfd0362ded763be6f0b8/drivers/misc/sunxi-tvutils/arisc_rpm/sunxi_arisc_rpm.c),
[its wire header](https://github.com/Noooooob233/tina-d1-linux-5.4/blob/2dc38b864259d85f5b72cfd0362ded763be6f0b8/drivers/misc/sunxi-tvutils/arisc_rpm/sunxi_arisc_rpm.h), and
[sunxi_amp.c](https://github.com/Noooooob233/tina-d1-linux-5.4/blob/2dc38b864259d85f5b72cfd0362ded763be6f0b8/drivers/rpmsg/sunxi_amp.c).
The new code uses bounded parsing and explicit lifetimes rather than copying
the BSP globals, unchecked receive count, allocation leak or timeout behavior.
The older mainline `sun6i-msgbox` register layout is not interchangeable.

## Implementation

`kernel/drivers/media/platform/sunxi/hdmirx/h726-rpm.h` provides a portable
encoder/parser. Wire bytes are magic A5, sequence, type, payload count,
four reserved bytes, then 0–128 payload bytes, padded to FIFO words. Invalid
lengths consume their advertised bounded frame without interpreting embedded
A5 bytes as headers. A partial receive expires when the next word arrives
after the one-second deadline.

`h726-hdmi-mcu.c` adopts only ARM0/ARISC1 FIFO 1:

- ARM bank `0x03003000`; ARISC bank `0x03003400`.
- Channel-1 count/data offsets `0x64` / `0x74`; RX enable/status `0x20` / `0x24`,
  bit 2; ARM interrupt SPI 46. The ARISC-side interrupt is left alone.
- A 32-record receive queue, fixed 132-byte user records, 64-word IRQ budget,
  one transmitter mutex and a 100 ms whole-frame transmit deadline.
- Oversized data, full queues, stale receive state and invalid FIFO counts
  are bounded and counted. Partial transmit failure latches further sends
  closed; peer recovery must be verified before retrying/reloading.
- Unbind and shutdown mask only the owned RX source. Open files retain state
  references, blocked readers wake, and old handles cannot touch unmapped MMIO.
- `/dev/h726-hdmi-mcu` is root-only. Statistics are cached; `mcu-stats` sends
  no packet and performs no MMIO itself.

The send ioctl retains the stock 132-byte callback layout/code
`0xc0845f01`. Transmission defaults off. With transmit enabled, only EDID read
request `0x0315` is allowed initially. HPD `0x0211` and EDID-chunk `0x0111`
also require the separate control flag, which remains off in the proposed
test. Power, GPIO, CEC and unknown commands are rejected. Zero padding,
lengths, ports and HPD state are checked.

The exact mailbox CCU definition comes from this board's saved Allwinner
`clock_autogen.h`: CCU base `0x02001000`, `MSGBOX_BGR_REG` offset `0x71c`,
gate bit 0, reset bit 16. Stock clock metadata places `msgbox-bus` beneath
the 24 MHz oscillator. Only the explicit `HDMI_MCU=1` build models this gate
as critical, so it stays available to live firmware across client unbind.
Ordinary builds omit this clock/reset addition. The driver takes a clock
reference and checks reset status; it never asserts or deasserts reset.
No firmware is loaded or replaced.

The base device-tree node stays disabled and lacks both required handoff
markers. Merely changing `status` cannot bypass probe. The first test build
adds the markers only to its generated DTS copy, based on the same stock
boot chain and its dedicated FIFO-1 binding. Probe still rejects an asserted
reset, invalid FIFO count or already-enabled FIFO-1 RX source. No packet is
automatically transmitted by probing/loading the module.

## Important diagnostic limitation

The stock `reg r32` shell returned six zero-valued mailbox responses. Those
are **not accepted as real mailbox observations**: `_dp_reg_r32` returns zero
when `dp_reg_p2v` cannot map an address, and its mappings are supplied by
`/dev/vs-display`. A metadata-only helper was built to list those mappings;
Android shell lacked permission to open the device. Its temporary executable
was removed. Android privileges, drivers and firmware were not changed.

`collect-mcu-state.py` now requires verified mapping metadata and refuses
unsupported addresses before any ADB/register request. The six original
responses are quarantined as unverified diagnostic output. The successful
HDMI LINK/PHY/SVP captures retain their separate cross-check against stock
application timing/status; no mailbox result is inferred from them.

## Build and validation

```bash
bash tools/hdmi/check-host.sh
bash tools/hdmi/build-mcu-tools.sh
# Inactive image: both transport and receiver nodes stay disabled.
HDMI_MCU=1 USBCON=1 BUILD_OUT="$PWD/out/hdmi-next" bash kernel/build.sh
OUT="$PWD/out/hdmi-next" bash tools/pack.sh
# Separate supervised test image: MCU node active; receiver still disabled.
HDMI_MCU=1 HDMI_MCU_TEST=1 USBCON=1 \
  BUILD_OUT="$PWD/out/hdmi-mcu-test" bash kernel/build.sh
OUT="$PWD/out/hdmi-mcu-test" bash tools/pack.sh
cp /build/linux-6.18.62/drivers/media/platform/sunxi/hdmirx/h726-hdmi-mcu.ko out/hdmi-mcu-test/
python3 tools/hdmi/prepare-mcu-test.py --images out/hdmi-mcu-test \
  --misc-backup work/misc/misc4k.bin
```

Host checks exercise all payload lengths 0–128, malformed headers and counts,
drop/resync and reset behavior, command filtering, padding, and ioctl layout.
Address/undefined-behavior sanitizers pass. The 132-byte request, 56-byte
statistics record and ioctl code also compile with ARM32 ABI assertions.
The kernel module and both ordinary/experimental CCU branches build with
`W=1`; driver/header checkpatch passes. Full image/DTB/module builds and boot
layout checks pass. These are build/protocol checks, not runtime validation.

The precise image version, sizes and hashes are recorded in
`out/hdmi-mcu-test/test-plan.json`. Tested #94 artifacts remain separate.
The #104 files remain preserved and deferred. Separately approved #112 was
flashed and exercised on 2026-11-13; see below.

## First supervised test

Fresh approval is required for the new three slot-B boot images and the 4 KiB
one-shot misc record. Stock slot A remains the next-boot fallback. The test
image uses the normal RGB desktop path, not the experimental video plane.

1. Boot normally with the USB hub, confirm the desktop and exact kernel.
2. Inspect the transport probe's non-consuming status log and `mcu-stats`.
   Stop if the driver refused ownership/reset, or flags show a fault/poison.
3. Require TX_ALLOWED and no CONTROL_ALLOWED. Run **once**:
   `mcu-query 2 /root/hdmi-mcu-first.records`. It queues only `0x0315`, waits
   at most three seconds and saves at most 16 records to a new file.
4. Record counters and returned frames. Receiving an arbitrary record is not
   EDID readback success: command correlation and chunk reassembly still need
   verification. No retry after a partial-send fault or missing reply.
5. Do not publish EDID, change HPD, reset the MCU, or enable the receiver node
   based solely on a successful transport result.

Receiver clock/reset/PHY/EQ bring-up and a Linux-owned VINCAP-to-SVP pipeline
come after this transport check. Actual input latency and panel refresh still
need physical measurement.

## Receiver bring-up trace prepared

The saved library also contains compressed `.gnu_debugdata` with local
function names. The RE annotator now recovers these labels with a 16 MiB
decompression limit. The receiver constructor calls MAC init `0xe128`,
PHY init `0xe1e0`, phase selection `0xe318`, and EQ init `0xe350`. Named
port state-machine functions are available for the next stage. Individual
function boundaries matter: linear disassembly across literal pools can
misalign Thumb decoding. The resulting unconnected setup fragments and 112-case offline conformance
check are documented in [receiver setup](hdmi-rx-setup.md). They have not been
applied to the projector; clocks, state-machine and routing remain unresolved.

## First live transport result: #112, 2026-11-13

The normal Debian desktop appeared. Probe reported RX enable/pending/count
and TX count all zero before adopting FIFO 1. Flags were TX_ALLOWED only;
controls stayed blocked. The single approved port-2 EDID read transmitted
successfully (tx_frames=1, tx_errors=0), but rx_frames=0, rx_dropped=4,
rx_bad=0 and rx_expired=0. No retry or HPD/EDID write was sent. Kernel fault
checks were clear; eMMC remained read-only. Logs are under
`docs/logs/2026-11-13-hdmi-mcu-runtime/`.

The only matching discard path rejects nonzero RPM types. Stock's receive
worker at 0xc0dab058..0xc0dab064 forwards type, length and payload to its
callback; `mcu_comm_dev.ko`'s `rpm_message_cb` at 0xa9c ignores the type
argument and queues the payload. Our type filter had no matching stock
behavior. Discarded contents cannot be reconstructed, so this does not yet
establish EDID readback or correct port correlation.

The next correction accepts all completed wire types as stock does; command
recognition remains in userspace. A bounded 16-message cache preserves type,
sequence, length and zero-padded payload, oldest first. Its read-only ioctl
snapshots cached data without hardware access, queue draining or transmission.
The existing 132-byte read ABI stays unchanged. Checks cover every payload
length 0..128 for all 256 types, cache wrap/order, overwrite saturation and
unused-byte zeroing. A new image requires fresh approval; #112 is unchanged.

## Corrected live result: #114, 2026-11-13

A separately approved #114 boot passed the same zero-state handoff and normal
desktop checks. Exactly one port-2 0x0315 query produced four complete RPM
messages: type 1, sequences 0..3, length 72. Counters were rx_frames=4,
rx_dropped=0, rx_bad=0, rx_expired=0, tx_frames=1, tx_errors=0.

Each payload begins ff f8 02 41, then selector 0..3 and 64 EDID bytes.
Stock libvideo::cecmsgprocess at 0xc490 forwards the envelope's type/length
and payload; thal_hdmi_receive at 0xca10 recognizes type 2 as EDID data.
`inspect-mcu-edid.py` reorders unique chunks and checks the EDID header,
extension count and both 128-byte block checksums. All pass for 256 bytes,
SHA-256 e979dd072a81025e1e7320509898fae1241a3dc0b529b5e70a77d920b2a741a0.
The trailer byte 70 algorithm and physical port correlation remain unresolved;
no EDID is published and HPD/EDID writes stay blocked. Raw data is private.

Final #114 checks found no kernel fault lines, read-only eMMC and successful
Android A as next-boot fallback. Sanitized evidence is retained under
`docs/logs/2026-11-13-hdmi-mcu-types/`. This establishes a bounded transport
round trip with valid EDID data, not a complete receiver or HDMI video path.

## HDR capabilities in the saved #114 reply

The checked EDID advertises traditional SDR and HDR, PQ, HLG and static
metadata type 1. The CTA HDR block contains no desired-content luminance
bytes. An independent libdisplay-info 0.2.0 decode agrees. The 100-nit
mpv target used for playback tests is a test setting. Calibrating the
projection requires a luminance measurement at the screen.

The report was generated from the four existing MCU records with
`tools/hdmi/inspect-mcu-edid.py`. Physical-port correlation remains open.
[Sanitized readback](logs/2026-11-13-hdmi-hdr-lut/hdmi-edid-hdr.json)
