# Roadmap: a fully working mainline HY320F

Status as of **2026-11-25**. Marks: **done** (works on hardware), **partial**
(works with limits), **open** (not started or blocked). Priority: P1 = needed for
daily use or an explicitly prioritized track, P2 = expected from a projector,
P3 = nice to have. Gaming prioritizes native rebuilds/decompilations.

## 1. Boot and installation

| Feature | Status | Next step | Prio |
|---|---|---|---|
| 64-bit mainline kernel through the stock U-Boot/BL31 | done | | |
| Debian 13 + labwc + RustTV from SD card in the USB hub | done | Replaced Plasma Bigscreen (`VARIANT=rusttv` in `mkrootfs.sh`, 2026-11-16) | |
| Boots Debian on its own & dual boot without a PC | done | Both directions work on the device: Android `linux-switch` tile → Linux, RustTV Power → Restart into Android; `hy320f-boot-ok.timer` marks slot B ok and refills tries ([dual-boot.md](dual-boot.md)) | |
| Fast boot (no 20 s wait for a PC in the initramfs) | partial | VBUS loss now counts as PC unplugged (`03082ed`); further shortening still possible | P2 |
| USB hot-plug (hub plugged in after boot) | open | Debug the musb host role: only devices present at the switch are seen | P2 |
| Install to eMMC next to Android | open | Only once everything else is stable; eMMC stays read-only except targeted `misc` slot writes | P3 |
| Device-side tweaks in the image build (`mkrootfs.sh`) | partial | `VARIANT=rusttv`, polkit, WirePlumber soft-mixer, focus/keystone/hdmi/homekey/bootslot, Wi-Fi PMF, and BLE latency drop-in are in `mkrootfs.sh`; remaining live-only tweaks (e.g. timezone, earlyoom/zram/mpv) to audit | P2 |

## 2. Hardware acceleration

| Feature | Status | Next step | Prio |
|---|---|---|---|
| CPU frequency scaling 480–1392 MHz | done | | |
| CPU boost 1512/1608 MHz | done | Unlocked automatically by `hy320f-cpufreq` once `thermal_zone0` is active (`boost=1`, `max_freq=1608000`, verified 2026-11-25, kernel `#6`) | |
| GPU (Mali-G31, Panfrost) for the desktop | done | Fixed at 600 MHz | |
| GPU frequency scaling | open | Switching the P0 divider at runtime hung the SoC; check glitch-free divider/mux scaling with `PLL_GPU` pinned at 600 MHz (see §11) | P3 |
| Hardware vblank (display interrupt) | done | SPI 112, `d8fb3c2` | |
| Hardware video decode (VE3: H.264/HEVC/VP9) | partial | H.264 + 8-bit & 10-bit Main10 HEVC (to 8-bit NV12) decode in hardware via mainline Cedrus + custom FFmpeg `v4l2-request` in Kodi (`videoplayer.useprimedecoder` on; 1080p Main10 Jellyfin 0 drops). Open: 4K Main10 skips at 400 MHz (needs VE regulator + 576 MHz), VP9, and VA-API (`libva-v4l2-request`) for `mpv`/browsers ([ve.md](ve.md), [ve3-regs.md](ve3-regs.md)) | P1 |
| HDR10 -> SDR tone mapping | partial | Fixed reference passed bounded Main10 copy/direct scanout and UI restore on #110 (8-bit NV12). Opt-in `mpv` BT.2390 1D LUT passed gray/color readback on Mali-G31 and cut 1080p output pass from 204.5 to 119.3 ms (still above 24 fps budget). Needs coherent statistics, calibration, and normal Kodi integration ([hdr-reference.md](hdr-reference.md)) | P1 |
| Video overlay plane (scanout of decoded frames without the GPU) | partial | Native NV12 plane plus 1080p HEVC staged/direct DMA-BUF scanout and RGB restoration tested on #94; real-time flip synchronization remains ([svp-video.md](svp-video.md)) | P2 |

## 3. Display and optics

