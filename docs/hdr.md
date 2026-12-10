# HDR video on the SDR projector panel

**State (2026-11-12): hardware decode works; an experimental fixed HDR10
reference is built, with no hardware validation yet.** Normal Kodi hardware
playback still lacks tone mapping. The separate #107 laboratory bundle,
strict metadata/layout checks, Main10 fixture, P010 staging and comparison
tools are documented in [hdr-reference.md](hdr-reference.md).
4K HDR10 HEVC decodes in hardware (Cedrus, Kodi `ff-hevc-drm_prime`). Kodi
tone-maps only software-decoded frames in the previously inspected sources;
its DRM PRIME renderer does not supply the missing conversion.

The #94 test now has a visually confirmed 1080p NV12 8-bit SDR video plane
and direct HEVC DMA-BUF scanout. It rejects HDR and does not establish a
Main10/PQ input format. The new opt-in reference uses captured, owned
non-DMA settings rather than an emulated curve. The earlier 54/170 emulator
result used the wrong standard-HDR path: stock selects adaptive degamma,
whose histogram page was not captured. Emulator output remains unvalidated.

Tone mapping remains local to the projector. Jellyfin remains direct-play-only.

Goal ("clean version"): tone mapping in the display hardware, after Kodi
hands the frames over, the way stock Android does it.

## Finding: the H726 display pipeline does HDR in hardware

Stock Android's display stack, read from the vendor partition on the eMMC
(read-only: `super` LP metadata -> `vendor_a` extent, loop mount `ro`; files
in `work/android-vendor/`, not in git):

- `hwcomposer.hermes.so` and `vendor.sunxi.tv.graphics@1.0-impl.so` pass
  per-video HDR scheme (SDR, HDR10, HDR10+, HLG, Dolby Vision, SL-HDR),
  colour space (BT.709/BT.2020) and static metadata to an `SvpBackend`
  (`SvpBackend::setupVideoMetadataInfo`, "scheme:%d colorspace:%d").
- `lib_dp_app.so` (Allwinner "dp" display-processing stack, source paths
  `vendor/vs/display_driver_1/...`) contains the HDR module:
  `pq/hdr/pq_hdr.cpp`, `pq/hdr/hdr_cfg.cpp`, `pq/hdr/vs_hdr_api.cpp`
  (`case_HDR10`, `case_HDR10_PLUS`, `case_HDR10_Adaptive`), next to DCI,
  gamma, colour manager, NR, sharpness.
- Target panel range comes from `/vendor/etc/display/dp/pq_cfg.ini`
  (`panel.gamut:tmax/tmin`, primaries), tables from
  `/vendor/etc/display/dp/tse/*.TSE`.
- Register access goes through `lib_dp_reg.so` into the windows that the
  `vs-display` kernel driver maps (`soc`, `afbd`, `cap`, `svp` 0x05000000 /
  0x341000, `panel`); see `upstream/h726-customOS/re/vs-display.md`.

So the conversion is done by the SVP video path, programmed from Android
userspace. The HDR processing is not yet integrated in Debian. The experimental DRM
path now drives a tested NV12 SDR video plane as well as the AFBD UI layer;
A bounded fixed-curve Main10/PQ experiment passed on #110, including copy/direct
scanout and desktop restoration. General/adaptive mapping and normal Kodi
metadata handoff remain unfinished; see [live HDR results](hdr-reference.md).

## Plan

1. **Find the HDR registers.**
   - Static: disassemble `lib_dp_app.so` (32-bit ARM) around `pq_hdr` /
     `vs_hdr_api` and `lib_dp_reg.so` to get the register group, offsets
     and the table loads (TSE).
   - Dynamic (most reliable): trace the dp stack's register writes in
     Android while playing the same clip as SDR and as HDR10, and diff, the
     way `tools/vemmiotrace.c` cracked the VE. Needs root in Android (a
     patched boot image, flash with approval) and an ARM32 build of the
     tracer.
2. **Video plane through SVP** in our DRM driver (`docs/display-driver.md`
   phase 3): YUV (NV12 / 10-bit) DMA buffers from Cedrus straight into the
   SVP scaler, with `COLOR_ENCODING`/`COLOR_RANGE` and HDR metadata on the
   plane. Also takes the 4K scaling off the GPU.
3. **Kodi**: render method "direct to plane" (`videoplayer.useprimerenderer`
   0); the driver enables the HDR block when the frames carry PQ/HLG.

## Result of step 1 (static RE + emulation, no flash)

Tools in `tools/android-re/` (run in the WSL distro, needs
`python3-capstone python3-pyelftools python3-unicorn`; the Android
libraries themselves stay in the gitignored `work/android-vendor/`):

