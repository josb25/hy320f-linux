# VE3 register traces (libcedarc on the H726)

Goal: open hardware decode for Kodi/mpv/FFmpeg/GStreamer through V4L2.

## Method

`tools/vemmiotrace.c` (LD_PRELOAD): `mmap()` of `/dev/cedar_dev` returns
a PROT_NONE window, every access faults, the SIGSEGV handler decodes the
AArch64 load/store, performs it on the real registers and logs
`<seq> <tid> W|R <offset> <value> <pc>`; ioctls are logged as `I`.
Traced decodes stay bit-exact (50/50 frames H.264 and HEVC, PSNR inf).

```
VETRACE=/tmp/vt.log LD_PRELOAD=/usr/local/lib/vemmiotrace.so gst-launch-1.0 ...
```

Traces (2026-11-11, `work/vetrace/`, not in git): `h264-small.log`
(640x360, 50 frames, 21 815 accesses), `hevc-720.log` (1280x720, 50
frames, 14 950 accesses).

## Finding: the register layout is the classic Allwinner VE

| Block | Use in trace | Mainline Cedrus |
|---|---|---|
| 0x000-0x0ff | top: mode, reset, strides, output format | same (`VE_MODE`, `VE_BUF_CTRL` 0x50, `VE_PRIMARY_*` 0xc4-0xec) |
| 0x200-0x2ff | all H.264 accesses | `VE_ENGINE_DEC_H264` 0x200 |
| 0x500-0x5ff | all HEVC accesses | `VE_ENGINE_DEC_H265` 0x500 |

H.264 frame start, as written by libcedarc:

- `VE_MODE` (0x000) = `0x00130001`: H.264 | DDR BW 128 | REC_WR 2 MB, the
  value Cedrus writes; bits 31:30 read back set; bit 10 (`0x400`) is set
  around the job, cleared after.
- `0x01c` = `0x00010000`; `0x0c4`/`0x0c8`/`0x0cc`/`0x0e8`/`0x0ec`/`0x050`/
  `0x054` written 0 at init.
- VLD: `0x220` ctrl, `0x224` trigger (`0x7` init, `0x802`, `0x5`, `0x402`,
  `0x602`, `0x102` = Cedrus' trigger types), `0x228` status, `0x2dc`
  bit-count, `0x230` bitstream address, `0x234` offset (bits),
  `0x238` length, `0x23c` end.
- Bitstream address `0x7fa0000f` = IOVA `0xffa00000` encoded like the
  Cedrus H6 variant: `(addr & 0x0ffffff0) | (addr >> 28)` plus the
  first/valid/last flags (bits 30:28).
- Scaling lists through the SRAM port `0x2e0`/`0x2e4`.

ioctls per frame: `0x102` wait for interrupt, `0x104` reset, `0x310`/
`0x311`, `0x502`/`0x503`/`0x506` (cache and lock handling of the shim).

## Result: mainline Cedrus decodes bit-exact (2026-11-11)

`kernel/patches/linux-cedrus-h726.patch` adds an H726 variant (H6
capabilities) to Cedrus and makes the SRAM claim optional; the DT node
`video-codec@1c0e000` shares the VE with the cedar shim, so only one of
`sunxi_ve` / `sunxi_cedrus` may be loaded (same IRQ). Cedrus is
blacklisted by default (`/etc/modprobe.d/hy320f-cedrus.conf`); switch with
`rmmod sunxi_ve; modprobe sunxi_cedrus`.

Checked with GStreamer `v4l2slh264dec` / `v4l2slh265dec`, raw NV12 compared
byte for byte (md5) against ffmpeg's software decode: H.264 640x360 and
1080p, HEVC 720p, 5 of 5 runs identical. 1080p H.264: 100 frames in 0.6 s.

Two traps on the way:

- **Module clock.** At 480 MHz (periph0 480M, the rate first chosen) HEVC
  output differed from run to run (about 1 % of pixels, every frame, intra
  included) and some decodes timed out. 400, 300, 240 and 160 MHz are
  bit-exact, so the variant uses 400 MHz. The register values were not
  the problem: Cedrus and libcedarc program the same slice registers for
  the same stream (libcedarc additionally sets trigger bits 0xc00, PPS
  bit 5 and PCM_CTRL 0x877; none changes the output, and libcedarc's
  `0x3f` for a negative slice QP delta hangs Cedrus' 7-bit field).
- **Comparing through `videoconvert`.** NV12 -> I420 through GStreamer's
  `videoconvert` altered pixels (PSNR about 25 dB); compare raw NV12.

How the clock was found: a debug build of the module logs every
`cedrus_write()` (`wtrace=1`) and can override register values
(`ovr_reg`/`ovr_set`/`ovr_clr`/`ovr_eq`); the VE divider in CCU `0x690`
was then changed live between decodes. Not in git (build tree only).

## Consequence (before the Cedrus test)

The VE3 of the H726 is register-compatible with what mainline Cedrus
drives. The two earlier Cedrus hangs came from the VE clock bug (mux 0 =
PLL_VE off, fixed in dbbc8a7), not from an unknown engine. Next: Cedrus
with the H6 variant on the fixed kernel, using the cedar shim's SRAM
handling, and diff its register writes against these traces (bit 10 of
`VE_MODE`, `0x01c`).