| Feature | Status | Next step | Prio |
|---|---|---|---|
| 1920×1080 at 60 Hz, KMS driver | done | Takes over the boot loader's pipeline (`h726-afbd.c`) | |
| Keystone correction | done | Hardware KSC block (`0x05900000`) driven live by `hy320f-keystone` + open `ksc-lut.c` (verified against `libksc`), wired to RustTV Settings → Projector → Keystone (2026-11-20, [keystone.md](keystone.md)). Converting `/dev/mem` tool to a kernel driver is tracked in §11 | |
| Zoom / image size | open | Same KSC/scaler path as keystone (`ksc-lut.c` corners shrink not implemented yet) | P2 |
| Focus (motor) | done | `hy320f-focus` daemon drives 4-phase stepper (`PH13/18/6/7`, end-stop `PH14`) from remote focus keys and RustTV Settings (2026-11-20). Moving off `/dev/mem` to pinctrl/GPIO is tracked in §11 | |
| Auto focus / auto keystone | open | Depends on sensors/camera if fitted | P3 |
| LED / light-source brightness, eco mode | open | Find the LED driver control (PWM/I2C) used by vendor `tvpanel.ko`; `wlr-gamma-control` fallback possible | P2 |
| Picture settings (brightness, contrast, colour, flip/ceiling mount) | open | AFBD vmirror bit seen in `vs-osd`; rest in vendor display modules | P2 |
| Display off / on without reboot | open | Pipeline currently cannot be switched off | P2 |
| HDMI input, low latency | partial | Works on hardware via stock register replay + kernel NSI priorities (`sun50i-h726-nsi.c`, fixes 8-bit flashes) + fast native Wayland viewer (`hdmi-view.c`, `hdmid.py`, RX recovery) + RustTV top-right menu entry (2026-11-20..23, [hdmi-input.md](hdmi-input.md), [hdmi-keystone-ui.md](hdmi-keystone-ui.md)). Offline MCU/RX/capture modules pass thousands of native comparisons; full V4L2 driver replacing replay is tracked in §11 | P2 |
| HDMI input audio | open | Needs Trident/VS MSP DSP (`0x0640xxxx`) capture/bridge; see [audio.md](audio.md) and §11 | P2 |

## 4. Sound

| Feature | Status | Next step | Prio |
|---|---|---|---|
| Internal speaker (codec + amplifier) | done | `sun4i-codec` H726 patch (`0x340` output stage, `PL2` PA), `usb0-vbus` (`PL3`) regulator, PipeWire + WirePlumber soft-mixer (`50-hy320f-soft-mixer.conf` prevents mute DMA stall); confirmed audible in Kodi (2026-11-21..23, [audio.md](audio.md)) | |
| Volume keys | done | Wired via `labwc` → `rusttv-launcher-linux --volume` + WirePlumber soft-mixer | |
| Bluetooth speakers / headphones | open | BT works; test A2DP via PipeWire | P2 |
| Audio out jack | open | Check what the hardware has | P3 |

## 5. Power, thermal, system

| Feature | Status | Next step | Prio |
|---|---|---|---|
| Thermal sensor | done | Mainline `sun8i-thermal` (`allwinner,sun50i-h726-ths`) + `sun50i-h6-sid` calibration (`THS_CDATA=0x07F307E8`); `cpu-thermal` (80 °C passive / 110 °C crit) and `gpu-thermal` (85 °C / 110 °C) verified on hardware (2026-11-25, kernel `#6`) | |
| Fan control | open | Find fan control (PWM/GPIO), tie to temperature | P2 |
| Power key & clean power-off | done | Remote Power key opens RustTV full-screen power menu; `sun50i-h726-fake-poweroff.c` writes `2` to RTC GPR2 (`0x07090108`) and resets into stock U-Boot standby, waking cleanly via power button (`PL4`) or IR Power key (2026-11-22, [poweroff.md](poweroff.md)) | |
| Suspend / wake by remote | open | Real Linux suspend-to-RAM + BT wake (fake power-off + IR/button wake already works) | P3 |
| Time zone | open | System runs on `Etc/UTC` (NTP sync works, no RTC): set `Europe/Berlin` in `mkrootfs.sh` and live | P1 |

## 6. Input and controls

| Feature | Status | Next step | Prio |
|---|---|---|---|
| IR remote (arrows, OK, Back, Home, Menu, focus, volume, power) | done | Keymap `config/hy320f-ir.toml` + `rc-hy320f.c` | |
| Bluetooth remote incl. air mouse | done | Paired via BlueZ; `Latency=0` drop-in cuts post-boot encryption stall from 2.35 s to 189 ms ([remote.md](remote.md)) | |
| Remote: Home, Menu, focus, volume, power keys mapped to actions | done | Short Home = Home, held Home = app overlay (`hy320f-homekey` with safe `EVIOCGKEY` grab), focus/volume/power all wired | |
| On-screen keyboard | done | System-wide `input-method-v2` + virtual keyboard in RustTV/labwc, passes through real/phone keyboard typing | |
| Phone remote (KDE Connect) | done | `rusttv-portal` (`xdg-desktop-portal` + `reis` libei server with `reis-null-name.patch`) on `labwc` | |
| Game controllers in UI | partial | `evdev` gamepad navigation in RustTV + non-game apps; real-pad and "app in front" gate testing open | P1 |

## 7. Fluid OS navigation

