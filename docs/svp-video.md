# SVP video plane (Cedrus frames through the TV display pipeline)

**State (2026-11-11): native DRM NV12 SDR scanout works on hardware.** Goal: decoded video goes AFBD video
channel -> SVP (scaler, HDR, colour) -> KSC -> panel, like stock Android, in
place of GPU composition. That gives hardware scaling and HDR10 tone mapping
([hdr.md](hdr.md)).

## Reference data from stock Android

- Register pages and their values idle / SDR / HDR10:
  [logs/2026-11-11-android-svp-regs/](logs/2026-11-11-android-svp-regs/).
- Display clocks: `clk_summary` (readable as adb shell user) mapped to CCU
  registers with `tools/android-re/ccuoff.py` (stock 32-bit kernel image:
  clock name -> `clk_init_data` -> `clk_hw.init`; register offset at
  `hw - 0x30`): [clk-regs-android.txt](logs/2026-11-11-android-svp-regs/clk-regs-android.txt).

| CCU reg | Clock (Android rate) |
|---|---|
| 0x040 / 0x050 / 0x068 | pll-video0 1296 MHz / pll-video1 2376 MHz / pll-video2 2088 MHz |
| 0x5c0 bits 6-9 | tvfe / tvcap / tvdisp / ve ahb-sw-cfg gates |
| 0x5e0 bits 1-4 | tvfe / tvcap / tvdisp / ve mbus-sw-cfg gates |
| 0x804 bit 3 | tvfe-mbus |
| 0xd00 / 0xd0c | tvfe-axi / bus gate |
| 0xd74 | vincap-dma 400 MHz |
| 0xd88 | tvcap-bus |
| 0xdb0 | deint 148.5 MHz (pll-video1-4x) |
| 0xdb4 | panel |
| 0xdb8 | svp-dtl 200 MHz (also tvcap-dtl, gate bit 30) |
| 0xdbc | ksc 480 MHz |
| 0xdc0 | afbd 400 MHz |
| 0xdc8 | svp-pclk-deint 150 MHz |
| 0xdcc | svp-pclk-nr-meter 200 MHz |
| 0xdd8 | disp-bus |

Android runs the VE at 576 MHz from pll-ve (0x058); our Cedrus uses
periph0 400 MHz (480 MHz corrupted HEVC), see [ve.md](ve.md).

## Debian state (2026-11-11, read-only survey)

`svpstate.py dump` on slot-B Debian (U-Boot logo pipeline, our AFBD UI
driver): [logs/2026-11-11-debian-svp-state/](logs/2026-11-11-debian-svp-state/).

- Clocks off compared with Android: `deint` (0xdb0 = 0x7, gate clear),
  `vincap-dma` (0xd74 = 0), `tvcap-bus` (0xd88 = 0), tvfe-axi. On:
  afbd, svp-dtl, ksc, svp-pclk-deint/-nr-meter, panel.
- About 2,500 non-volatile registers in the SVP pages differ from Android
  (idle or SDR). Page 0x05200 (scaler, 1920x1080 on Android) is empty on
  Debian. Page 0x050bf is not decoded (every word reads 0x001ed789).
- The AFBD video channel (0x000-0x13c) is unprogrammed on Debian.
  Android: queue of 8 identical NV12 frame slots (luma `0x074+4k`,
  chroma `0x098+4k` = luma + 1920*1088), strides 0x780 at 0x040/0x044,
  sizes 0x04380780 / 0x021c0780 at 0x048/0x04c, format 0x03000013 at
  0x010, start bits 0x060 / 0x068 / 0x070. Android uses IOMMU addresses
  there; our UI channel runs on physical addresses.
- Android's tvdisp top (0x05700000) dump is invalid: outside the dp
  shell's windows, which return 0 for unmapped addresses.
- 263 registers are written by `lib_dp_ma.so` (memory agent: DMA frame
  stores of deinterlacer / NR, e.g. 0x05000140+, 0x052c00c0+, and their
  enables): `tools/svp/ma-regs.txt`. Replaying them would point DMA at
  Android's IOMMU addresses, so the replay skips them.

