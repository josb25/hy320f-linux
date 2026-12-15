# Installing Mainline Linux on the Magcubic HY320F

This guide walks through building and installing **64-bit Mainline Linux (Debian + RustTV)** on a Magcubic HY320F projector **without modifying stock Android**.

> **Different H726 projector (e.g. Magcubic M800)?** Do not flash HY320F images directly — follow **[docs/porting.md](docs/porting.md)** first to inspect your stock DTB, memory map, and GPIOs and adapt the build for your board.

## How dual-boot safety works

The HY320F uses Android A/B boot slots on its internal eMMC:
- **Slot A** holds your unmodified stock Android firmware. **We never write to slot A.**
- **Slot B** holds the mainline Linux kernel (`boot_b`, `vendor_boot_b`, `init_boot_b`).
- The **Debian root filesystem** lives as a single file (`hy320f/rootfs.img`) on an exFAT USB drive or SD card plugged into the USB-A port. The internal eMMC is mounted **read-only** by the initramfs.
- If Linux fails to boot completely, U-Boot automatically decrements slot B's retry counter and falls back to stock Android on slot A.

---

## Requirements

### Hardware
- **Magcubic HY320F** projector (Allwinner H726 / `sun50iw15p1`, 1 GiB RAM)
- **USB-A to USB-A data cable** (for one-time `adb` / `fastbootd` flashing from your PC)
- **USB flash drive or USB SD-card reader** (≥ 8 GB, formatted **exFAT**)
- Optional: a USB hub if you want to plug in a keyboard, Ethernet adapter, or game controller alongside the USB drive

### Build host
- An **x86_64 Debian 13 (trixie) or Ubuntu 24.04+** machine, or **WSL2** on Windows
- ~15 GB free disk space
- `adb` and `fastboot` (Android Platform Tools) on the machine you'll connect to the projector

---

## Step 1 — Install host build dependencies

On your Debian/Ubuntu Linux host or WSL2 distro:

```bash
sudo dpkg --add-architecture arm64
sudo apt-get update
sudo apt-get install -y \
  git wget curl python3 xz-utils bc flex bison libssl-dev libelf-dev cpio \
  gcc-aarch64-linux-gnu g++-aarch64-linux-gnu pkg-config clang \
  mmdebstrap qemu-user-static binfmt-support e2fsprogs mkbootimg \
  libdrm-dev:arm64 libudev-dev:arm64 libdav1d-dev:arm64 \
  zlib1g-dev:arm64 libbz2-dev:arm64 liblzma-dev:arm64 \
  libfontconfig1-dev:arm64 libfreetype-dev:arm64 libwayland-dev:arm64 \
  libwayland-bin wayland-protocols \
  libxkbcommon-dev:arm64 libdbus-1-dev:arm64 \
  libgl1-mesa-dev:arm64 libegl1-mesa-dev:arm64
```

Install Rust (if you want to build the RustTV launcher from source):

```bash
curl --proto '=https' --tlsv1.2 -sSf https://sh.rustup.rs | sh
rustup target add aarch64-unknown-linux-gnu
```

