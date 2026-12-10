# H726 HDMI input and latency work — updated 2026-11-20

**State (2026-11-20).** HDMI input works under mainline, without a driver:
root scripts replay stock Android's receiver, capture and SVP registers
from private snapshots (`tools/hdmi/rxreplay.py`, `route.py`, `watch.py`)
and route a 1920x1080 picture to the panel under the desktop. See
"Route only with input" and "8-bit flashes" below (2026-11-15/16). Since
2026-11-20 a root service runs them for the launcher
(`config/hy320f-hdmi.service`, `tools/hdmi/hdmid.py`, viewer
`tools/hy320f-hdmi`; [hdmi-keystone-ui.md](hdmi-keystone-ui.md)). It keeps
the receiver up for detection and turns the desktop's layer off only while
the viewer runs. Leaving restores no registers: the route stays under the
desktop. Tested on kernel #120 on 2026-11-20 ("Service on hardware" in
[hdmi-keystone-ui.md](hdmi-keystone-ui.md)).

The rest of this introduction is from 2026-11-12, before the replay worked;
the driver work it describes is still open.

The receiver status decoder,
passive V4L2 observer, development EDID, stock snapshot collector, buffered
capture consumer and latency tools are prepared. MAC/PHY/phase/EQ setup
fragments pass 112 offline native-code comparisons; see [receiver setup](hdmi-rx-setup.md).
Receiver initialization and capture/display routing still need verified hardware
traces and ownership. A guarded MCU transport is built; the operator deferred
its #104 hardware test. See [hdmi-mcu.md](hdmi-mcu.md).

Additional offline work now supplies 3,600 verified state-entry plans and
214 capture-ring programming comparisons, plus correct Android-packed vtable
decoding. Stock buffer return does not pin capture frames; actual Linux
streaming still requires completion/ownership handling. See
[entry and capture work](hdmi-entry-capture.md). A separate experimental
[HDR reference bundle](hdr-reference.md) is built and remains unflashed.