## Plan

1. **Debian state survey (read-only):** `tools/svp/svpstate.py dump` on the
   device (CCU display registers, the 15 pages, tvdisp top, tvtop), then
   `svpstate.py diff` against the Android tables. Shows what U-Boot leaves
   set up (the UI path runs) and what the video path still lacks.
2. **Replay test** with `tools/svp/replay.py` (stages `clocks`, `frame`,
   `pages`, `afbd`, `uihide`, `restore`; every write is logged to
   `/root/svp-undo.txt` first): enable the missing clocks, write the
   Android SDR set without memory-agent registers (2,527 writes), an NV12
   test frame in the old logo buffer 0x7a53c000, AFBD video queue on it,
   UI channel off. Needs approval (writes).
   **Done 2026-11-11, see below.**
3. Kernel: video plane in `h726-afbd` (NV12 first, P010 / 4K after the
   input registers are understood), then the HDR page switch.

## Replay test 1 (2026-11-11, slot-B Debian)

Full run (`clocks`, `frame`, `pages sdr`, `afbd`, `uihide`; undo log in
[logs/2026-11-11-debian-svp-state/undo-run1.txt](logs/2026-11-11-debian-svp-state/undo-run1.txt)):

- No hang. The AFBD video channel starts: `0x0e4` = 0x2608b8 (Android's
  SDR value), `0x0ec` / `0x0f0` count like on Android during playback.
- The screen turned **uniformly green/yellow and dim** during `pages` and
  stayed so with the UI channel off. That is YUV->RGB of empty (zero) data.
- `restore` brought the normal picture back. Leftover differences against
  the earlier dump are status / data-window registers (page 0x05001 reads
  new values every time; deint registers only read properly once its clock
  is on).

Bisect (`tools/svp/bisect.sh PAGES`: clocks + chosen pages, restore
between rounds, user watching):

| Pages applied | Screen |
|---|---|
| 0x05000, 0x05001, 0x05040, 0x050c0, 0x05140 | normal |
| 0x051c0, 0x05200, 0x0524c, 0x052c0, 0x052ff, 0x05300 | black |
| 0x051c0, 0x05200, 0x0524c | black |
| 0x05200 (scaler) | normal |
| **0x051c0** (16 writes) | **black** |
| all | green/yellow |

0x051c0 is **VPANEL**, the output stage (`INIT_VPANEL`, `V_PANEL_BS_CW`
blue screen, dither, border, read-back in `main.TSE`). With Android's
values it takes the main video path instead of the UI path U-Boot set
up. Alone that path is empty (black); with the rest of the chain configured
it runs on empty data (green). So the frames from the AFBD video channel do not
reach VPROC. The likely reason is the skipped memory-agent DMA: Android passes
video through DRAM frame stores (`lib_dp_ma`, VINCAP DMA / deinterlacer
/ NR buffers).

Next: decode the memory agent (buffer address format, e.g. `0x0113afe5`
in 0x05000140+, sizes, enables in 0x050c0 / 0x06940 / 0x052c0), place the
frame stores in the free part of the reserved `fw@79000000` region, replay
them with physical addresses, then test again. The UI must then come in as an
overlay (Android blends the OSD over the video).

## Memory agent (lib_dp_ma) and live test 2 (2026-11-11)

Address format: every frame-store address register holds `bus address >> 4`
in bits 0-27 (`MaScalerW::SetFbAddr` inserts with `bfi #0, #28`;
`MaMgr::GetFb` shifts back with `lsls #4`). `tools/svp/ma-addr.txt` lists
the 127 address registers found that way. Agents and pages:

| agent | registers | Android SDR store (IOVA) |
|---|---|---|
| tnr_w / tnr_r | 0x05000140-194 / 0x05000240-294 (C first, then Y) | slot 0 0x10f00000, slots 1-5 0x11200000 |
| nr_r | 0x05000400-53c | 0 (unused) |
| detn_r / detn_motion_r/w | 0x050c0440-794 | 0 |
| scaler_w / proc_r | 0x052c00c0-13c / 0x052c02c0-33c | 0x12100000 (same buffer) |
| cap_w | 0x069408f0-96c | 0 |