| Feature | Status | Next step | Prio |
|---|---|---|---|
| `labwc` + RustTV TV interface | done | Replaced Plasma Bigscreen (2026-11-16); includes air-mouse, Effects Full/Reduced, per-app UI scaling, top-right quick panels | |
| Key press to screen response | partial | ~42 → 48 fps scrolling in RustTV with Reduced effects; Mali-G31 Skia shading is the bottleneck | P1 |
| Memory: 1 GB with unswappable GPU/CMA buffers | partial | Audit fbdev 8 MB CMA (`fbdev_emulation=0`) and Slint/Skia ~25 MB MSAA/depth buffer ([backlog.md](backlog.md)) | P1 |
| App start times | partial | CPU-bound; measure after memory trims | P1 |
| Startup time to the home screen | partial | Trim services; root on faster storage | P2 |

## 8. Network and connectivity

| Feature | Status | Next step | Prio |
|---|---|---|---|
| Wi-Fi (AIC8800) | done | Includes `aic8800-akm-suites.patch` + PMF off for WPA2/WPA3 802.11r mesh networks (2026-11-17) | |
| Bluetooth controller | done | UART1 AFCE patch (`linux-8250-dw-h726-afce.patch`); coexistence & reset polish tracked in §11 | |
| USB Ethernet through the hub | done | Flow control off (`linux-ax88179-no-flowctl.patch`) to protect the router | |
| Screen mirroring (Miracast / AirPlay / DLNA) | open | Try UxPlay, a DLNA renderer in Kodi | P2 |

## 9. Applications

| Need | Status | Candidate | Prio |
|---|---|---|---|
| Media centre, local and network files | done | Kodi 21 (Estuary skin, Cedrus hardware decode for 8-bit & 10-bit HEVC/H.264) | |
| Video player | done | `mpv` with `profile=fast` (opt-in BT.2390 LUT for HDR10) | |
| YouTube | partial | Cobalt 25 (YouTube TV) with Cedrus H.264 decode, 1080p60 since 2026-11-29 (was capped at 30 fps, so 60 fps videos fell to 720p). Renders at 1920x1080 since 2026-11-29 (was 1280x720, which showed 1080p video at 720p sharpness): Dropped frames at 1080p60 (`HY320F_VIDEO_STATS=1` logs decoded/shown fps): Cobalt caps its "Dropping frame" log at 31 per playback, so the real rate was ~15/s (shown ~42 of 58). Causes fixed 2026-11-29: the decoder took one input frame at a time (queue empty on ~25 % of draws; now up to 4 in flight, 12 cached), the on-screen frame's V4L2 buffer was reused under load (back-and-forth stutter with the pause overlay), and AIC8800 debug logging (~80 lines/s, journald ~25 % CPU). Now 60 fps decoded, every draw shows a new frame, ~5 drops/s left: Cobalt draws only 50-58 times/s (gaps up to ~50 ms), the same at 720p and with the CPU at full speed, so not raster size or CPU clock; open. No VP9/AV1 hardware decode, so no 1440p/4K | P1 |
| Streaming services (Netflix, Prime, Disney+) | open | Need Widevine DRM; little hope on Linux arm64 | P3 |
| Web browser usable with the remote | partial | Falkon installed; test usability with air-mouse/remote | P2 |
| App store usable with the remote | open | Discover + Flathub (air mouse); curated Flatpak page in RustTV-linux later | P2 |
| Music / radio / podcasts | open | Kodi add-ons / Music Assistant | P3 |
| File manager, settings | done | Dolphin + RustTV built-in Settings (Wi-Fi, Bluetooth, Audio, Focus, Keystone, Effects, Power/Dual-boot) | |

## 10. Gaming and native rebuilds

Native rebuilds/decompilations are the first gaming priority. Detailed
candidates, build gates and acceptance criteria: [gaming vision](gaming.md).

| Feature | Status | Next step | Prio |
| --- | --- | --- | --- |
| ARM64 native rebuilds/decompilations | open | Validate Mario 64, Sonic/RSDK and Zelda candidates per title; pin revisions, audit graphics APIs and build dependencies | P1 |
| First playable native title | open | Controller, sound, saves, original-rate frame pacing and sustained memory/thermal validation | P1 |
| Gaming launcher and return to desktop | open | Controller-driven Games entry and clean focus/input restoration | P2 |
| Wired and Bluetooth gamepads | open | Mappings, hot-plug, dead zones, reconnect and measured button-to-photon latency | P1 |
| Retro emulation | open | Baseline 2D/handheld/PS1 test targets; assess heavier systems individually | P2 |
| Native PC/engine ports | open | Selected Doom/Quake/SDL-style applications using the same qualification process | P2 |
| Gaming display path | open | Start with SDR/Panfrost and simple scaling; compare compositor/exclusive presentation after synchronization is proven | P1 |
| Performance profiles | open | Per-game frame-time, RSS/GPU memory, swap and sustained-load records; enhancements only with measured headroom | P2 |

## 11. Mainline-style H726 driver cleanup & H713 cross-pollination (2026-11-25)

