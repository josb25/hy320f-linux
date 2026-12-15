# Video engine (VE3): hardware decode through the vendor stack

> **Update (2026-12-15):** Custom `/opt/hy320f-ffmpeg` and `/opt/hy320f-mpv` have been retired in favor of stock Debian FFmpeg + the stateless VA-API driver (`tools/vaapi/build.sh` -> `/opt/hy320f-vaapi/v4l2_request_drv_video.so`). Stock `mpv`, `Kodi` (`videoplayer.usevaapi=true`, `useprimedecoder=false`), `Cobalt 25` (`hy320f-youtube`), GStreamer `v4l2codecs`/`va`, and Flatpak apps all use stock FFmpeg/VA-API directly. Historical notes below remain for reference.

**State (2026-11-11): H.264 and HEVC decode in hardware, bit-exact against
ffmpeg**, two ways:

- vendor stack (this page): GStreamer OpenMAX elements (`omxh264dec`,
  `omxhevcvideodec`), the default (`sunxi_ve` loaded);
- mainline Cedrus, the open V4L2 stateless driver, the default since
  2026-11-11: GStreamer `v4l2sl*`, and FFmpeg's V4L2 request hwaccel for
  Kodi (below). See [ve3-regs.md](ve3-regs.md).

## Kodi on Cedrus

Debian's FFmpeg (9.0.2) has no V4L2 request hwaccel. `tools/ffmpeg/build.sh`
cross-builds the same release with LibreELEC's v4l2-request patches (pinned
commit) into `/opt/hy320f-ffmpeg`, with Debian's sonames, so Debian's Kodi
21 runs on it unchanged: `/usr/local/bin/kodi` sets `LD_LIBRARY_PATH`.
Kodi 21's DRM PRIME decoder only accepts DRM-type or INTERNAL hw configs,
so `0001-v4l2request-internal-setup-for-kodi21.patch` also flags the
hwaccel INTERNAL and creates the V4L2 request device when the application
gives none. Setting: *Allow using DRM PRIME decoder* on
(`videoplayer.useprimedecoder`, seeded by `mkrootfs.sh`).

Checked 2026-11-11: FFmpeg `-hwaccel v4l2request` output md5-identical to
software decode (HEVC 720p, H.264 1080p); Kodi (GBM mode) plays both with
`ff-hevc-drm_prime` / `ff-h264-drm_prime`, pixel format `drm_prime`, at
44-67 % of one core (Kodi idle with Arctic Horizon 2: about 74 %).

## Kodi and the Jellyfin library (2026-11-20, kernel #120)

Most of the library is HEVC Main 10 (1080p, 152 items) and 4K Main 10
HDR. Kodi had `videoplayer.useprimedecoder` off since 2026-11-11 because
its PRIME decoder then looped on 10-bit; the setting was the cause of the
dropped frames (software HEVC 10-bit at 1080p needs about three cores).

- Cedrus now decodes Main 10 itself and hands out 8-bit NV12 (FFmpeg
  CLI: 112 fps for 1080p; against software decode converted to 8 bit,
  PSNR 52.7 dB, i.e. rounding of the last bit).
- With the setting on, Kodi (Wayland under labwc) uses
  `CDVDVideoCodecDRMPRIME`: Star Wars I (1920x816, Main 10, DD+ 7.1),
  70 s from Jellyfin direct play: **drop 0**, skip 6 (after the seek),
  A/V within 20 ms, Kodi at about 77 % of one core.
- **4K Main 10** decodes at 31 fps from a local file with the VE at
  400 MHz, but in Kodi from the server it falls behind: skip 78 in 70 s.
  Stock Android runs the VE at 576 MHz (PLL_VE; 480 on some bins) at
  960 mV (`ve-opp-table`). Switching the mux to periph0-480M by hand gave
  Cedrus timeouts and an IOMMU fault, probably the VE supply below what
  stock sets: raising the clock needs the VE regulator first.
- HDR10 has no tone mapping on this path (the PRIME GLES renderer samples
  the NV12 image directly): PQ pictures look grey and flat.
- 23.976 fps on the 60 Hz panel is shown 3:2 (Kodi can't switch modes
  under Wayland).

## 4K60 test clips (2026-11-29, kernel 6.18.62, VE 400 MHz)

Synthetic x265 clips in `/home/tv/Videos` on the projector: 3840x2160,
60 fps, 20 s, ~40 Mbit/s (moving test pattern plus grain),
`hevc_4k60_sdr_main8.mp4` (Main, BT.709) and
`hevc_4k60_hdr10_main10.mp4` (Main 10, PQ/BT.2020, HDR10 metadata).

