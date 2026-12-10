# Display driver plan (DRM/KMS for the H726 TV display path)

**State (2026-11-10): phase 1 driver written (`kernel/drivers/gpu/drm/tiny/h726-afbd.c`), works on hardware (2026-11-10).** Today the screen
is the U-Boot logo framebuffer reused through `simple-framebuffer`
([display.md](display.md)). Goal: a real DRM/KMS driver.

## Hardware path

The H726 does not use the mainline sun4i/sun8i display engine. It has
Allwinner's TV display pipeline (vendor modules `tvpanel`, `vs-display`,
`vs-osd`, `sunxi_ksc`, `sunxi_tvtop`). The HY300 Ultra project mapped those
modules from Android (MIT licensed notes, copy in
`upstream/h726-customOS/re/`, especially `tvpanel.md`, `vs-osd.md`,
`vs-display.md`, `ksc.md`, `tvtop.md`).

UI plane: AFBD (frame-buffer decoder, also does linear) -> SVP (scaler / video
processing) -> KSC (keystone warp) -> timing generator + LVDS -> panel.

### HY320F panel (vendor DT `lvds0/panel0`, `allwinner,panel_lvds_gen`)

Native **1920x1080** LVDS, pixel clock 134.4 / **150.48** / 164.16 MHz,
hfp 20/160/240, hsync 40, hbp 80, vfp 11/20/80, vsync 10, vbp 30. Panel power
via `enable0-gpios` / `enable1-gpios`, plus a `backlight` phandle (the
projector light source). The HY300 Ultra (`z20hd720m`) is 1280x720, so its
timing values do not apply here.

### Register blocks seen live (U-Boot logo running; read-only survey from Debian)

Snapshot: [logs/2026-11-10-display-regs/regs.txt](logs/2026-11-10-display-regs/regs.txt).

| Block | Base | Notes |
|---|---|---|
| tvdisp top (routing/mux) | `0x05700000` | the DT node is named `tvdisp@5500000` but `reg` is 0x05700000. `0x04`=1 (AFBD on), `0x40`/`0x44` SVP enables, `0xa0`=0xf (KSC routing), `0x138`=0x1000e |
| AFBD | `0x05600000` | `0x140` CTRL 0x03001901 (linear ARGB), `0x170` stride 0x1e00 (7680), `0x174` 1080<<16 \| 7680, `0x178` SRC 0x7a53c000, `0x144` bit0 latch |
| LVDS base | `0x05800000` | PHY/format setup (lane maps 0x0b0a0908, 0x050c...) |
| LVDS `buf` (timing generator) | `0x05880000` | **`0x00` bits 27:16 = current scan line** (live counter). `0x20` = 0x04740898: vtotal 1140, htotal 2200. `0x24` = 0x04380780: 1080 x 1920. `0x28`, `0x30`: sync/porches. 2200 x 1140 at 150.48 MHz = 60.0 Hz |
| LVDS `wm_top` | `0x058c0000` | top control |
| TCON (`tcon0`) | DT `reg` 0x05a02000 | reads all zero: the TCON block is not used on this LVDS path; the timing lives in LVDS `buf` |
| KSC (keystone) | `0x05900000` | SPI 105 |

Interrupts (vendor DT): vs-osd 101 and 112 (flagged edge in DT), lvds0 106,
vs-display panel0 102 / panel1 103 / afbd_dec 110, KSC 105, GPU 117/118/76.
With nothing handling them, GIC pending shows **SPI 112** asserted; prime
candidate for vblank, not yet confirmed per frame.

GPU: `arm,mali-midgard` at 0x01800000 (IRQs JOB 117, MMU 118, GPU 76).

## Plan

### Phase 1: KMS driver that takes over the running pipeline

U-Boot has already powered and configured everything. A small DRM driver can
own it without knowing how to bring it up:

- One CRTC + primary plane, XRGB8888/ARGB8888, one fixed mode from the panel
  timing (read back from LVDS `buf`, cross-checked with DT).
- Scanout buffers from CMA (`drm_gem_dma`), physically contiguous below
  4 GiB. Flip = program AFBD `0x178` (+ stride `0x170`, size `0x174`), latch
  `0x144` bit0.
- Vblank: first via the DRM vblank timer helper aligned to the line counter at
  `0x05880000`; then the real IRQ (SPI 112 / 101 / 106, find the status/ack
  register).