*(Note: if you run `sudo ./tools/build-all.sh`, make sure `cargo` is on root's `PATH`, e.g. `sudo env "PATH=$HOME/.cargo/bin:$PATH" ./tools/build-all.sh`.)*

---

## Step 2 — Build kernel, launcher, and rootfs

Clone this repository and run the turnkey build script:

```bash
git clone https://github.com/josb25/hy320f-linux.git
cd hy320f-linux

# Recommended: pass your SSH public key, locale, and Wi-Fi country code
sudo env "PATH=$HOME/.cargo/bin:$PATH" \
  SSH_PUBKEY="$HOME/.ssh/id_ed25519.pub" \
  LOCALE="en_US.UTF-8" \
  WIFI_COUNTRY="US" \
  ./tools/build-all.sh
```

Or run the stages individually if you prefer:
1. `USBCON=1 ./kernel/build.sh` → builds `out/usbcon/Image`, `sun50i-h726-hy320f.dtb`, `modules.tar`
2. `OUT=./out/usbcon ./tools/pack.sh` → packs `boot-hy320f-arm64.img`, `vendor_boot-hy320f-arm64.img`, `init_boot-hy320f-arm64.img`
3. `./tools/vaapi/build.sh` → builds the `libva-v4l2-request` VA-API driver for Cedrus hardware decoding (stock Debian FFmpeg)
4. `./tools/build-rusttv.sh` → cross-builds `rusttv-launcher-linux`, `rusttv-portal`, and themes into `out/rusttv/`
5. `sudo VARIANT=rusttv ./tools/mkrootfs.sh` → creates `out/rootfs/rootfs.img` (6 GB ext4 image)

---

## Step 3 — Prepare the USB drive

1. Format your USB drive or SD card as **exFAT** (FAT32 cannot hold the 6 GB `rootfs.img`).
2. Create a folder named `hy320f` at the root of the drive.
3. Copy `out/rootfs/rootfs.img` into `<USB drive>/hy320f/rootfs.img`.

---

> **Without a PC cable (experimental):** the stock U-Boot can install slot B
> itself from a FAT32 stick: `python tools/mkstick.py G:` writes such a stick. See
> [docs/stick-install.md](docs/stick-install.md); the mechanism is proven on
> hardware, but the full install has not been run end to end yet.

## Step 4 — Flash slot B via `fastbootd` (non-destructive)

1. On the HY320F in stock Android, enable **Developer Options → USB Debugging**.
2. Connect your PC to the projector's USB-A port using a **USB-A to USB-A** cable.
3. Verify `adb` sees the device and reboot into `fastbootd`:

```bash
adb devices
adb reboot fastboot
```

4. Confirm `fastboot` sees the device and that stock Android is on **slot A**:

```bash
fastboot devices
fastboot getvar current-slot
# Expected: current-slot: a
```

> **Stop here** if `current-slot` is not `a`! Never overwrite the slot that holds your working stock Android.

5. Flash the Linux kernel images to **slot B** and activate slot B:

```bash
fastboot flash boot_b out/usbcon/boot-hy320f-arm64.img
fastboot flash vendor_boot_b out/usbcon/vendor_boot-hy320f-arm64.img
fastboot flash init_boot_b out/usbcon/init_boot-hy320f-arm64.img
fastboot set_active b
```

6. **Unplug the USB-A PC cable**, plug in your **exFAT USB drive** (with `hy320f/rootfs.img`), and reboot:

```bash
# Either power-cycle the projector, or run before unplugging:
fastboot reboot
```

*(When powered on without a PC attached, the initramfs waits ~20 s for a USB serial console, then switches the USB port to host mode, mounts `hy320f/rootfs.img`, and boots into Debian + RustTV.)*

---

## Step 5 — Cable-free dual boot (`linux-switch.apk`)

To switch between Android and Linux from the remote without a PC:

- **Linux → Android:** In RustTV, press the Power key (or open the Power menu) and select **Restart into Android**.
- **Android → Linux:** Build and install the tiny `linux-switch` app on stock Android:

```bash
# Requires Android SDK build-tools and a JDK
./android/linux-switch/build.sh
adb install android/linux-switch/linux-switch.apk
```

A **Linux** tile will appear in Android's app launcher. Selecting it switches the active boot slot back to B and reboots into Linux.

---

## Step 6 — First boot & configuration

- **Wi-Fi & Bluetooth:** Open **Settings → Network** or **Settings → Devices** in RustTV. The Bluetooth pairing agent accepts gamepads and headsets without a PIN.
- **Stock IR & BLE remote:** Works out of the box (Home short-press = Home, Home long-press = app switcher overlay, Focus +/- keys = motorized lens focus).
- **Keystone & Lens Focus:** Available in **Settings → Projector** and in the side menu over apps.
- **Themes & Skins:** Pre-installed in `/home/tv/.config/rusttv/themes/` and selectable in **Settings → Appearance**.
- **SSH access:** `ssh root@hy320f` (or the projector's DHCP IP) using the key you passed in `SSH_PUBKEY`.

---

## Optional: HDMI-in receiver & audio setup

The HDMI input viewer (`hy320f-hdmi`) and daemon (`hy320f-hdmi.service`) are installed automatically, but the hardware receiver currently replays stock register snapshots stored in `/var/lib/hy320f/hdmi-ref` (which are extracted from your own device and not redistributed in this repo). Without those snapshots, everything else works normally and HDMI shows as unavailable. See [docs/hdmi-input.md](docs/hdmi-input.md) for capture details.

For **HDMI-in audio** out of the built-in speaker (`sun50i-h726-msp` DSP → `sun4i-codec` `INTER_I2S`), extract the 2896-byte MSP DSP patch from your own stock Android `/vendor/lib/libhalsound.so` and place it at `/lib/firmware/h726/msp-patch.bin` on the Linux rootfs:

```bash
# On Android (ADB) or from your own stock vendor backup:
# Pull /vendor/lib/libhalsound.so, then extract the 8-block MSPM patch (2896 bytes at offset 0x166a8):
dd if=libhalsound.so of=msp-patch.bin bs=1 skip=$((0x166a8)) count=2896
# Copy to the projector:
sudo install -Dm644 msp-patch.bin /lib/firmware/h726/msp-patch.bin
```

Once `/lib/firmware/h726/msp-patch.bin` is present, `hy320f-hdmi.service` automatically advertises LPCM 48 kHz audio in the HDMI EDID, loads `sun50i-h726-msp`, switches the codec `DAC Source` to `I2S` while HDMI is shown, and restores `APB` for normal PipeWire/Kodi playback when you exit HDMI.

---

## Optional: Immutable rootfs (EROFS + overlayfs)

By default, `tools/build-all.sh` builds a writable ext4 `rootfs.img`. You can also build or convert to an **immutable read-only EROFS (zstd) rootfs** paired with a persistent writable `state.img` overlay:

```bash
# Build immutable directly:
sudo IMMUTABLE=1 ./tools/build-all.sh

# Or convert an existing rootfs.img:
sudo ./tools/mkimmutable.sh out/rootfs/rootfs.img out/immutable
```

Copy both `rootfs.erofs` and `state.img` into `<USB drive>/hy320f/`. The initramfs automatically prefers `rootfs.erofs` (or `rootfs.sqsh`) + `state.img` over `rootfs.img`, and falls back cleanly to a volatile `tmpfs` overlay if `state.img` is absent.

On the projector, use `hy320f-system` to manage the immutable OS:
- `hy320f-system status` — show active root mode, image sizes, and overlay usage.
- `sudo hy320f-system stage /path/to/rootfs.erofs` — stage an atomic OS update (`rootfs.erofs.next`, promoted on reboot with automatic rollback to `.prev` if invalid).
- `sudo hy320f-system rollback` — revert to the previous `.prev` image on next boot.
- `sudo hy320f-system factory-reset --reboot` — wipe the overlay state on next boot and return to a clean image.

---

## Recovery / Returning to stock Android

- **From Linux:** Power menu → **Restart into Android**, or over SSH: `sudo hy320f-bootslot android --reboot`.
- **Automatic fallback:** If Linux fails to boot cleanly within 60 seconds (`hy320f-boot-ok.timer`), U-Boot counts down slot B's boot tries and automatically falls back to stock Android on slot A.
- **Via PC (`fastbootd`):** Reboot into `fastbootd` and run `fastboot set_active a && fastboot reboot`.

### Last-resort fallback: Allwinner PhoenixSuit (FEL mode)

Because slot A is never modified by this install, you should not need a full firmware restore. However, if you ever end up with an unbootable device or broken `fastbootd`, the H726's immutable Boot ROM (**FEL mode**) can always restore the projector to factory stock using **Allwinner PhoenixSuit**:

1. **Obtain the stock firmware `.img`** for the Magcubic HY320F (not redistributed in this repo — request it from Magcubic support or back up your unit beforehand).
2. **Install PhoenixSuit** (Windows) along with its bundled Allwinner USB FEL driver.
   - *Driver note:* PhoenixSuit requires Allwinner's own USB driver. If you previously bound WinUSB to `1F3A:EFE8` via Zadig, uninstall that driver in Device Manager first.
3. **Load the firmware** in PhoenixSuit (**Firmware** tab → select the stock `.img` file).
4. **Enter FEL mode** (USB ID `1F3A:EFE8`, H726 SoC ID `0x1911`):
   - If ADB is still reachable: run `adb reboot efex`.
   - If Android cannot boot: disconnect power, connect the **USB-A to USB-A** cable to your PC, hold the projector's physical **Reset** button while reconnecting power (the screen stays dark and the PC detects `1F3A:EFE8`).
5. **Confirm the flash prompt** in PhoenixSuit and wait for it to reach 100% and reboot into stock Android on slot A.

> **Notes from hardware testing:**
> - **Treat as a factory reset:** PhoenixSuit wipes `userdata` even when selecting "Update / Normal" mode.
> - **VM / USB passthrough:** Bare-metal Windows is most reliable. If running PhoenixSuit inside a VM via USB/IP, use low-latency mode rather than zero-copy receive mode (zero-copy can stall mid-flash).

