# Experimental HDR10 reference - live tested 2026-11-13

The local kernel and tools now contain an opt-in HDR10 reference path. It is
**tested on mainline #110 with bounded patterns and decoded Main10 video**. Normal Kodi
HDR tone mapping and mainline HDMI input are still unfinished. Jellyfin stays
direct-play-only; all conversion is local.

## Prepared implementation

`h726_afbd.hdr_reference=1`, together with `video=1`, applies 115 captured HDR
delta settings after the existing SDR setup. Every address belongs to the
SDR driver's saved/restored set. DMA addresses, volatile/statistics registers,
the virtual debug window and the histogram window are excluded. Disabling
the video plane restores the original RGB UI state. The parameter defaults
off and is read-only at runtime.

This is the curve from one stock HDR10 capture, with nominal mastering peak
and MaxCLL of 1000 nits. It is **not a general or adaptive mapper**. Identical
metadata does not imply identical scene statistics. Six ancillary curve
words differ between the two saved capture runs; the test suite records the
exact differences rather than treating the runs as one atomic frame. No
projector luminance calibration or correct colour/highlight output is claimed.

The experimental plane requires explicit BT.2020 limited-range input;
ordinary SDR video is rejected during this boot. The bounded player verifies
PQ, BT.2020 primaries and non-constant-luminance matrix, limited range,
mastering max/min 1000/0.0001 nits, MaxCLL 1000 and MaxFALL 400 on each frame.
It rejects missing/different metadata and dynamic HDR metadata.

Linear NV12 can use the existing import path after offscreen validation.
P010 can use only the explicit copy path: it takes the upper eight bits of
the ten-bit PQ samples, then the hardware reference applies tone mapping.
This loses two bits and does not establish ten-bit panel support. Source
object, plane count, layout, offsets, pitches and visible extents are checked
before mapping/copying, including overflow-resistant extent checks.

## Test bundle

`out/hdr-reference/test-plan.json` identifies **kernel #107**, the three boot
images, the generated 4 KiB one-shot misc file, tools and test clip by size
and SHA-256. All files are prepared locally. The state is explicitly
`DEFERRED BY USER`; **no flashing approval is recorded**. Stock slot A and
the previous #94/#104 artifacts have not been replaced.

The HDMI observer and MCU nodes are disabled in this separate HDR DTB.
The existing 40 ms hold and timer-based video vblank remain. This bundle
does not establish real-time playback, physical completion fences or low latency.

Build from WSL with an absolute output path:

```sh
SVP=1 HDR_REFERENCE=1 \
 BUILD_OUT=/mnt/c/Tech/hy320f-mainline/out/hdr-reference bash kernel/build.sh
OUT=/mnt/c/Tech/hy320f-mainline/out/hdr-reference bash tools/pack.sh
bash tools/hdr/build-tools.sh
# Use a NEW fixture directory; lossless Main10, true 10-bit PQ pixels.
bash tools/hdr/make-test-clip.sh work/hdr-next/fixture
python3 tools/hdr/prepare-reference.py --misc-backup work/misc/misc4k.bin \
 --fixture work/hdr-next/fixture
```

`HDR_REFERENCE=1` requires `SVP=1` and an explicit output directory.
The manifest generator rejects the existing SDR and MCU bundle directories.
The fixture decodes bit-for-bit to its original 10-bit YUV pixels and carries
the exact metadata above. Its SHA-256 is
`ca87b2bd88e8748098e6d04d97b7de2d68466abc2b6cb8ab2183a7bbfe905a0f`.

Offline verification, with no device commands:

```powershell
& .\tools\svp\slotb-test.ps1 -Phase Verify `
 -Serial <ADB_SERIAL> -ImageDir .\out\hdr-reference
```

After a separately approved supervised boot, install the manifest's tools
and fixture into `/root/hdr-test/`, verify their hashes, then run:

```sh
# No scanout/property changes; verifies decode, metadata and staging first.
/root/hdr-test/svp-video --prepare --copy \
 /root/hdr-test/hevc-hdr10-reference.mp4 --hdr-reference
# When an observer is watching: PQ gray/colour bars, peak white, black, bars.
python3 /root/hdr-test/run-kms.py --base /root/hdr-test --hdr-pattern
# Only after both checks pass; bounded to 100 frames and attempts UI/VT restore.
python3 /root/hdr-test/run-kms.py --base /root/hdr-test \
 --video /root/hdr-test/hevc-hdr10-reference.mp4 --path copy --hdr-reference
