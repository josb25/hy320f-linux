# HY320F Mainline Linux (AArch64)

Mainline **Linux 6.18.62 LTS (arm64)** + **Debian** + **RustTV** for the **Magcubic HY320F** projector (Allwinner H726 / `sun50iw15p1`, 4× Cortex-A53, Mali-G31, 1 GiB RAM).

Runs natively in **64-bit** through the unmodified stock boot chain (`boot0 → BL31 → U-Boot`) on **slot B**, while keeping stock Android untouched on **slot A** for instant dual-boot and recovery.

👉 **Ready to install on an HY320F?** Follow [INSTALL.md](INSTALL.md).
🔧 **Have another Allwinner H726 projector (e.g. Magcubic M800)?** See [docs/porting.md](docs/porting.md) for how to adapt this repo to your hardware without flashing HY320F-specific images blindly.

---

## Hardware Support Status

| Subsystem | Status | Notes |
|---|---|---|
| **AArch64 Mainline Boot (6.18.62)** | Working | Stock U-Boot/BL31 handoff on slot B; slot A Android untouched ([docs/aarch64-boot.md](docs/aarch64-boot.md)) |
| **Dual Boot (Android ↔ Linux)** | Working | Cable-free switching via `linux-switch.apk` and RustTV Power menu ([docs/dual-boot.md](docs/dual-boot.md)) |
| **Display (1080p KMS/DRM)** | Working | `h726-afbd` KMS driver over stock display pipeline ([docs/display-driver.md](docs/display-driver.md)) |
| **GPU (Mali-G31 / Panfrost)** | Working | OpenGL ES 3.1 hardware acceleration via mainline Panfrost ([docs/gpu.md](docs/gpu.md)) |
| **TV Interface (RustTV + labwc)** | Working | Native Wayland launcher with Skia GPU rendering, skins, Wi-Fi/BT/Tailscale/Projector settings |
| **Built-in Speaker Audio** | Working | H726 internal codec + `sun6i-dma` + WirePlumber soft-mixer ([docs/audio.md](docs/audio.md)) |
| **Wi-Fi (AIC8800D80 SDIO)** | Working | Out-of-tree driver ported to 6.18, NetworkManager UI ([docs/wifi.md](docs/wifi.md)) |
| **Bluetooth (AIC8800 UART1)** | Working | Headsets, gamepads, and BLE remotes; pinless pairing agent ([docs/remote.md](docs/remote.md)) |
| **IR & BLE Remote** | Working | Full keymap, short/long Home press, Power menu, air-mouse ([docs/remote.md](docs/remote.md)) |
| **Motorized Lens Focus** | Working | Stepper daemon (`hy320f-focus`) from remote keys & RustTV Settings |
| **Hardware Keystone (KSC)** | Working | 4-corner hardware warp LUT via `/dev/hy320f-ksc` & RustTV Settings ([docs/keystone.md](docs/keystone.md)) |
| **Video Decode (Cedrus VE)** | Working | Mainline V4L2-request H.264 & HEVC (8-bit/10-bit) for Kodi/FFmpeg ([docs/ve.md](docs/ve.md)) |
| **Power Off / Wake** | Working | RTC standby handoff wakes on IR/power button ([docs/poweroff.md](docs/poweroff.md)) |
| **Thermal & CPUFreq** | Working | H726 THS sensor + tuned `schedutil` governor ([docs/cpufreq.md](docs/cpufreq.md)) |
| **USB Host & Hotplug** | Working | Dual-role USB-A (serial gadget with PC, host mode for drives/hubs/Ethernet/controllers) |
| **HDMI Input** | Experimental | Receiver daemon & native Wayland viewer; requires stock register snapshots ([docs/hdmi-input.md](docs/hdmi-input.md)) |

---

## Quick Start

See **[INSTALL.md](INSTALL.md)** for full prerequisites, flashing steps, and recovery instructions.

```bash
# Build kernel, Android v4 boot images, Cedrus FFmpeg, RustTV launcher, and rootfs.img
sudo env "PATH=$HOME/.cargo/bin:$PATH" \
  SSH_PUBKEY="$HOME/.ssh/id_ed25519.pub" \
  ./tools/build-all.sh
```

This produces:
- `out/usbcon/boot-hy320f-arm64.img`, `vendor_boot-hy320f-arm64.img`, `init_boot-hy320f-arm64.img` — flash to **slot B** via `fastbootd`
- `out/rootfs/rootfs.img` — copy to `<USB drive>/hy320f/rootfs.img` on an exFAT USB drive

---

## Repository Layout

- `kernel/` — Linux 6.18.62 build script, H726 device tree, CCU/pinctrl/AFBD/KSC/HDMI/NSI/fake-poweroff drivers, kernel patches, and initramfs
- `config/` — Systemd units, udev/hwdb rules, WirePlumber soft-mixer, labwc compositor config, xdg-desktop-portal config, and RustTV device configs
- `tools/` — Turnkey `build-all.sh`, `build-rusttv.sh`, `pack.sh`, `mkrootfs.sh`, Cedrus `ffmpeg/build.sh`, plus board daemons (`hy320f-focus`, `hy320f-keystone`, `hy320f-hdmi`, `hy320f-bootslot`, `hy320f-irkeys`, `hy320f-homekey`, `hy320f-cpufreq`)
- `android/linux-switch/` — Minimal Android app to reboot from stock Android into Linux (slot B) without a PC
- `docs/` — Architecture notes, bring-up logs, subsystem documentation, and [H726 porting guide](docs/porting.md)

---

## License

Licensed under the **GNU General Public License v2.0** ([LICENSE](LICENSE)), unless individual files specify another SPDX license header (for example, device tree sources dual-licensed under `GPL-2.0-only OR MIT`). No proprietary vendor firmware blobs are redistributed in this repository.