- fbdev emulation for the console; X11 `modesetting` / Wayland on top.
- Replaces `simple-framebuffer`; the logo memory is freed once the first
  buffer is shown.

Checks to do first, from the Debian shell with `devmem`: flip AFBD SRC to a
second buffer and confirm it latches at vblank; find the IRQ status register
(watch SPI 112 pending vs. the line counter, then try write-1-to-clear on
candidates in AFBD/LVDS `buf`/`wm_top`).

### Results so far

- **AFBD `0x178` is shadowed: a new address is used only after the `0x144`
  latch.** The flip test (`FLIPTEST=1`) seemed to show an immediate switch;
  the first KMS boot proved otherwise: the screen kept showing the logo
  buffer (boot log frozen at the driver probe line) until `devmem
  0x05600144 32 1`, after which the console and fbcon updates showed live.
  The driver now latches after every plane update; with e1c40aa the console
  runs live from boot and the cursor blinks. Tearing still open.
- Driver `h726-afbd` (compatible `allwinner,sun50i-h726-afbd-kms`, DT node
  `display@5600000`): probes only if AFBD CTRL bit0 is set, reads the mode
  from LVDS `buf` 0x20/0x24, uses CMA buffers (64 MB CMA), the DRM vblank
  timer, fbdev emulation for fbcon, and removes simplefb via the aperture
  helpers. On shutdown it points AFBD back at the logo buffer.
- The USBCON image writes `/tmp/display.log` at boot (dri nodes, fb names,
  AFBD registers, drm dmesg); Debian gets a copy in
  `/root/initramfs-display.log`.

- **Hardware test 2026-11-10 (1ebbf15):** probe OK, mode 1920x1080 total
  2200x1140 at 150.48 MHz (60 Hz); `[drm] Initialized h726-afbd 1.0.0`,
  `/dev/dri/card0`, fbcon on `fb0: h726-afbddrmfb`; AFBD SRC moved from the
  logo buffer 0x7a53c000 to CMA 0x75100000 (CMA reserved at 0x75000000).
- Frozen console after takeover: `fb0/blank` read 4 (POWERDOWN). Since
  6.18 `register_framebuffer()` starts any fbdev with an `fb_blank` hook as
  blanked, so fbcon stopped its cursor/updates. `echo 0 >
  /sys/class/graphics/fb0/blank` fixes it live; init now does this at boot.
  (The freeze itself was the missing latch, see above; the blanked state
  only stops the cursor.)
- **Vblank IRQ identified from Android** (`/proc/interrupts`, see
  [logs/2026-11-10-display-regs/android-wifi-irq.txt](logs/2026-11-10-display-regs/android-wifi-irq.txt)):
  `osd-afbd` = GIC hwirq 144 = **SPI 112**, ~60/s. `ksc` (SPI 105) and
  `vsdp_irq` hwirq 129/130/132/136 (SPI 97/98/100/104) also tick per frame.
  The ack register is still unknown (look in the vs_osd module).
- Wi-Fi from the same readout: **AIC8800** on SDIO (mmc2, vendor 0xc8a1,
  device 0x0082/0x0182), modules `aic8800_bsp`, `sunxi_rfkill`.

### Phase 2: own bring-up and power control

Needed for display off/on (DPMS), and for booting without the U-Boot logo:
panel power GPIOs and backlight/light source (needs an H726 pinctrl/GPIO
driver; the HY300 project has `pinctrl-sun50iw15.c`), display PLL/clocks in
the CCU, tvtop gates, LVDS PHY + timing, and the SVP setup that U-Boot
replays from `LogoRegData.bin` (register records for 0x051c00xx / 0x0524c0xx).

### Phase 3: extras

Keystone (KSC LUT), a video overlay plane through SVP, and the Mali Midgard
GPU through Panfrost (render-only; Mesa needs a kmsro entry for our driver).


### Experimental SVP video plane (2026-11-11)

The opt-in `h726_afbd.video=1` build now exposes a second DRM plane for
fixed full-screen 1920x1080 NV12 SDR. Its allocated scratch DMA, atomic
format checks, buffer switches and return to the RGB desktop passed on the
HY320F (kernel #88). It uses the vblank timer and a conservative 40 ms buffer
hold pending video-IRQ correlation. Scaling, decoded-video playback, HDR and
UI/video blending remain open. See [svp-video.md](svp-video.md) for the
implementation limits, build commands and test evidence.