- `xref.py` / `tdis.py`: Thumb-2 xref and disassembly of `lib_dp_app.so`
  with PLT names; register addresses via `dp_reg_p2v()`.
- `tse.py`: decoder for the `*.TSE` tables. Record `06 01 04`, page
  (3 bytes BE, address >> 8), count (u32 BE), 3 zero bytes, count word
  indices (u8), masks, values (u32 BE). `main.TSE` holds the SVP init
  tables (`INIT_VPROC`, `MP_VS_HDR_BASE`, `MP_CSC1_VPROC`, ...). The HDR
  part is only the block's base setup; the curves are computed at runtime.
- `emu.py` + `run3.py`: **runs Android's own HDR code under Unicorn** on the
  PC. Imports are Python stubs (libm, memcpy, logging), `dp_reg_p2v` is
  the identity, and the register space is RAM with a write log. `run3.py mode cs
  [maxcll maxdml]` runs the HDR init `0x3788c` with the real panel values,
  then one full programming pass (`func_MP_SDR` `0x35674`,
  `func_MP_HDR10` `0x3683c`, `func_MP_HLG` `0x364f0`, argument 1 = full
  update), and prints every register value. This gives the exact register set Android would write
  for a given mode and metadata, without rooting Android.

Panel data (`/vendor/etc/tvconfig/panel_config/panel_config.ini`, read
via `get_system_cfg()` as `panel.gamut:*`): TMax 319.9 cd/m², TMin
0.1228, gamma 2.2, primaries R 0.618/0.3238, G 0.300/0.6068, B
0.1566/0.0381, white D65.