```

Check gray ordering, black, highlight separation, hue/neutrality and desktop
restoration. Stop on decode/layout/metadata errors; save the first-frame
format/modifier, MD5, timings and kernel log. Try direct import only if the
actual Main10 decoder output is compatible linear NV12. Do not override a
P010 rejection to force direct import. Return to stock A after experimentation.

## Why the adaptive reconstruction is still incomplete

The saved `0x05001400` configuration has bit 8 clear. The stock selector
therefore calls `func_MP_HDR10_ADAPTIVE_DEGAMMA` at `0x3704c`, rather than
the standard HDR10 routine at `0x3683c` used by the earlier `run3.py` probe.
That adaptive routine reads per-frame histogram bins at
`0x05080000..0x050803fc`; the old captures did not include that page.

`h726-hdr-hist.h` now models the native reader's geometry, peak code,
scene-change bit and 256 masked bins. It requires meter and histogram
ownership, refuses an already frozen meter, releases the latch on every
post-attempt failure, and poisons the reader if release fails. Tests cover
all 265 I/O failure positions, including a failed freeze write that took
effect. Twenty-four seeded native/C comparisons match all fields and bins.
An opt-in owner-side MMIO diagnostic now exists (see the live result below). There is no background histogram polling.

`probe-native.py` now requires an explicit synthetic histogram for adaptive
research, marks the output as incomplete live context and never produces a
validated profile. Coherent synthetic gray/black/highlight scenes exercise
the algorithm; they do not reconstruct the missing captured scene.
The emulator now handles Android APS2-packed relocations and strict unknown
imports, uses bounded calls and checks float/double soft-float ABI plus
NaN/infinity behavior. Host glibc math is not guaranteed bit-identical to
Android Bionic. Numerical match counts remain research, not validation.

`tools/hdr/collect-stock.py` prepares a read-only scouting capture while an
HDR10 clip is already looping in stock Android. It checks build/tvserver and
the active HDR source, reads geometry/context before and after the histogram,
saves partial progress, and removes its temporary ADB forward in `finally`.
No latch or playback/source write occurs. Output must be a new private
directory outside Git/OneDrive. **Unlatched sequential bins are not coherent**;
zero replies do not prove a physical mapping. A valid adaptive reference
ultimately needs a coherent snapshot taken by the actual meter owner.

## Independent comparison paths

`make-software-reference.sh FIXTURE_DIRECTORY NEW_OUTPUT_DIRECTORY` generates
an independent float-linear FFmpeg/zimg Mobius reference. Its gray codes
are `[16, 28, 48, 100, 201, 218, 228, 235]`, with neutral chroma. It uses a
nominal 100-nit SDR target, not measured projection luminance, and is not an
exact expected SVP curve (different mapping, gamut and output gamma).

`gpu-reference.py --plan FIXTURE.mp4` prints a bounded mpv comparison command.
`--run` needs the existing Linux graphical desktop and mpv; it validates
options first, opens at most 100 frames/eight seconds and has a 30-second
wall-time watchdog. It uses local software HEVC decoding and the OpenGL GPU
tone mapper, with BT.2390, BT.709/gamma2.2 SDR output and peak computation off.
The software and V4L2-request copy paths have now passed the bounded live
comparison below. Direct-device integration and real-time rendering remain
unresolved; the current wrapper also accepts explicit hardware modes.
See the [official mpv manual](https://mpv.io/manual/stable/) for these controls.

PQ patterns use the constants/equations in
[ITU-R BT.2100](https://www.itu.int/dms_pubrec/itu-r/rec/bt/R-REC-BT.2100-0-201607-S%21%21PDF-E.pdf).
The bounded relocation reader follows the format described by
[AOSP's packed relocation iterator](https://android.googlesource.com/platform/bionic/+/ec00401/linker/linker_reloc_iterators.h).

## Evidence and next boundary

`docs/logs/2026-11-12-hdr-reference/` retains checks, fixture validation and
manifest provenance. The complete kernel and tools cross-build with warnings
as errors for the touched driver/tools; new headers also pass ARM64 kernel
module typechecking and checkpatch. Host sanitizer and PQ/metadata/layout
checks pass. These are offline results.

## Live supervised result: 2026-11-13

The corrected test bundle `out/hdr-histogram-109` booted actual kernel #110.
The earlier approved #108 stopped before SD root startup because SVP had
omitted the USBCON marker. SVP builds now include that startup path, and the
actual compressed initramfs inside Image is checked before packaging. Stock
Android A recovered successfully. The corrected boot required a hub replug;
automatic USB role/disconnect handling still needs work.

The fixed reference currently contains **115** writes; runtime-changing
VPROC word 0x05140e54 is excluded from both reference replays. Both bounded
100-frame HEVC Main10 paths passed visually and restored the desktop. The
actual Cedrus output was linear 8-bit NV12, pitch 1920, allocated height
1088 and UV offset 2088960. The first visible frame MD5 matched an independent
software reduction of the true 10-bit fixture: floor(code / 4).

| Path | Wall seconds | CPU seconds | Operator result |
| --- | ---: | ---: | --- |
| Copy | 8.618 | 3.352 | Gray bars visible; desktop restored |
| Direct DMA-BUF | 5.213 | 0.214 | Gray bars visible; desktop restored |

The separate gray/colour/white/black pattern also passed. Exactly one owned
histogram read latched and released successfully, but **all 256 bins were
identical (2021249)** and qualification returned -EAGAIN. These are not usable
adaptive statistics. Meter clock gate and nominal 200 MHz parent matched
stock; no clock writes or further latch attempts were made.

After testing, video was inactive, no kernel fault lines were found, eMMC
remained read-only and stock Android A remained the successful fallback.
See `docs/logs/2026-11-13-hdr-histogram-109/result.json` and adjacent logs.
This validates the bounded fixed-curve experiment, not general HDR playback:
40 ms hold/timer vblank, 8-bit output, calibration, physical retirement,
coherent statistics and normal Kodi metadata handoff remain unresolved.

## Live GPU comparison: 2026-11-13

The independent mpv BT.2390/OpenGL comparison passed visually on the normal
RGB desktop in #114 and exited cleanly. A second run with process-local
LD_LIBRARY_PATH=/opt/hy320f-ffmpeg/lib and explicit v4l2request-copy also
passed visually. Software fallback was disabled; mpv reported hardware
decode and NV12 BT.2020/PQ input. An offscreen FFmpeg hardware-download frame
matched the established visible NV12 MD5 exactly. The copied GPU run took
14.041 seconds wall / 6.174 CPU seconds for its 100-frame limit and reported
76 dropped frames. It is not smooth real-time playback.

A direct v4l2request run stopped before playback (exit 2), without software
fallback. Its renderer is confirmed Mali-G31 MC1/Panfrost. mpv's direct
selection asks for a V4L2-request AVHWDeviceContext while its DRM PRIME
renderer registers a DRM context. A separate prototype is being prepared;
the system player and libraries are unchanged. See the upstream
[device-selection code](https://raw.githubusercontent.com/mpv-player/mpv/v0.41.0/video/decode/vd_lavc.c)
and [DRM PRIME renderer](https://raw.githubusercontent.com/mpv-player/mpv/v0.41.0/video/out/hwdec/hwdec_drmprime.c).

The bounded wrapper now has explicit software, v4l2request-copy and
v4l2request modes. Only the known fixture is accepted; hardware modes disable
software fallback and set library paths for the child process only. Evidence
and visual confirmations: `docs/logs/2026-11-13-hdr-gpu-reference/`.

## BT.2390 LUT on the HY320F Mali-G31, kernel #114

The separate ARM64 mpv player now runs direct V4L2-request decoding into the
Panfrost renderer. An opt-in 4096-entry R16F lookup replaces the analytic
BT.2390 component curve for static PQ to gamma 2.2. These tests use a nominal
100-nit BT.709 target and a 1000-nit source. Screen luminance remains unmeasured.

| Direct 1080p24 fixture, 24 frames per run | Analytic | LUT |
| --- | --- | --- |
| Median of measured GPU output pass, first pair | 204.46 ms | 119.31 ms |
| Median of measured GPU output pass, reversed order | 204.53 ms | 119.29 ms |
| Wall time, first pair | 9.25 s | 6.42 s |
| Wall time, reversed order | 8.16 s | 7.01 s |

Each final IPC sample reached frame time 23/24 s with zero player and decoder
drops. Untimed playback and disabled dropping expose the work required per frame.
The output pass alone exceeds the 41.67 ms budget for 24 fps. Wall times include
startup and variable paging. [Four runs and pass medians](logs/2026-11-13-hdmi-hdr-lut/projector-timing.json)

At 1920x1080, window readback from both shader paths differed by at most one
8-bit code per RGB channel on the eight PQ gray bars and on eight saturated
BT.2020 color bars. The color fixture's first decoded 10-bit frame matches the
source planes byte for byte. Direct and software decoding with the analytic
shader differed by up to two 8-bit codes at the color-bar centers. These tests
compare rendered pixels before the projector optics. The initial hue check used
an absolute half-scale threshold that also rejected the software reference's
green bar. The revised test checks dominant channels and reports both decoders'
actual values. The one-code limit for LUT versus analytic stayed fixed.
[Gray readback](logs/2026-11-13-hdmi-hdr-lut/projector-gray.json) and
[color readback](logs/2026-11-13-hdmi-hdr-lut/projector-color.json)

Host tests covered 13 luminance profiles with worst numerical error 0.375 of
one gamma-2.2 8-bit code; the packaged player also passed the independent
Mesa llvmpipe gray readback. During the on-device tests the kernel journal
reported no new error-priority entries. A Panfrost fault earlier in this boot
predates the test interval. The panel connector remained connected and eMMC
reported read-only. [Numerical report](logs/2026-11-13-hdmi-hdr-lut/lut-numerical.json)