The operator-approved **#94** boot passed native NV12 patterns and 100-frame
1080p HEVC SDR staged/direct DMA-BUF scanout, with UI/VT restoration. It was
then rebooted normally into stock Android. Stock HDMI captures validate the
receiver presence index and timing geometry, including signal loss. See the
[2026-11-12 hardware results](2026-11-12-hardware-results.md) and retained logs.
The tested `out/svp/` images remain separate from `out/svp-next/` (#94).

The contiguous decoder allocation defaults off. Only `SVP=1` bundles request
`sunxi_cedrus.contiguous_capture=1` through the kernel command line. Verify
`/sys/module/sunxi_cedrus/parameters/contiguous_capture` is `Y` after the test
boot; stop before direct import if it is not. Contiguous allocations cost CMA
and can regress large/4K buffer pools, so this is not a general playback
default and must be evaluated with memory-pressure and 4K regression tests.

## What is implemented

| Component | State and limits |
|---|---|
| Native DRM NV12 SDR plane | Bars → white → black → bars and RGB restoration confirmed on #88 and #94. Fixed 1080p, padded 1088 storage, no scaling/blending/HDR. |
| Hardware-decoded frame consumer | H.264 and HEVC: 100 frames each decoded and copied as NV12 offscreen; first-frame MD5 matches independent software decode. HEVC SDR staged/direct scanout is visually confirmed on #94; H.264 scanout remains untested. |
| Direct decoder DMA-BUF import | Fails on #88; accepted on #94 with the opt-in contiguous-allocation patch, including 100-frame direct prepare and scanout. |
| HDMI timing arithmetic | Pure C decoder with sanitized arithmetic fixtures. Arithmetic derived from this unit's vendor library; status/geometry cross-checked against the November 12 locked RGB12 capture. Live 8-bit observer remains untested. |
| Passive receiver observer | Real V4L2 subdevice API build passes; read-only node and explicit initialized-receiver/verified-port gates. DTS node disabled. No capture or bring-up sequence. |
| Buffered capture consumer | Cross-compiled `svp-video --capture`: preconfigured 1080p NV12 input, three DRM-owned DMA-BUFs, latest completed frame selection, held scanout buffer, stop on source change. No capture backend is present to test it. |
| EDID / MCU packet preparation | Offline only. Development EDID passes independent `edid-decode --check`; HPD and four-chunk EDID update/request packet layout fixtures pass. HPD/EDID publication remains untested; a supervised #114 read request now returns valid EDID data (see hdmi-mcu.md). |
| Mainline MCU transport | Bounded RPM parser/encoder, root-only device and shared-clock/reset-status checks built; dedicated #104 query-test image is prepared; flashing deferred by the operator. Default nodes/transmission are disabled. |
| Receiver setup fragments | MAC/PHY/phase/EQ callbacks implemented but disconnected from drivers; 112 native-code comparisons, sanitizer checks and ARM64 kernel typecheck pass. No complete bring-up sequence or hardware validation. |
| Receiver decision policy | Unconnected split link/IRQ-stability planner: 192 state decisions and 180 stability cases match native ARM code; clock audit finds six VINCAP parents and a three-bit selector, contrary to the saved header ([details](hdmi-rx-state.md)). No state-entry executor or scheduler. |
| Receiver controls and IRQ sampler | Twelve bounded controls plus interleaved status/acknowledgement sampler implemented but unconnected; 80 control and 856 IRQ native-code comparisons pass ([details](hdmi-rx-controls.md)). Shared ownership and full state-entry execution remain. |
| State-entry and capture plans | Unconnected entry policy matches 3,600 native cases; capture address/command fields match 214 cases. No DMA start, owned streaming or frame pinning; [details](hdmi-entry-capture.md). |
| Latency measurement | Offline stock accounting model plus frame-counter pattern and recording analyzer. No physical HDMI latency measurement yet. |

## Low-latency design

The intended path is:

```text
HDMI PHY/LINK → VINCAP/SVP → scaler/KSC → panel
```

Use the native streaming path after its routing, clocks, reset ordering and
buffer ownership are verified. Temporal noise reduction, deinterlacing and
post-processing history can add frame storage. Progressive SDR game mode
should bypass these stages where stock traces confirm that this is safe.
The result must retain source-loss handling and keystone requirements.

The prepared V4L2 → DMA-BUF → DRM consumer is a diagnostic/fallback path.
It avoids pixel copies, GPU conversion and KWin, but has capture/display queue
latency. It does not prove the native path or a one-frame latency claim.
The experimental DRM driver still defaults to a **40 ms buffer hold** and
timer-based video vblank. It is not ready for 60 fps low-latency operation. #94 direct playback was slower than the 25 fps clip, despite the much lower CPU cost.
`h726_afbd.video_hold_ms` permits supervised 0–80 ms experiments in #94;
leave it at 40 until real latch/frame-completion synchronization is established.
Read-only `/sys/kernel/debug/dri/0/h726_video` reports commit counts and
AFBD counter samples; those counters are evidence to study, not a fence.

V4L2 source changes require streaming to stop before reconfiguration. The
consumer exits and restores the saved UI instead of guessing a new mode.
[Linux DV timings API](https://docs.kernel.org/userspace-api/media/v4l/dv-timings.html).
DMA-BUF ownership also needs producer completion and display retirement;
cache synchronization alone is insufficient. The copy path uses FFmpeg's
DRM mapping, which brackets CPU reads with DMA-BUF synchronization.
[Linux DMA-BUF documentation](https://docs.kernel.org/driver-api/dma-buf.html).

## Native evidence and provenance

Primary evidence is this projector's `Projector_20260312.160337` Android stack,
the saved stock DTS, vendor ARM libraries and `mcu_comm_dev.ko`. Newly retrieved `libhalhdmi.so` and `libhalmcu.so` clarify EDID serialization; see the November 12 report. SHA-256 hashes
and important symbol addresses are recorded in
`docs/logs/2026-11-11-hdmi-preparation/provenance.json`. Proprietary binaries,
raw private stock dumps and generated media stay outside tracked evidence.
Disassembly reports are under ignored `work/hdmi/` and can be reproduced with
`tools/android-re/tdis.py` and `xref.py`. Static xrefs can contain control-flow
false positives; they are not write tables.

H726 has native ARM receiver logic (`TV303_Drv` strings in `lib_dp_hdmirx.so`).
The H713 project's MIPS-assisted receiver implementation is useful prior art,
but its register assumptions and firmware path are not established on H726.
[H713 HDMI investigation](https://github.com/well0nez/allwinner-h713-linux/blob/main/docs/subsystems/hdmi-in.md).

| Native evidence | Interpretation / remaining uncertainty |
|---|---|
| Stock `vs-display` resources | PHY `0x06800000`, LINK `0x06840000`, capture aperture `0x06800000..0x069c0fff`, SVP `0x05000000`, AFBD `0x05600000`, panel `0x05800000`. They are not proof that every register is safe to access. |
| `_dp_reg_r8` / `_dp_reg_w8`, `lib_dp_reg.so` vaddr `0x2230` / `0x2374` | Actual byte loads/stores. Observer uses `readb`, not guessed 32-bit read/modify/write. |
| 5 V helper `0xed70` | LINK byte `0x37a & 0xf`. Physical socket → port mapping is unverified. |
| Lock helper `0xed90` | LINK byte `1` bit 5 and PHY byte `0x9ab` bit 2. |
| Timing reader `0x111c0` | LE32 counter at LINK `0xca..cd`, exponent `0xc9 & 31`; TMDS Hz = `(200 << exponent) * 1,000,000 / counter`. Decoder rejects overflowing/invalid encodings. |
| Geometry pairs | BE16: htotal `0x28`, active width `0x2a`, vtotal `0x34`, height `0x36`, hsync `0x30`, vsync `0x3c`. H DE start = pair `0x2c` minus `0x2e`; V DE start = pair `0x3e` plus vsync. Geometry matches the locked RGB12 stock capture from November 12; other modes remain unverified. |
| Mode flags | LINK `0xa1`: interlace bit 0, H/V polarity bits 2/3. LINK `0x111` high nibble 5/6/7 indicates deep colour. Observer rejects interlace/deep colour; initial cap 1080p, 150 MHz. |
| HPD routine `0x10778` | `/dev/mcu_comm`, ioctl `0xc0845f01`, 132-byte frame: u32 length 4 + LE16 command `0x0211` + zero-based port + state, remaining bytes zero. Offline serializer only. |
| MCU kernel module | Calls `sunxi_arisc_rpm_send(0, size, data)` and registers an RPM callback. The new guarded transport now implements the recovered RPM/FIFO layout but is not runtime-tested. Existing `sun6i-msgbox` support is not a replacement protocol; see [hdmi-mcu.md](hdmi-mcu.md). |
| `libvideo.so` imports | `Thal_HDMI_UpdateEDID`, `RequestEDID`, `SendDataToCPUS`, `PullHotPlug` point to further MCU/firmware involvement. HDMI HAL EDID update/request framing is now recovered offline; Linux transport, sequencing and DDC ownership still need implementation. |

The observer only reads a 34-byte whitelist twice after an explicitly verified
owner keeps the receiver initialized and powered. It never sweeps packet FIFOs,
interrupt registers or HDCP material. The disabled node alone is not sufficient
to make unclocked MMIO access safe; do not add `receiver-initialized` merely to
get past probe. A cold mainline boot currently has no such verified owner.

## Stock latency accounting

`lib_dp_app.so` provides useful evidence: `GetIncapBufferDelay` `0x1b244`,
`GetDetnBufferDelay` `0x1b232`, `GetPPBufferDelay` `0x1b2ec`, and
`CalculateDelay` `0x1b348`. `tools/hdmi/latency_budget.py` translates their
accounting from a saved snapshot:

- Input ring: `0x05000440`, mode bits 11:8, read offset bits 15:12.
  Mode 3 offsets 1/2 mean 2/1 frames; mode 4 offsets 1..3 mean 3/2/1.
- Deinterlace: `0x05000040` bit 0 counts one frame.
- PP ring: offset `0x052c0340` bits 15:12, mode 3; bypass when
  `0x052fff20` bit 4 is set.
- Read/main CRTC fractions: `(reg[base+0x8c] >> 20) * 1000 /
  (reg[base+0x70] & 0xfffff)`, bases `0x052ffd00` and `0x052ffe00`.
- Stock total is the separately rounded buffer and CRTC contributions divided
  by input frame rate. Inactive/unsupported encodings can produce zero; this
  is not evidence of zero photon latency.

`MaMgr::SaveLowlatencyOnOff` only caches a Boolean; no verified one-register
game-mode switch was found. The stock calculation writes debug bookkeeping to
the undecoded `0x05001` page; the prepared tools perform none of those writes.

## Preparation and checks

In the existing WSL distro, from the repository:

```bash
PYTHONPATH=tools/hdmi python3 -m unittest discover -s tools/hdmi -p 'test_*.py' -v
PYTHONPATH=tools/svp python3 -m unittest discover -s tools/svp -p test_profile.py -v
gcc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
  -Ikernel/drivers/media/platform/sunxi/hdmirx \
  tools/hdmi/test-hdmirx-core.c -o /tmp/hy320f-hdmirx-core
/tmp/hy320f-hdmirx-core
bash tools/svp/build-tools.sh
SVP=1 USBCON=1 BUILD_OUT="$PWD/out/svp-next" bash kernel/build.sh
OUT="$PWD/out/svp-next" bash tools/pack.sh
python3 tools/svp/prepare-bundle.py --misc-backup work/misc/misc4k.bin
```

The image set uses `VIDEO_V4L2_SUBDEV_API=y` and builds the observer as a module;
the device-tree node remains disabled. Kernel image/BSS and Android boot-image
address checks passed. Original AIC8800 vendor code emits compiler warnings;
the new observer passes its targeted `W=1` build and checkpatch.

Generate the offline EDID with `python3 tools/hdmi/protocol.py --edid FILE`.
It advertises preferred 1080p60 RGB 8-bit SDR plus mandatory VGA fallback,
150 MHz maximum TMDS, no audio/HDR/deep colour/VRR/ALLM. Independent EDID
conformity passes without warnings. **These are development targets, not
verified input capabilities.** Verify both modes, RGB range and physical
address before publishing any EDID. No EDID is installed into Android or Linux.

## Completed session and next checks

1. **Completed 2026-11-12:** the approved #94 slot-B bundle booted and passed. Review
   `out/svp-next/test-plan.json`; run `slotb-test.ps1 -Phase Verify` offline
   before the existing Prepare/Flash/Reboot phases. The latter phases need
   explicit approval and the operator for cable changes. Stock slot A remains
   the next-boot fallback; no persistent slot changes are proposed.
2. **Completed:** known pattern and RGB restoration at the default 40 ms hold, plus 100-frame direct import.
   Confirm the contiguous Cedrus patch is active, then run only offscreen
   direct import first. On failure, save the error and keep the copy path.
3. **Completed:** both staged and direct HEVC SDR playback. For reproducing the test after a newly approved boot, copy `out/svp-next/{nv12-plane,svp-video,run-kms.py}`
   to `/root/svp/`, make them executable and verify their manifest hashes.
   Copy ignored `work/hdmi/hevc-1080-bt709.mp4` to `/root/vt/` and verify its
   hash against `validation.json`. The unattended runs used the separate name
   `/root/svp/svp-video-prepared`; the installed playback tools were not replaced.
   Test the local explicit BT.709-limited HEVC SDR clip with
   `python3 /root/svp/run-kms.py --video /root/vt/hevc-1080-bt709.mp4 --path copy`,
   then direct only after import succeeds. Each run is bounded to 100 frames
   and attempts UI/VT restoration. Confirm the picture and restoration.
   No HDR, unspecified colour metadata, scaling or blending is accepted.
4. **Partly completed:** stock 1080p60 RGB12 and unplugged observations match the decoder; no Game preset was available. Future checks need an explicit 8-bit input and VGA fallback. Return to stock Android for further HDMI observations with a controlled unencrypted
   1080p60 SDR source. Select HDMI manually. Capture normal and game mode,
   no signal and unplugged, then VGA if the source supports it. Verify port
   mapping and correlate timings with the source. Do not enable the observer
   on a cold mainline boot merely because these stock snapshots exist.
5. MAC/PHY/phase/EQ fragments and port decisions are now prepared offline.
   Complete shared clock/reset/APLL ownership, state-entry operations and
   EDID/firmware coordination before receiver activation. The saved VINCAP
   header is wrong for this kernel: use the audited six-parent mapping.
   Then implement runtime-PM ownership, hot-plug/debounce, source-change IRQs,
   quantization/colour metadata and a real capture/streaming backend. Capture
   buffer addresses and IOMMU mappings must be owned Linux allocations.
6. Compare native routing with the buffered fallback, retire buffers at a
   verified completion event and remove the arbitrary hold. Measure latency
   across frame phase before enabling a game mode by default.

For stock readout, use SDK adb, an explicit serial and a **new private directory
outside Git and OneDrive**. Example (when Android HDMI is already selected):

```powershell
python tools/hdmi/collect-stock.py --capture --receiver-active `
  --adb adb `
  --serial <ADB_SERIAL> --state hdmi-1080p60 `
  --out <PRIVATE_OUTPUT_DIR>/hdmi-1080p60
```

The collector checks the exact build and tvserver, forwards a temporary local
TCP port, reads only its listed receiver/latency registers, saves two samples
plus clock/app status, and removes its forward in `finally`. Its reply parser
is fixture-tested; locked RGB12 and unplugged stock runs completed on November 12. It does
not switch input, initialize hardware or send an HPD command.

For physical measurement, open `tools/hdmi/latency-pattern.html` locally on a
source mirrored to the HDMI output. Record the source reference display and
projection together at high frame rate, with short exposure and both strips
at comparable scanline heights. Analyze the 25-bar strips:

```bash
python3 tools/hdmi/latency_counter.py recording.mp4 \
  --source-roi X,Y,W,H --projector-roi X,Y,W,H --source-hz 60 --csv lag.csv
```

The analyzer reports relative displayed-frame age, which includes reference
display/source mirroring behavior and camera timing. Calibrate the reference
and check scan direction/exposure before calling it input-to-photon latency.
Compare normal/game modes with identical source, optics and camera settings.

## Deferred live action

Automatic approval review rejected the attempted live Cedrus module swap:
an unload/load failure could leave the running system without its original
decoder. No command in that rejected operation executed. This preparation
does not retry the swap. The newly approved, supervised #94 boot passed on November 12, validating
the 1080p HEVC contiguous-allocation and display path without a live module swap.


### November 12 receiver result

Locked stock input: receiver presence mask 4 (index 2), both lock indicators
set, 1920x1080 active / 2200x1125 total, DE start 192/41, RGB12 full-range
BT.709 SDR. Stock reports 60000 milliHz. TMDS is about 222.744 MHz; RGB12
conversion gives approximately 148.496 MHz pixel clock and 59.998 Hz.
Unplugging clears presence and both lock indicators; stale timing/colour
fields must not be treated as a signal. The kernel observer still rejects
deep colour and remains disabled; status validation does not supply clocks,
PHY initialization, EDID ownership or a capture backend.

`tools/hdmi/inspect-stock.py` performs saved-file inspection.
`protocol.edid_update_frames()` and `edid_request_frame()` serialize the
stock HDMI HAL callback format offline. Separate libhalmcu socket framing
is not interchangeable. Outgoing port mapping, ACKs, transport and publication
are untested. No such command was sent during the stock captures.

## Observing HDR metadata from an HDMI source

The stock receiver's GetInfoFrmHdr10 at 0x7cdc asks general packet reader
1 (0xf160) for type 0x87. That reader checks LINK+0x1c0 and can write the
selector when another packet is selected. It reads the header at offsets
0x1c1 through 0x1c3 and the checksum and payload starting at 0x1c4.

The stock collector now accepts `--hdr-packet`. Its offline listing adds 31
byte reads of the existing selector and window. The selector remains under
the stock receiver's control. After a stock capture, run
`python3 tools/hdmi/inspect-stock.py CAPTURE_DIRECTORY`. The packet decoder
requires sole port-2 presence, both lock indicators, two matching snapshots,
a version-1 DRM InfoFrame of length 26, a valid checksum, PQ or HLG, and
static metadata descriptor ID zero. It reports primaries, white point,
mastering luminance, MaxCLL and MaxFALL separately from sink capabilities.
A repeated sequential observation does not establish which frame carried it.

This decoder passed synthetic packet and source-loss tests. The saved stock
RGB12 capture was SDR and predates the packet reads. Mainline #114 exposes
Cedrus as its only V4L2 video node. A live HDR source capture and a receiver
DMA path with verified buffer retirement are still required.
[HDMI host tests](logs/2026-11-13-hdmi-hdr-lut/hdmi-host.log)

## Stock register snapshots for a replay bring-up (2026-11-15)

Different approach from the offline re-derivation above, modelled on the
SVP work that got decoded video on screen: snapshot the complete stock state
while HDMI works, replay it from Debian with an undo log, then bisect.

`tools/android-re/hdmidump.py` (read-only, USB adb + tvserver dp shell) saved
three states of stock Android with the Fedora desktop on HDMI 2 (1080p60,
RGB 12-bit full range, SDR): `hdmi-locked`, `hdmi-locked2` (to separate
volatile registers) and `hdmi-nosignal` (cable pulled, HDMI still selected).
Receiver regions are read as bytes, like stock. Raw files stay in private
storage (`E:/HY320F-analysis/2026-11-15/hdmi-snap`); the per-page summary
from `tools/hdmi/snapdiff.py` is in `logs/2026-11-15-hdmi-snap/summary.txt`.

Reading SVP page 0x05100 past offset 0x400 with HDMI selected hung the SoC
(watchdog reboot); it read fine during video playback. The tool skips it.

| Region | Non-zero | Volatile | Signal-dependent |
|---|---|---|---|
| PHY 0x06800000-0x06801fff (bytes) | 172 | 0 | 30 |
| LINK 0x06840000-0x06841fff (bytes) | 777 | 16 | 169 |
| audio PLL 0x06880000 | 0 | 0 | 0 |
| TSE pages 0x068c0 / 0x06980 | 45 / 19 | 0 | 0 |
| capture 0x06940 | 89 | 3 | 10 |

Input route with HDMI selected (differences from decoded-video playback):

- Capture (MaCapW, 0x06940): 9-slot ring, Y at 0x8f0..0x91c, UV at
  0x930..0x96c (address >> 4, Android IOVAs), format 0x069408d0 =
  0x60000800, 0x06940928 / 0x06940968 = 0xe0020438 with a signal
  (0x60020438 without; bit 31 = enable, as in the MA format registers).
  Window/timing block 0x06940540..0x0694055c follows the source timing.
- AFBD: video channel 0x010 = 0x03000303 (0x03000013 for decoded video),
  2560-byte lines (0x040/0x044 = 0xa00, the 10-bit YUV422 stride), frame
  slots 0x074.. unused. Channels 0x200 / 0x240 / 0x280 = 0x303 with a
  signal (0x300 without), so AFBD reads the capture ring through them; their
  current read address shows at 0x05600420 / 0x424.
- SVP pages differ from decoded video in 92 (0x05000), 95 (0x05140), 72
  (0x05040) and 48 (0x052c0) non-volatile registers: the input format and
  colour path for RGB/YUV422 10-bit input.
- Clocks enabled by stock in HDMI mode: tvfe-axi/-bus, tvfe-mbus and the
  sw-cfg buses, tvcap-bus/-dtl, mcsi + mcsi-bus (400 MHz), vincap-dma
  (400 MHz), adc and tcd3 (27 MHz), tvfe1296m, pll-adc (1296 MHz).

Next: a staged Debian replay with undo log, like `tools/svp/replay.py`:
clocks/resets, then the receiver byte image, then check the two lock bits
(LINK byte 1 bit 5, PHY 0x9ab bit 2) before any DMA. Only after lock:
capture ring in Linux-owned memory, AFBD channels, SVP pages from this
snapshot. HPD/EDID stay with the MCU; whether it keeps HPD asserted under
Debian is the first thing to check.

### HDMI clocks, resets and the receiver replay tool (2026-11-15)

The stock reset map (sun50iw15 CCU, 12-byte entries in the zImage) resolves the
vendor tvtop resets: 0x2d tvfe_axi = CCU 0xd0c bit 16; 0x2e-0x35 (mcsi,
tvfe_ahb, tvfe_mbus, cgu_fa, audio ahb/axi/core, demod) = 0xd64 bits 23..16;
0x36 tvcap = 0xd88 bit 16. `tools/hdmi/stock-clk.py` decodes the module clocks
(registers and parent lists). The stock rates are: adc and tcd3 at 27 MHz,
tvfe1296m at 1296 MHz, mcsi and vincap-dma at 400 MHz from pll-peri0-400m, and
tvfe-axi at 24 MHz. Under Debian, adc and tcd3 can take pll-video0-1x
(324 MHz / 12), so pll-adc (0x060) does not need to be set up. The dp shell
reads the CCU as zeros, so stock CCU register values could not be copied
directly. The tvtop register page 0x06e00000-0x14 was read from stock (no signal
at the time). Page 0x06000000 reads as zero.

`tools/hdmi/rxreplay.py` stages:
- `check`: read-only. It reads receiver registers only after the tvfe/tvcap
  clocks and resets are on.
- `clocks`, `top`.
- `rx`: 16,169 receiver byte registers whose stock values are identical in
  both locked snapshots and in the no-signal snapshot (743 of them non-zero).
- `lock`, `restore`.

It does not touch capture DMA, AFBD or the SVP. Snapshots go to `/root/hdmi-ref`
on the SD card, never into Git.

#### First live run (2026-11-15, Debian #114, slot-B one-shot)

The read-only `check` and dry runs passed. Debian leaves pll-video0 off
(`0x40033500`). `clocks` enabled it (lock bit came up: `0xf8033500`) and wrote
every planned gate, module clock and reset (0xd0c `00010001`, 0xd64
`00ff0080`, 0xd88 `00010001`, 0xd00/d20/d74 `80000000`, 0xd10/d6c
`8100000b`, 0xd4c `82000000`). The `check` that followed hung the SoC on its
first access to the TV block (tvtop 0x06e00000 or the receiver bytes); SSH and
ping died, and a power cycle (LAN unplugged first) returned stock Android A.
No receiver register was written. These CCU settings alone are therefore not
enough to make the TV block safe to access. The next step is to get the
probe order of `sunxi_tvtop.ko` before another try.

#### Stock tvtop enable order (sunxi_tvtop.ko, 2026-11-15)

`hardware_datas` has two blocks. "tvfe" is reg index 0 (0x06000000) with
`reset_bus_demod`. "tvcap" is reg index 1 (0x06e00000) with `reset_bus_tvcap`
and `clk_bus_tvcap`.

`tvtop_tvfe_enable`:
1. Enables the clock list tvfe-axi, **tsdm-ts** (CCU 0xd14, pll-peri0-600m,
   600 MHz; missing from the first run), mcsi, tvfe1296m, tcd3, tvfe-axi-bus,
   mcsi-bus, tvfe-mbus and the tvfe ahb/mbus sw-cfg gates.
2. Sleeps 10-15 ms.
3. Deasserts demod, then tvfe_axi, mcsi, tvfe_ahb, tvfe_mbus, cgu_fa and
   audio ahb/axi/core.
4. Sleeps 10-15 ms.
5. Writes **0x06000000 = 0x7f1f**. The dp shell reads this page as zero, so
   the snapshots missed it. The CVBS-only 0x500.. writes follow.

`tvtop_tvcap_enable`:
1. Enables adc (27 MHz), vincap-dma and the tvcap sw-cfg gates, then
   clk_bus_tvcap.
2. Deasserts the tvcap reset and sleeps.
3. Writes 0x06e00000/4/8 = 0, sleeps, then writes `0x00111111`,
   `0x01111115`, `0x404`.
4. Sets 0x258 bit 16 and bits 6-10 = 0x11. Stock reads 0x258 = `0x00010440`.
5. `cap_clk_sel` later toggles 0x008 bit 8.

`rxreplay.py clocks` now follows this order. The 0x06000000 write is blind
(not read first; undo writes 0). The separate `top` stage was removed.

#### Second live run: TMDS lock under Debian (2026-11-15)

Debian #114 ran the stock-order `clocks` stage with no hang. tvcap
0x06e00000–0x14 and 0x258 then matched stock exactly, and the receiver was
readable. `rx` wrote 158 bytes. Presence became 4, but there was no lock
because the PC did not list the projector (HPD low).

The MCU module was reloaded with `allow_tx=1 allow_control=1`.
`tools/hdmi/mcu-hpd.py` sends one 0x0211 HPD frame per call:
- **MCU port 2** (the port the earlier EDID read used): no TMDS.
- **MCU port 0:** no TMDS.
- **MCU port 1:** both lock bits set (LINK[1] bit 5, PHY[0x9ab] bit 2) and
  the TMDS measurement is steady at 207 MHz.

So the exposed socket is **MCU HPD port 1**, while the receiver presence
index is 2. HPD was set low again on ports 0 and 2; the lock stayed. MCU
transmit statistics after 5 frames: tx=5, txerr=0, rx=0.

Measurement: LINK 0xc9 bit 5 is a self-clearing start bit. Write 0x34, wait
about 200 ms, then read the LE32 counter at 0xca. TMDS Hz =
(200 << (0xc9 & 31)) * 10^6 / counter. With no TMDS the value is noise
(220–320 MHz, varying).

Status-like bytes, which revert after a write: PHY …f4, 0x9ab–0x9af, and the
low nibble of …fc. The LINK timing and status registers (0x00b–0x033 and
0x111–0x123) still held their no-signal values after lock, so timing decode
and the capture path are the next layer. Every receiver write is in
`/root/hdmi-undo.txt` on the SD card.

#### Timing decode under Debian (2026-11-15)

After lock, LINK 0x28–0x3f and 0x111 stayed at 0 until two stock steps were
applied. The offline native tracer (`trace-rx-init.py`) gave these writes:
- `hdmirx_drv_port_select(2)`: PHY 0x8f1 bits 7:6 = 2 and **LINK 0x376
  bits 1:0 = 2**. Debian had 0; stock has 2.
- `hdmirx_drv_release_tmds`: **LINK 0x000 bit 6 = 0**.
- `toggle_pd_idclk`: bit 7 cleared. Debian had `c0`; stock has `00`.

Also applied first, with the lock unaffected:
- the traced `phy_init`/`mac_init` writes, including the **APLL page
  0x06880004–7 = 03 00 00 50**. That page reads as zero both from the stock
  dp shell and from Debian, so it was never in the snapshots;
- the LINK locked-state values (62 stick, 107 revert, so those are status).

Other traced writes: `icg_enable` (0x1014–0x1017, already as stock),
`sync/video_output` (0x01d bits 6/0, already `e1`), `eq_init` (39 PHY
writes, not applied), `phy_set_phase` and `aec_enable`.

Result: the receiver reports 1920×1080, total 2080×1111, hsync 32, vsync 5,
deep-colour code 6 (12 bits per component). TMDS is 207.74 MHz, so the pixel
clock is 207.74 × 8/12 = 138.50 MHz, i.e. CVT reduced-blanking 1080p at
59.93 Hz from the Fedora PC.

`rxreplay.py link` now holds these steps. The full Debian bring-up order is:
1. `clocks`
2. `rx`
3. `link`
4. `mcu-hpd.py 1 high` (module loaded with `allow_tx=1 allow_control=1`)
5. `check`, which prints lock, TMDS and timing

Next layer: VINCAP capture (0x06940) into Linux memory, then AFBD/SVP to the
panel. The capture path must handle 12-bit RGB input or the EDID must be
limited to 8-bit.

#### First HDMI frame captured to memory under Debian (2026-11-15)

`rxreplay.py cap` sets up the capture block:
- It loads stock's hdmi-locked config for MaCapW 0x06940, except the
  status registers 0x104, 0x540–0x55c, 0xa0c and 0xa28.
- It points **every** ring address register (Y 0x8f0–0x91c and 0x92c; UV
  0x930–0x95c and 0x96c) at one buffer in reserved fw@79000000: Y at
  0x79000000, UV at +0x2a3000. The buffer ends below 0x7a53c000.
- It sets the enables last: 0x000 = 0x1a7b, then 0x928/0x968 bit 31.

The IOMMU stays in bypass (0x02010030 = 0x7c); no faults were seen.

Packing: 10-bit samples, little-endian and contiguous (4 samples per 5
bytes). 1920 samples = 2400 bytes, padded to the 2560-byte pitch. The Y
plane is 2560 × 1080 with UV (4:2:2) directly after it.

**Capture clock.** With tvcap 0x06e00008 = 0x404, the capture sampled at
27 MHz:
- its measured line total (0x548 low half) was 405 instead of 2080;
- each 1920-sample line packed five 384-sample input lines;
- only 216 output lines were written.

`sunxi_tvtop` `cap_clk_sel` (0x06e00008 bit 8 → `0x504`) switches it to
the HDMI pixel clock. With that set, 0x540–0x55c match stock exactly
(`0457 0820` = 1111 × 2080) and every line of the frame is written. The
frame showed the source PC's GNOME desktop at full 1920×1080. It is kept
privately, not in Git. 0x8c0/0x8c8 (stock 5) limit the lines written when
lowered: 1 gave 22 lines, 0 gave none. They stay at stock 5.

The Debian bring-up order is now:
1. `clocks`
2. `rx`
3. `link`
4. `mcu-hpd.py 1 high`
5. `cap`
6. `capdump F.pgm`
7. `capstop`

Next: hand the ring to AFBD (channels 0x200/0x240/0x280, 2560-byte lines)
and the SVP for display, or wrap the capture in a V4L2 driver.

## HDMI on the panel through AFBD and the SVP (2026-11-15)

`tools/hdmi/route.py` replays stock's HDMI display route from the private
`hdmi-locked` snapshot, skipping registers that differ from `hdmi-locked2`:
capture ring → SVP memory agent `nr_r` (0x05000400–53c) → AFBD channels
0x200/0x240/0x280 and video channel 0x010 → SVP → panel. Order after the
capture bring-up: `route.py clocks`, `ma`, `pages`, `afbd`.

IOVA → physical mapping (display masters in IOMMU bypass):
- Capture ring Y slots sit on 1 MB boundaries but are unevenly spaced
  (0x00100000, 0x00700000, 0x02200000, ...). UV = Y + 0x2a3000. All Y slots
  map to 0x79000000, all UV slots to 0x792a3000.
- Stores at IOVA 0x04600000 + n × 4 MB: n = 0, 1 are TNR (0x79800000,
  0x79c00000). They must stay separate: one shared store fed TNR its own
  output.
- n = 2..4 are the scaler_w → proc_r (PP) ring: 0x7a000000, 0x7b520000,
  0x7b880000. A marker fill shows the hardware writes 0x360000 bytes per
  store (Y, then a full-height C plane at +0x1afe50).
- Stock-zero agents point at the dummy store 0x7bc00000.

Required extras:
- AFBD 0x05600060 |= 1, otherwise the AFBD does not fetch.
- The UI channel stays off. The h726-afbd DRM driver re-enables it on every
  flip (0x140 bit 0 plus the 0x144 latch), which showed as flashing between the
  KDE desktop and the video. For the test, kwin_wayland was stopped with
  SIGSTOP; a driver fix is still to do.

**White flashes.** The picture flashed white with colour artefacts, even with
the capture frozen. The VPROC statistics block 0x05140600–06d4 and
0x05140e08–e54 alternated between two value sets. In about 1 frame in 6,
0x05140e08 read `…03ff` (full-scale luma). These registers serve as a flash
detector without watching the panel. AFBD reads (0x05600420/424) and
memory-agent registers stayed constant.

The cause was a PP store placed at 0x7b400000. It overlapped the DRM scanout
buffer at 0x7b11c000–0x7b510fff (the reserved `fw@79000000` region also holds
DRM buffers at 0x7a53c000 and 0x7ad26000). Results:

| PP ring | Normal frames | White frames |
|---|---|---|
| 0x7a000000 / 0x7b400000 / 0x7b800000 (overlapping) | 251 | 49 |
| 0x7a000000 / 0x79550000 / 0x7b800000 | 300 | 0 |
| single store 0x7a000000 | 500 of 500 | 0 |

The ring with 0x79550000 still alternated slightly. A 3.4 MB store there
spills 0xb0000 bytes into TNR store 0.

The single store was steady and live, but it showed occasional small
colourful specks (middle right). proc_r read compressed blocks while the
scaler was rewriting them. With the three-store ring 0x7a000000 /
0x7b520000 / 0x7b880000:
- both new stores are filled completely;
- the dummy store stays zero;
- the statistics are steady;
- the operator saw no specks.

Open:
- DRM driver handling so the UI channel stays off (or blends) while HDMI is shown.
- A V4L2 capture driver.
- 8-bit vs 12-bit EDID: 8-bit flashes fixed by the NSI priorities (below).
- Latency.

## 8-bit flashes: interconnect priority (2026-11-16)

With 1080p60 8-bit input, Debian showed one-frame white/green flashes on
parts of the screen, about 3 per minute; 12-bit input looked clean.

Measurements (the PC desktop held still):
- The receiver stayed locked; no relock in 30 s of continuous polling.
- The captured frames did not change (every frame compared, taskbar
  excluded) while the flashes were visible. The corruption is downstream of
  the capture buffer.
- A VPROC statistics block works as a flash counter without watching the
  panel: 0x05040150–15c (with mirrors at 0x050401d0 and 0x05040950) is a
  luma histogram. It changes for one frame (16 ms) at every flash.
- Panel and main CRTC stay at a constant phase. The main CRTC inserts one
  line every few frames (periods 3332267 and 3335200 ticks at 200 MHz).
  Flashes do not line up with either.
- Replaying the receiver pages and 27 SVP registers from the new stock
  1080p60 snapshots (`RX_STATES=hdmi-locked8,hdmi-locked8b,hdmi-nosignal`)
  changed nothing: 6 flashes in 3 minutes.
- Three processes copying 64 MB buffers raised the count to 639 in 90 s.
  The display path was starved of DRAM bandwidth.

Cause: the NSI interconnect at 0x02020000 has one 0x200-byte block per
master port. The stock DT node `nsi-controller@2020000` sets these
priorities:

| Masters | Ports | Priority |
|---|---|---|
| cpu, gpu | 0, 1 | 0 |
| ve_r, ve | 2, 3 | 2 |
| tvd_ksc, tvd_dec, tvdisp, tvcap, iommu | 5–9 | 3 |

All ports use mode 0 and select 1. Debian boots with every priority at 0.
Port register +0x14 holds the priority, read in bits 3:2 and write in bits
1:0 (+0x10 is the mode, +0x18 the select). Writing the stock priorities
gave these results:

| Condition | Before | After |
|---|---|---|
| Memory-copy load, 90 s | 639 flashes | 0 |
| Idle, 3 min | 6–8 | 0 |

`rxreplay.py clocks` also applies them (`rxreplay.py nsi` on its own). The
priorities affect the whole system (VE decoding and the DRM display too),
so the kernel sets them at boot: `kernel/drivers/soc/sunxi/sun50i-h726-nsi.c`
with the DT node `nsi@2020000` (`allwinner,port-priorities`), logging
"7 port priorities set". On kernel #118 with a live 1080p60 8-bit desktop
and the 3-process memory-copy load for 90 s, histogram bin 0 stayed within
±50 pixels of its base. The flashes had moved it by more than 40,000.

## Route only with input (2026-11-16)

Routing the capture to the panel (`route.py clocks/ma/pages/afbd`) while no
HDMI signal had arrived left the panel black for the rest of the boot. The
receiver locked, the capture filled with the picture, both CRTCs ran and
the VPROC statistics followed the content. Re-running capture and route
later did not help. The `rxreplay.py restore` attempt halted the main CRTC
at line 3 (the hazard in the frame-lock section below); only a reboot
recovers it. The boot before that worked only because `up.sh` had aborted
before routing.

`up.sh` now routes only when `rxreplay.py cap` finds a signal. Otherwise
`hdmi-watch` captures and routes on the first stable 1920x1080 signal
(`/run/hdmi-routed` marks it done; `watch.py route` routes on its own).
Tested on #118: bring-up without signal, PC connected afterwards, live
picture.

The scaler page 0x05200 at 0x100+ is not a writable table: it reads a live
value (0x00100048 on a fresh boot, 0x00100058 later) and ignores writes.
It was a false lead.

## Panel frame lock: stock mechanism and a failed shortcut (2026-11-15)

**Correction (same day):** the earlier 59.93 Hz input rate was derived from
the TMDS clock estimate. Counting input frames directly (capture frame
counter 0x06940a0c, 719 frames in 11.98 s) gives **59.9993 Hz**. The panel
runs at 59.9984 Hz (200 MHz timestamp 0x052ffd64, 3333423 ticks per frame).
So for a 60 Hz source the panel and input differ by about 0.0009 Hz: one
repeated frame roughly every 18 minutes, with an equally slow phase drift.
A frame lock is therefore not worth much for 60 Hz input. It matters for
50/24 Hz sources, which need a panel refresh change (panel vtotal range
1107-1440 at 148.5 MHz and htotal 2200 allows about 46.9-60.9 Hz).

Stock register state (`hdmi-locked`, 0x052ff page):
- The read CRTC (0x052ffd00) and main CRTC (0x052ffe00) control registers
  equal the Debian replay.
- Only status differs. In stock, 0x052ffd6c reads 1 and 0x052ffd70 reads
  0x478 (measured line count tracking the input); live they read 2 and
  0x477. Stock also had 0x052ffe6c = 0, live 0x801.

Stock lib_dp_app.so:
- `CrtcMgr` drives three objects: input timing (factory 0x443bc), main CRTC
  (0x44c60, base 0x052ffe00) and panel CRTC (0x44d7c).
- `_EnterStmLock` (0x4331c) computes the input/output ratio. The main
  CRTC's mode method (0x4447c) then calls:
  - 0x44728: timing set-up, writes +0x08/0c/14/18/24/2c/34/38;
  - 0x448f0: lock. Sets +0x0c bit 22 and bit 23, then +0x10 bits 10/6
    depending on the ratio, then bit 1.
- Free-run (modes 1 and 2) clears +0x10 bits 1 and 10.
- The lock is held by a software loop: `CrtcMgr::_Looper` and the per-frame
  state machine at 0x450b8 (helper object created by 0x45030), which keeps
  adjusting the timing. A register replay alone does not lock.

**Hazard.** Clearing and setting bit 1 of 0x052ffe10 halted the main
CRTC. Setting bit 1 of the read CRTC's 0x052ffd10 (stock 0x00897005) at the
same time also stopped the panel frames. The read CRTC kept running, but the
main CRTC stuck at line 3 (0x052ffe74 = 0x04700003, 0x052ffe78 low bits 0).
The panel kept showing the last frame. None of these restarted it:
- writing stock or Debian values back;
- cycling bit 0;
- 0x052ffe24 bits.
Writes appear to be applied only at the next frame start, which never comes.
Recovery needs a reboot. Never toggle these bits on a running pipeline.

A glitch logger sampled for about 15 minutes before this test:
- receiver lock and presence;
- AFBD read addresses;
- capture line jumps;
- VPROC stats.
It logged no events, and the earlier one-off green flash did not recur.

Further findings:
- The 0x052ffd00 CRTC (names in stock: panel CRTC = 0x052ffd00, main
  CRTC = 0x052ffe00) has a 200 MHz frame timestamp at +0x64. 0x052ffe68
  tracks the main CRTC.
- `CrtcMgr` changes the pixel clock through `/dev/tvpanel` ioctl 0x40045400
  → `sunxi_lvds_connector_vrr`. That reprograms the idle one of two tvdisp-top
  PLLs (0x05700000 + 0x10c-0x138, integer N in 0x134, dividers in 0x114,
  working index 0x138 bit 0) and switches over. N steps are about 1.5%.
- The panel config sets `PanelTimingWorkMode = 2` (fixed H/V total).
- Writing these did not change the panel period:
  - 0x052ffd00 (+1 line);
  - 0x052ffd08 (high +1/+8, low +4);
  - tvpanel 0x05300040 (htotal +4).
  They are shadows or need an unknown update trigger. All were restored.

Next, only for 24/50 Hz sources: find the panel timing update mechanism
(tvpanel/LVDS driver, `sunxi_lvds_get_timing`, `lvds_cfg`). Optionally check
on stock Android whether it switches panel refresh for a 50 Hz source.

## Stock panel refresh per HDMI mode (2026-11-15)

`tools/hdmi/modeprobe.py LABEL [--dump]` probes stock Android read-only over
the dp telnet shell (`adb forward tcp:1234 tcp:1234`, HDMI input shown). It
measures:
- the panel CRTC frame period (0x052ffd64);
- the main CRTC period (0x052ffe68), both on a 200 MHz timestamp clock;
- the receiver geometry (LINK 0x28-0x3f, byte pairs are **big-endian** on
  the dp shell reads).
It saves page dumps to the git-ignored `work/hdmi-modes/LABEL/`. The dp shell
drops the first command after connect. A batch of 2000 back-to-back reads
spans about 0.6 s.

Stock EDID, source Fedora, 1920x1080:

| PC mode | Input total | Panel | Main CRTC | 0x052ffe18 |
|---|---|---|---|---|
| 60 Hz | 2200 × 1125 | 59.9984 Hz | 59.9989 Hz | 0x51615 (333333) |
| 50 Hz | 2640 × 1125 | 49.9987 Hz | 49.9967 Hz | 0x61a80 (400000) |
| 24 Hz | 2750 × 1125 | 23.9994 Hz | 23.9992 Hz | 0xcb735 (833333) |
| 23.976 Hz | 2750 × 1125 | 23.9754 Hz | 23.9756 Hz | 0xcb735 (833333) |
| 59.94 Hz | 2200 × 1125 | 59.9386 Hz | 59.9401 Hz | not read |
| 29.97 Hz | 2200 × 1125 | 29.9693 Hz | 29.9678 Hz | 0xa2c2a (666666) |
| 25 Hz | 2640 × 1125 | 24.9993 Hz | 24.9994 Hz | 0xc3500 (800000) |

The panel runs natively at the input rate for every mode tried (23.976 to
60 Hz), including 24 and 23.976 Hz: no
pulldown or frame repetition. The pixel clock and the configured totals stay
the same. The panel CRTC stretches its vertical blanking: measured lines
0x052ffd70 = 0x477 / 0x55b / 0xb2a for 60 / 50 / 24 Hz.

0x052ffe18 is the main CRTC's nominal frame period in 50 ns units
(20 MHz / rate). It does not distinguish 24 from 23.976. The exact rate comes
from the main CRTC being frame-locked to the input (0x052ffe10 = 0x407), with
the panel following.

Other page differences are:
- per-mode buffer IOVAs;
- picture statistics;
- a few NR/FRC values (0x05000da8/db8 and 0x052c0848-0854 differ only at 50 Hz).

Debian next steps:
1. Set 0x052ffe18 from the input rate.
2. Get the main CRTC's hardware input lock acquiring safely (see the halt
   hazard above).
3. Check that the capture/route handles 2640- and 2750-wide totals.
4. Then advertise exactly the modes that pass.

120 Hz is out of reach. The panel config allows at most 164 MHz DCLK with
totals of at least 2096 × 1107, which is about 70 Hz. At the fixed 148.5 MHz
the panel tops out around 61 Hz. The CVT 59.96 Hz and CVT-RB 59.93 Hz PC
timings add nothing over 60 Hz.

## Capture window and range from the live timing (2026-11-15)

The `cap` replay used the first stock snapshot, which had a CVT-RB PC timing
(2080 × 1111). With CEA timings this left a black bar on the left and cut
pixels on the right, and compressed the range twice. Stock dumps for CVT-RB
and CEA 2200/2640/2750 show that the capture block sets these from the timing:

| Register | Meaning | CVT-RB | CEA 1080p |
|---|---|---|---|
| 0x06940444 | vstart << 16, height 1080 | 28 | 41 |
| 0x06940448 | hstart << 16, width 1920 | 103 | 183 |
| 0x06940804/808 | gain (0x400 = 1.0) | 0x36d (219/256) | 0x400 |
| 0x0694080c/810 | offset | 0x40 | 0 |

Rules:
- hstart = hsync + hbp − 9; vstart = vsync + vbp.
- Full-range input (VESA/CVT) is compressed to video range; CEA input is
  already in video range.

The receiver reports the fields big-endian at LINK:
- 0x28 htotal, 0x2a hactive, 0x2c hblank, 0x2e hfp, 0x30 hsync, 0x32 hbp;
- 0x34 vtotal, 0x36 vactive, 0x38 vblank, 0x3a vfp, 0x3c vsync, 0x3e vbp.

`rxreplay.py win` applies this; `cap` now runs it too. `tools/hdmi/up.sh` is
the full bring-up (receiver, HPD, capture, route, UI hidden, kwin paused).
Under Debian with this route, the panel already follows the input rate. At
29.97 and 24 Hz the panel ran at 29.969 and 23.9994 Hz, with edges and
colours confirmed on the panel.

Debian results at 50 and 60 Hz (CEA 2640/2200 × 1125, video range): the
panel ran at 49.9986 and 59.9984 Hz, matching stock, and the picture was
confirmed good. 24, 29.97, 50 and 60 Hz are now verified under Debian.

## Sink EDID for the native 1080p panel (2026-11-15)

`protocol.py --edid FILE` builds the EDID (`edid_1080p()`):
- Preferred DTD 1080p60.
- CTA VICs 16, 31, 32, 33 and 34: 1080p at 60/59.94, 50, 24/23.976, 25 and
  30/29.97. Each VIC covers both the integer and the 1000/1001 rate.
- The mandatory VIC 1 (640×480p60).
- Range limits 23–61 Hz, 26–68 kHz, 150 MHz.
- RGB 8 bpc like the panel (`--deep` adds 30/36 bit at 225 MHz TMDS), SDR,
  no audio, selectable RGB range (QS), always underscanned. Display name "HY320F" (manufacturer ID
  HYF, 3 letters by format).

`edid-decode` reports conformity PASS with no warnings. 4K is left out
because the capture path takes 1080p. Keystone is applied after capture, so
native 1080p input gives the warp the only resampling step.

The receiver holds the source's AVI InfoFrame at LINK 0x113 (82 02 0d ...).
`rxreplay.py capwin` reads PB3 Q (0 default, 1 limited, 2 full) and picks
the capture range from it, falling back to the CTA default for the timing.

`tools/hdmi/mcu-edid.py read|write SLOT` uses 0x0315 / 0x0111. Stock
UpdateEDID builds the selector as (arg << 2) | chunk. tvserver passes an
EDID version (Reserve0 HDMI_EDID_14.bin / HDMI_EDID_20.bin) as arg, and
writes only when a client asks. tvserver has no boot-time push. Requests 0, 1
and 2 all returned the stock EDID (e979dd07...). Private copies are in
/root/edid-private on the device.

Live publishing (2026-11-15):
- The MCU applies a new EDID about 0.5 s after a slot 1 write that follows
  a slot 0 write (stock writes its 1.4 and 2.0 EDIDs as a pair). Single or
  out-of-order slot writes change nothing. `mcu-edid.py write` sends slot 0
  then slot 1 and polls the readback. The MCU sets the VSDB physical address
  to 1.0.0.0.
- A software HPD toggle (`mcu-hpd.py 1 low/high`) made the PC re-read the
  EDID, but it did not change its colour depth. After the toggle the picture
  had occasional flashes and a pink line at the left edge. A cable replug at
  the PC gave a clean picture.
- With the 8 bpc EDID and a replug, the PC sends 8-bit RGB (LINK 0x111 code 4,
  TMDS 148.5 MHz). The picture is clean and the flash detector stayed quiet,
  so the replayed receiver setup does not depend on colour depth. The earlier
  faults came from the HPD toggle and relock, not from 8-bit input.
- With no input, the capture shows stale memory. A signal watcher is still
  to do: blank on loss, rerun `win` on a mode change, and a clean relock.

Correction (later on 2026-11-15): with 8-bit input the white/green partial
flashes came back after relocks and mode changes, also with KDE's restart
loop stopped (plasmashell had restarted 291 times while KWin was paused).
With the 30/36-bit EDID variant and a replug, the PC sends 12-bit and a
few minutes of watching showed no flashes. So 8-bit input does matter: the
replayed receiver PHY/LINK pages come from a 12-bit (222.75 MHz TMDS)
stock snapshot. Fix: dump stock Android's receiver pages with 8-bit input
and use the matching values. Until then the device serves the `--deep` EDID.
The signal watcher (`watch.py`) blanks and restarts correctly on mode
changes; a cable unplug changes no receiver status bit (presence stays 4).