| Path | SDR Main 8 | HDR10 Main 10 |
|---|---|---|
| FFmpeg CLI `-hwaccel v4l2request`, decode only | 55 fps | 48 fps |
| Debian mpv, software decode | 9.9 fps | 5.3 fps |
| mpv `--hwdec=v4l2request-copy`, decode only | 8.2 fps | – |
| Kodi 21, DRM PRIME (on screen) | ~30 fps | ~30 fps |
| mpv 0.41 + `tools/mpv` patch, `--hwdec=v4l2request --vo=gpu` (on screen) | ~11 fps (742/900 dropped) | ~10 fps (759/900 dropped) |

The VE decodes 4K faster than 30 fps; showing it on screen is what limits
playback. Kodi logs `OutputPicture - timeout waiting for buffer` and
settles at 30 fps (`CalcFrameRate ... calculated:30`). The patched mpv
drops about 80 % even with bilinear scaling, no dithering and clip tone
mapping. Upstream mpv cannot use the v4l2request decoder without copying
(`Could not create device`), and `vo=dmabuf-wayland` is not in the
prototype build. Kodi is the 4K player; 4K24/30 content fits its budget.

## Stack

| Layer | What | Source |
|---|---|---|
| Kernel | `sunxi-ve.ko` (cedar-ve shim, `/dev/cedar_dev`, major 150) | `kernel/drivers/media/platform/sunxi/cedar-ve/` (A523 port, GPL, see its README) |
| Kernel | VE node in the DT, VE clocks/reset in the CCU, IOMMU translates VE0/VE1 (masters 0/1), dma-buf heaps | this repo |
| User | libcedarc 1.0.5 (closed, aarch64, "A523/A527/T527" build) | radxa/allwinner-debian `libcedarc-dev_1.0.0_arm64.deb` |
| User | gst-omx 1.18.3 Allwinner build | same repo, `gstreamer1.0-omx-allwinner(-config)` |

Device setup (live on the SD rootfs, not yet in `mkrootfs.sh`):
`/etc/udev/rules.d/72-hy320f-cedar.rules` gives `cedar_dev` and `dma_heap`
to group `video` (0660); `/usr/local/lib/cedarc-h726/libvideoengine.so`
is a patched copy, preferred via `/etc/ld.so.conf.d/00-cedarc-h726.conf`.

## The two fixes that made it work

1. **VE clock mux.** `0x690` comes up as 0 = mux 0 = PLL_VE, which is off.
   The CCU driver models only mux 1-3 (periph0 480/400/300M) and read the
   unknown 0 back as index 0 (480M), so it never rewrote the register: the
   VE ran without a clock and the first register read (`VeInitialize` reads
   0xf0/0xe0/0xe4 right after mmap) stalled the bus. This was also why the
   earlier Cedrus attempts hung. CCU probe now selects mux 1 when it finds 0.
2. **HEVC IP check.** `libvideoengine.so` keeps a list of VE IP versions
   with hardware HEVC (0x31010 = A523, 0x33210, ...). The H726 reports
   `0xe0 = 0x00d33321`, `0xe4 = 0x00e21321` -> IP 0x33321, not listed, so it
   looked for a software HEVC plugin and failed with "unsupported format".
   The patched copy changes one list entry (insn at 0x3f34:
   `mov w0,#0x3210` -> `#0x3321`). The HEVC plugin itself has no version
   checks. H.264 has no such list.

## Measurements

- H.264 640x360 and 1080p, HEVC 720p: every frame identical to ffmpeg.
- 1080p H.264, 100 frames: 0.98 s including pipeline start.
- HEVC 720p, 50 frames: 2.1 s, of which ~1 s is a "request fbm buffer
  timeout" at start; steady-state rate still to be measured on a long clip.
- Decoder output is YV12 in system memory: `waylandsink` (shm, RGB only)
  refuses it, `glimagesink` (gstreamer1.0-gl) shows it.

## Debugging aids

- `tools/vestate.c`: requests the engine via `/dev/cedar_dev` and dumps
  CCU / PCK-600 / SYS_CFG / IOMMU via `/dev/mem`; touches VE registers only
  with argument `ve`.
- `/etc/cedarc.conf`: `cdc_log_level`, `ve_printf_register`.
- Stream the trace over SSH (`strace -o /dev/stderr`, `dmesg -w`) so the
  last lines before a hang reach the PC.

## Next: open V4L2 driver

Register traces show the classic VE layout (H.264 at 0x200, HEVC at
0x500, Cedrus-compatible VE_MODE); see [ve3-regs.md](ve3-regs.md). So the
first attempt is mainline Cedrus again, now with the clock fix.

Trace libcedarc's register programming (`ve_printf_register`, or an
LD_PRELOAD that wraps the mmap'd window) for H.264/HEVC and write a
stateless V4L2 driver for VE3, so FFmpeg (v4l2-request), Kodi and mpv
can decode in hardware. The old Cedrus experiment is kept in
`git stash` "VE/Cedrus experiment" and `work/`.