C = Y + 0x1afe50; line size 0x66 x 16 = 1632 bytes (compressed), 1080 Y + 540
C lines, about 2.6 MB per store. The IOVAs are Android's; on Debian the
display masters are in IOMMU bypass (0x02010030 = 0x7c), so the `ma` stage of
`replay.py` uses physical 4 MB stores at 0x79000000 / 0x79400000 / 0x79800000
(the U-Boot memreserve list covers only 0x7a53c000, 0x7ad26000, 0x7b11c000)
and a dummy store at 0x79c00000 for the agents Android leaves at 0.

Live test 2 (`run2.sh`: clocks, frame, ma, pages, afbd, uihide; undo log
`logs/2026-11-11-debian-svp-state/undo-run2.txt` on the device as
`/root/svp/undo-run2.txt`): no hang. Screen black, then dim yellow-green,
a brief colourful noise picture (old DRAM content of the stores), then black.
`restore` worked.

- TNR and scaler stores are rewritten continuously (a cleared row comes back
  within 0.5 s); the dummy store is untouched. AFBD video channel runs
  (0x0f0 counts 60/s).
- Every line of every store starts with the same compressed block, and
  filling the input frame with white changes nothing. So the SVP processes a
  constant picture: the AFBD video channel's frames do not reach the SVP
  input, although its address registers use plain physical addresses like the
  UI channel (0x05600178 = 0x67a00000).
- No Android userspace library writes tvdisp top (0x05700000). The stock
  kernel's `tvdisp_top` driver sets it up, and Android's dp shell cannot read
  it. Its Debian values (U-Boot state) are in `svp-debian.txt`. This block is
  the next suspect for the AFBD -> SVP input routing.

## Live test 5: AFBD video latch (2026-11-11, successful)

Continued the test prepared in commit `24d32c7` after the Claude session
stopped. The device's `replay.py` and `run5.sh` hashes matched the local
files. Run: 17:38-17:39 Europe/Berlin (the device logs use UTC).

The new step is `0x05600014 |= 1`, the video-channel latch found in
`MaNrR::Enable`. Test 5 applies it in both `afbd` and `push`; the rest
of the setup follows test 4. `run5.sh` completed with exit status 0.

- The operator saw "black then testpattern and briefly white then repeat".
  `statdiff.py` deliberately samples bars, white, black, black again, twice;
  the script regenerates the bars after each pass and holds them for 20 s.
- Test 4 had **zero** input-dependent statistics registers in either pass.
  Test 5 has **21** in `stat5a.txt` and **22** in `stat5b.txt`, including
  the VPANEL page: `0x051c0144`, `0x051c0310`, `0x051c03fc`.
  At `0x051c03fc`, bars / white / black / black read
  `00058077 / 001fa400 / 00000000 / 00000000` in both passes.
- This supports the missing latch as the blocker between AFBD's running
  input queue and the SVP video path: the synthetic NV12 frame now affects
  the downstream statistics and the projected picture.
- The restore step completed, the active undo file was consumed, SSH
  remained responsive, and the operator confirmed the normal picture returned.
  Readback of all four changed clock controls and AFBD video controls
  `0x010`, `0x060`, `0x064`, `0x068`, `0x070` matches their saved values;
  the self-clearing latch `0x014` reads zero.
- A full readback is **not byte-identical**: 404 of 2,542 saved addresses
  differed in the saved check, including data windows and hardware-updated
  registers. `restore5.txt` retains the differences. Returning the picture
  and control registers does not establish restoration of every internal state
  or the overwritten test-frame / DMA-store memory.

Evidence in [logs/2026-11-11-debian-svp-state/](logs/2026-11-11-debian-svp-state/):
`run5.log`, `afbd5.txt`, `stat5a.txt`, `stat5b.txt`, `state5.txt`,
`restore5.txt`, `undo-run5.txt`.