HDR state (`0x51428`, 0x132 bytes, defaults copied from rodata `0xff38`):
`[0]` mode, `[1]` signal colour space, `[2]` gamut-matrix index, `[6]`
MaxCLL, `[8]` max mastering luminance (cd/m²; `0x354b4` fills them from
the stream's static metadata, default 1000/1000), `+0x14 + 18*i` gamut
matrices (9 × s16, 4.12): 0 = BT.709→DCI-P3, 1 = BT.2020→DCI-P3, 4 =
identity (the default). A copy of the previous state at `0x517d0` makes later
calls update only what changed.

### SVP HDR block, 0x05140200-0x05140b5c (VPROC page 0x05140000)

| Register | Content | SDR | HDR10 |
|---|---|---|---|
| `0x05140018` bits 27:26 | HDR block on (set to 3 by `0x32f26(1)`) | 3 | 3 |
| `0x05140200` | bits 7:0, 23:16 (0x40 both) | 0x00400040 | same |
| `0x05140204-020c` | three 12-bit pairs, luminance anchors | 0x88a | 0xc16 (HLG 0x905) |
| `0x05140210-0220` | 3×3 gamut matrix, s16 4.12, 2 per register | identity | identity |
| `0x05140224` | bit 31 enable, mode fields | 0x80480040 | 0x80800004 |
| `0x0514022c` bits 6:5, `0x05140258` bit 0, `0x051402d8` bit 31 | stage enables (`0x33826/56/78`) | | |
| `0x05140258-0270` | HDR-only parameters (10-bit pairs) | — | set |
| `0x051402d4/02d8` | LUT setup | | |
| `0x051402dc-02fc`, `0x05140800-08dc` | EOTF/degamma LUT, 65 entries up to 0x1ffff | gamma 2.2 | PQ (ST 2084) |
| `0x051408e0-0960` | tone-map gain curve, 33 × two 14-bit values (0x2800 = 1.0?) | | from TMax/MaxCLL |
| `0x05140a94-0b5c` | OETF/regamma, 51 × two 12-bit points | panel | panel (5 differ) |

`0x05140d1c-0d30` (`MP_CSC_DPA`) and `0x0514016c-01b4` (CSC1/ICSC2) are
the YUV↔RGB matrices around the block.

Many control-field meanings remain open. The saved live HDR matrix is
BT.2020→P3 (index 1); earlier emulated passes left the index at identity.
The fixed reference includes the captured matrix, which still needs actual
panel colour verification and calibration.

## Video input and a no-root register path (2026-11-11)

- **Video frames enter through AFBD, not `cap`.** `lib_dp_vdec.so`
  (`SrcVDec`, media-player source) maps each decoded frame's dmabuf to a
  device address and queues up to 9 frames: `0x05600074 + 4k` = frame
  `+8` (luma), `0x05600098 + 4k` = frame `+0xc` (chroma); `0x05600064`
  bit 0 per frame from frame `+0x2a`, bit 4 and `0x05600070` bit 0 =
  start. The UI layer is the separate AFBD channel at `0x140+`. Size,
  format and the SVP scaler/deinterlacer setup per signal come from
  `lib_dp_app` (source → VINCAP → … → VPROC).
- **Android's dp stack runs a telnet debug shell.** tvserver
  (`libvideo.so` `CDeviceControl::dpSystemThread`, "dp system telent
  start!") calls `dp_shell_telnet_start()` from `lib_dp_shell.so`:
  TCP **port 1234** (`.data` default), user table with "default user"
  `CF` and an empty password. `lib_dp_reg.so` registers register
  commands on it (32/16/8-bit read, write, write with mask), and
  `lib_dp_dbgs.so` adds a bulk-read debug server. If reachable, this reads
  every SVP/AFBD register live while Android plays HDR10, without root:
  the ground truth for both the video plane and the emulated HDR values.

## Ground truth from live Android (2026-11-11)

The shell works over USB without network: `adb forward tcp:1234 tcp:1234`,
then `tools/android-re/dptelnet.py` (`reg r32 <hex>`, **no `0x` prefix**:
the shell mis-parses it). About 30 registers/s. Test clips come from
`tools/android-re/mkclips.sh`, played with `adb shell am start -a
android.intent.action.VIEW -d file:///sdcard/Movies/hdr10-test.mp4 -t
video/mp4 -n com.softwinner.TvdVideo/.TvdVideoActivity` (`am force-stop
com.softwinner.TvdVideo` before switching clips). `dptelnet.py "app dump"`
shows the detected signal. Dumps:
[logs/2026-11-11-android-hdr-regs/](logs/2026-11-11-android-hdr-regs/).

- Android's decoder output into SVP is **1920x1088 8-bit YUV420** even for
  the 4K Main10 clip (the decoder scales it down), both SDR and HDR10.
- **Emulator vs live:** SDR matches in 129 of 131 registers (`0x05140018`
  bits 11:10 and `0x05140258` differ). **HDR10 matches in only 54 of 170**:
  the live PQ LUT, the luminance anchors (`0x204` 0xa1e vs 0xc16), the LUT
  setup `0x2d4/0x2d8` and `0x25c` differ, and the gamut matrix is
  BT.2020→P3 (matrix 1) instead of identity. The emulated state was
  incomplete, so the emulator is useful for SDR and for formats, and the
  live dump is the reference for HDR.
- Live HDR10 vs SDR differ in 157 registers of the VPROC page, about 70 of them
  outside the HDR functions: `0x0514017c-018c` (CSC1, BT.2020 YUV→RGB),
  `0x05140600-06d4` (49 registers, another curve), `0x05140c60-0c78`,
  `0x05140d10-0d18`, `0x05140e08-0e44`, `0x05140e78`.

### Whole video path (svpdump.py)

All 15 register pages the dp stack uses, dumped idle / SDR / HDR10 (twice
each, to flag volatile registers):
[logs/2026-11-11-android-svp-regs/](logs/2026-11-11-android-svp-regs/).

- About 2,800 non-zero registers in total. Only ~50 non-volatile registers change
  between idle and playing (pages 0x05000, 0x05140, 0x052c0, AFBD); the
  pipeline setup stays programmed between videos.
- HDR10 vs SDR: 117 non-volatile registers, 107 of them in the VPROC page
  0x05140. The others: `0x05000a60/a6c`, `0x05001400`, `0x05040980`,
  `0x050c0240`, `0x051c0178`, `0x052c0858/085c/0880/08a0` (some may be
  picture statistics).
- AFBD video channel while playing: frame queue `0x05600074+`/`0x098+`
  volatile as expected.

## Next

The 1080p SDR video-plane milestone passed on #94. A separate fixed-reference
The fixed reference and GPU comparison have now passed bounded live tests; see
[implementation, validation and exact procedure](hdr-reference.md).
Remaining required work is:

1. Check actual Main10 decoder format/metadata offscreen on the projector,
   then supervise the bounded PQ pattern and copy-path tests and UI restoration.
2. Capture coherent histogram/configuration from the native owner to validate
   adaptive reconstruction across scenes and metadata changes. Existing dumps
   lack all 256 histogram bins; synthetic inputs cannot replace that evidence.
3. Establish real display completion/retirement and integrate metadata/format
   handoff into normal Kodi hardware playback. The laboratory plane is fixed
   NV12/1080p and the P010 staging path explicitly loses two bits.
4. Validate SDR/HDR transitions, range, gamut, highlights and memory pressure
   before enabling any mapper for normal movies. HDR10+/HLG/Dolby remain outside
   this first integration target.

The panel luminance values above are vendor configuration, not a measured
projection brightness calibration. Dynamic HDR10+, HLG and Dolby Vision
remain outside the first HDR10 integration target.

The question of whether the AFBD UI layer can share the HDR stage remains
open; applying one video transfer function to the UI also needs evaluation.