Tracked from the review of `well0nez/allwinner-h713-linux` (keeping the stock boot chain and A/B dual-boot; no H713 merge).

### Tier 1 — Easy (high cleanup payoff)

| Feature | Status | Next step | Prio |
| --- | --- | --- | --- |
| Main PIO pinctrl (`pinctrl-sun50i-h726.c`) | done | Verified on hardware (2026-11-25, kernel `#4`): `2000000.pinctrl` initialized, `/dev/gpiochip0`+`1` up, `mmc1` (`PG0-5` mux 4) and `uart1` (`PG6-9` mux 2) kernel-muxed, Wi-Fi/BT/focus all working. Follow-up: migrate `hy320f-focus` to `libgpiod` | |
| Thermal sensor (`sun8i-thermal` for H726 THS `0x07070400`) | done | Verified on hardware (2026-11-25, kernel `#6`): `sun8i-thermal` + `sun50i-h6-sid` (`THS_CDATA=0x07F307E8`), `cpu-thermal` 65.9 °C + `gpu-thermal` 64.7 °C, `cpufreq-cpu0` cooling active, CPU boost unlocked to 1512/1608 MHz | |
| KSC keystone kernel driver (`sun50i-h726-ksc.c`) | done | Verified on hardware (2026-11-25, kernel `#4`): `/dev/hy320f-ksc` active with DMA-coherent LUT banks (`0x65080000`/`0x650c0000`), `hy320f-keystone apply` succeeded and `R_LUT` read back `0x650C0000` | |
| `schedutil` CPU tuning under Panfrost | done | Verified on hardware (2026-11-25, kernel `#4`): `hy320f-cpufreq.service` sets `rate_limit_us=20000` and `sched_util_clamp_min_rt_default=0` (`CONFIG_UCLAMP_TASK=y`) | |
| GPU DVFS without PLL relock | open | Check if H726 `GPU_CORE_CLK_REG` supports glitch-free divider/mux scaling with `PLL_GPU` pinned at 600 MHz (ref `allwinner-h713-linux` `0268`/`0269`) | P3 |
| AIC8800 / BlueZ coexistence & polish | partial | Verified on hardware (2026-11-25): `config/bluetooth/main.conf` (`96/16` LE scan) and `btup` retry + post-exit `HCI_Reset` active (`hci0 UP RUNNING` on try 1). `default_ccode` & stale-bond recovery still open | P2 |

### Tier 2 — Medium

| Feature | Status | Next step | Prio |
| --- | --- | --- | --- |
| HDMI-in audio (Trident/VS MSP DSP `0x0640xxxx`) | open | Adapt `allwinner-h713-linux` `0137`/`0176` MSP mailbox, patch loader, and routing graph to H726 `0x0640xxxx` + TVFE clocks/resets and PipeWire/ALSA bridge ([audio.md](audio.md)) | P2 |
| Full V4L2 HDMI-RX driver | open | Wire existing verified `h726-hdmi-mcu` / `h726-rx-*` / `h726-cap-*` headers into a `v4l2_device` + `vb2` DMA-BUF capture queue, replacing register replay | P2 |
| Cedrus hardening, VP9 & `libva-v4l2-request` | open | Port cstenger's Cedrus fixes (`0271`–`0298`, `0308`–`0309`: VP9, codec-switch reset, damaged-HEVC IOMMU recovery) and add `libva-v4l2-request` so `mpv`, GStreamer, and browsers get HW decode | P2 |
| RTC (`sun6i-rtc`) 32 kHz DCXO & USB host hot-plug | open | Check `0320`-style 24 MHz crystal clock source on H726 RTC (`0x07090000`); debug `musb` host hot-plug after role switch | P3 |
| Slim Panfrost-only Mesa build | open | Optional cross-built Panfrost-only Mesa (~15 MiB vs. Debian's 187 MiB, no LLVM/X11) to shrink the rootfs image (ref `allwinner-h713-linux` `rootfs/mesa/`) | P3 |

### Optional upstream contributions to `well0nez/allwinner-h713-linux`

| Item | Status | Notes | Prio |
| --- | --- | --- | --- |
| `aic8800-akm-suites.patch` + PMF off | open | Fixes WPA2/WPA3 802.11r mesh association failures (status 53/54) on `radxa-pkg/aic8800` | P3 |
| BLE remote `Latency=0` drop-in | open | Cuts post-boot BLE encryption stall from ~2.35 s to ~189 ms | P3 |
| HY320 vs. HY320F (`0x1911`) guard/note | open | Document in `boards/hy320/` / `h713-install identify` that HY320F is H726 (`0x1911`), not H713 | P3 |
| RustTV + `rusttv-portal` optional profile | open | After upstream RustTV PR & GPLv3 licensing are settled; candidate for `--profile rusttv` inside H713's `labwc` client | P3 |