Next: integrate the working SDR setup and channel latch into the AFBD DRM
video plane, with managed frame buffers, then feed decoded NV12 frames to it.
This run proves the live synthetic SDR path only; decoded-video scanout,
scaling changes, HDR10 tone mapping and overlay blending remain untested.


## Experimental DRM integration (2026-11-11, hardware test passed)

`h726-afbd.c` now has an opt-in NV12 video plane (`h726_afbd.video=1`).
Ordinary builds expose the existing RGB primary plane. The test build is
`SVP=1 USBCON=1 bash kernel/build.sh`, then `OUT=.../out/svp bash tools/pack.sh`.
It produces a separate `out/svp/` image set for a slot-B one-shot boot.

- Fixed full-screen 1920x1080 NV12, linear, BT.709 limited range. Pitch must
  be 1920 on both planes, with allocations covering padded 1088/544 lines.
  Cropping, scaling, other colour encodings and UI/video blending are rejected.
- 16 MiB coherent DMA memory replaces the four hard-coded scratch stores
  used by the live replay. Every MA address is relocated, including those
  flagged volatile in the snapshots. No Android IOVA is used for DMA.
- `tools/svp/gen_profile.py` generates `h726-svp-sdr.h` from the Android
  SDR capture, MA lists and test-5 undo evidence. It includes effective zero
  writes but excludes statistics and the undecoded 0x05001 data window.
  This filtered profile passed the native DRM pattern/restore test on the unit.
- The profile is saved/restored on video enable/disable. DMA is stopped
  before restoring the old state and gate bits. Four shared CCU gate bits
  are still accessed directly because the bring-up CCU does not expose them;
  moving them into the clock framework remains required for a finished driver.
- Experimental builds use the existing vblank timer instead of the UI IRQ.
  Each video commit holds the old buffer for an extra 40 ms pending proper
  video flip/IRQ correlation. This is an initial static-frame test path,
  not a real-time playback implementation.

Validation: warning-enabled ARM64 driver compilation, full kernel/DTB/module
build, boot-image packaging/address checks, four host profile checks and
ARM64 test-tool compilation with `-Wall -Wextra -Werror` pass. The existing
Wi-Fi module emits warnings during the full build; the AFBD object does not.

### Bounded atomic-KMS test

`tools/svp/nv12-plane.c` (compiled to `out/svp/nv12-plane`):

1. `--list` enumerates the active CRTC and planes without changing scanout.
2. Leave the compositor so the test can acquire DRM master. The RGB primary
   must be active and the NV12 plane inactive before the test starts.
3. `--run` first issues TEST_ONLY commits: accept NV12; reject scaling
   (`ERANGE`) and simultaneous RGB/NV12 (`EINVAL`). These do not alter scanout.
4. Show bars for 5 s, white for 2 s, black for 2 s, bars for 8 s. Three GEM
   buffers remain allocated throughout. Normal exit and INT/TERM/HUP attempt
   to restore the exact saved plane properties before releasing buffers.
5. Confirm the RGB picture returns, collect the kernel/test logs, and restart
   the compositor if it was stopped. Hard hangs/SIGKILL cannot run cleanup.

This bundles profile activation, allocated DMA, atomic validation, buffer
switching and RGB restoration into one new boot. Follow the existing slot-B
one-shot procedure; the first run below passed on the unit.


### Native DRM test result: PASSED (2026-11-11)

The operator authorized this slot-B flash and confirmed the colour bars,
white and black sequence, followed by the normal desktop. All four writes
(`boot_b`, `vendor_boot_b`, `init_boot_b`, 4 KiB one-shot `misc`) were OKAY
at 18:01 Europe/Berlin. Prechecks: stock build, slot A, userspace fastboot,
product `adt3`, snapshot status `none`, sufficient partition sizes and matching
image SHA-256 values. Kernel `6.18.62 #88` booted; the 16 MiB coherent store
allocation was at `0x65100000` and the NV12 plane was registered.

`nv12-plane --run` passed valid/invalid TEST_ONLY commits, displayed three
different CMA-backed NV12 framebuffers, and restored the saved RGB plane.
The result was exit 0. The Python `run-kms.py` wrapper used VT ioctls to switch
VT1 -> VT2 -> VT1; `kbd`/`chvt` are not installed on this Debian image.
No compositor termination or extra reboot was required.

Afterwards the RGB plane was active, NV12 was detached, the CRTC remained
1920x1080 at 60 Hz, and the four temporary clock gates were back to their
baseline values. There were no kernel warning/oops, display timeout or IOMMU
fault messages in the captured test log. The operator confirmed the normal
desktop returned. Full internal-state identity is not claimed.

Read-only eMMC inspection confirmed a valid boot-control CRC: slot A is
successful (priority 14, tries 1), slot B has consumed its only try (priority
15, tries 0, not successful). Debian remains running for further work; the
next reboot falls back to stock slot A. The original 4 KiB misc backup is
preserved; its factory priority/tries have not been restored in this live
Debian session.

Evidence: [logs/2026-11-11-drm-nv12/](logs/2026-11-11-drm-nv12/).
Next: decoded-frame integration and proper video flip synchronization, then
scaling, HDR and blending. The 40 ms conservative hold is still present;
this test establishes static-frame scanout/switching, not smooth playback.


## Decoded-frame preparation (2026-11-11, offscreen only)

The current tool stages 100 hardware-decoded 1080p H.264 and HEVC frames into
three DRM-owned NV12 buffers without changing scanout. First-frame MD5 values
match independent software decoding. Direct PRIME import fails on #88 with
EINVAL; an opt-in H726 physically contiguous Cedrus allocation patch is
prepared in #94, not loaded into the running projector.

`svp-video --prepare --copy FILE` changes no planes; `--direct` checks import
and framebuffer creation. `--play` requires an attended test through
`run-kms.py`, accepts explicit BT.709 limited SDR only, holds decoded frame
references through the following blocking commit, and attempts RGB restoration.
The initial 40 ms retirement delay remains; smooth playback is unproven.

The new bundle preserves the 40 ms default, exposes an experimental bounded
`video_hold_ms` parameter, and adds read-only AFBD counter/commit diagnostics.
Shorter holds must not be treated as a replacement for proven completion IRQs.

Prepared files are in `out/svp-next/`; build with `tools/svp/build-tools.sh`,
then generate a reviewable manifest with `tools/svp/prepare-bundle.py`. The
original tested `out/svp/` image set is preserved. Logs are under
[logs/2026-11-11-decoded-nv12/](logs/2026-11-11-decoded-nv12/).
See [HDMI input investigation](hdmi-input.md) for native routing, capture
consumer contracts, hardware blockers and the next supervised test sequence.

Contiguous decoder allocation defaults off. SVP test builds alone pass
`sunxi_cedrus.contiguous_capture=1`; check the read-only module parameter
after boot. Large/4K DPB allocations may exhaust CMA with this option, so
normal builds retain the previous allocation behavior.


## #94 decoded-video hardware result (2026-11-12)

The operator-approved #94 flash passed the original pattern test and 100-frame
1080p HEVC SDR scanout in both staged and direct DMA-BUF paths. The operator
confirmed the repeat staged pattern and the direct pattern; the direct run
also received explicit desktop-restoration confirmation. The wrappers returned
exit 0, restored the UI plane and returned to VT1. Direct PRIME import now
passes with the opt-in contiguous Cedrus allocation.

Staged repeat: 8.679 s wall / 3.354 s CPU. Direct: 5.267 s wall / 0.242 s CPU.
The 40 ms hold remains, so these results do not establish full-rate playback
or low HDMI latency. H.264, 4K and HDR need separate regression checks on this
allocation path. eMMC remained read-only (mmcblk0 this boot), with a valid
stock-A fallback; the system was then rebooted normally into Android.

See [hardware results](2026-11-12-hardware-results.md) and
[exact logs](logs/2026-11-12-svp94/). The preceding offscreen-only/#88 notes
are historical; #94 now has a visually confirmed decoded-video result.
