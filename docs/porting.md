# Porting to Other Allwinner H726 Projectors (e.g. Magcubic M800)

This repository is built and tested on the **Magcubic HY320F**, which uses the **Allwinner H726 (`sun50iw15p1`)** SoC. Because most of the stack is SoC-level rather than board-specific, it is a strong starting point for other H726 projectors (such as the **Magcubic M800** or similar 1080p/720p H726 units).

> **Important:** Do **not** flash HY320F images directly onto another projector without checking its boot slot layout, DTB, memory map, and display pipeline first. Always keep stock Android untouched on **slot A** and work on **slot B**.

---

## What transfers as-is vs. what you need to adapt

### SoC-level (reusable across H726 boards)
- **AArch64 boot handoff** through stock `boot0 → BL31 → U-Boot` via the `vendor_boot` `arm64` board-name trick ([docs/aarch64-boot.md](aarch64-boot.md))
- **Core H726 drivers:** CCU, pinctrl, thermal (THS), CPUFreq/DVFS, Mali-G31 GPU (Panfrost), Cedrus V4L2-request video decode, KSC hardware keystone, USB host/gadget handoff, internal audio codec + DMA, and RTC poweroff
- **Display takeover (`h726-afbd`):** Takes over the display pipeline already initialized by stock U-Boot and reads live timing from the LVDS `buf` registers ([docs/display-driver.md](display-driver.md)) — no panel init sequence required if your board uses the H726 LVDS path
- **Userspace:** Debian arm64 rootfs, `labwc` Wayland compositor, PipeWire/WirePlumber, Cedrus FFmpeg, Kodi, Cobalt/YouTube TV, and RustTV

### Board-specific (what you will adapt)
- **Device tree:** RAM size (e.g. 2 GiB on M800 vs. 1 GiB on HY320F), U-Boot `fastlogo` framebuffer address, and board GPIOs
- **Wi-Fi / Bluetooth:** Chipset driver (if not AIC8800D80) and `WL_REG_ON` / `BT_RST` / SDIO pins
- **Motorized lens focus:** Stepper phase GPIOs and end-stop pin
- **IR / BLE remote:** IR keymap scancodes
- **Speaker amplifier / headphone jack:** Amp-enable GPIO and routing
- **Camera-based auto-focus / auto-keystone (if present):** Stock Android uses a front camera and proprietary vision stack for automatic focus, keystone, and obstacle avoidance. On Linux, expect **manual motorized focus** + **4-corner hardware keystone (KSC)** + accelerometer tilt (if an I2C accelerometer like `sc7a20` is present), unless you also bring up the camera sensor.
- **HDMI-in (optional):** Requires register snapshots and the MSP audio DSP patch extracted from your own device's stock Android firmware.

---

## Step 1 — 10-minute hardware survey over ADB (read-only)

Before building or flashing anything, enable **Developer Options → USB Debugging** in stock Android, connect a **USB-A to USB-A** cable, and collect your board's baseline info:

```bash
# 1. Confirm SoC, Android version, and A/B slot layout
adb shell getprop ro.hardware
adb shell getprop ro.board.platform
adb shell getprop ro.build.ab_update
adb shell getprop ro.boot.slot_suffix
# Expected: sun50iw15p1, ab_update=true, slot_suffix=_a

# 2. Check loaded vendor kernel modules (Wi-Fi/BT chip, display path, camera, audio)
adb shell lsmod

# 3. Check RAM and memory map
adb shell cat /proc/meminfo | head -n 5
adb shell cat /proc/iomem

# 4. Dump the live device tree (or pull vendor_boot_a / dtbo_a if root/FEL is available)
adb shell "dtc -I fs /proc/device-tree 2>/dev/null" > stock-board.dts
# If dtc is not on the device, pull the raw FDT blob if readable:
adb pull /sys/firmware/fdt stock-board.dtb
```

Also verify `fastbootd` access (non-destructive):

```bash
adb reboot fastboot
fastboot devices
fastboot getvar current-slot
# Confirm current-slot is 'a', then reboot back to Android:
fastboot reboot
```

> **Recovery check:** Before flashing slot B for the first time, make sure you can either obtain your unit's stock PhoenixSuit `.img` or back up your partitions, and verify FEL mode (`1F3A:EFE8`) works as a last-resort safety net (see [INSTALL.md](../INSTALL.md#last-resort-fallback-allwinner-phoenixsuit-fel-mode)).

---

## Step 2 — Diff your stock DTS against the HY320F

Decompile your `stock-board.dtb` (`dtc -I dtb -O dts stock-board.dtb -o stock-board.dts`) and compare it against `kernel/dts/sun50i-h726-hy320f.dts`. Look specifically for these nodes:

| Subsystem | What to search in your stock DTS | Where to adapt in this repo |
|---|---|---|
| **RAM & U-Boot logo** | `memory@`, `reserved-memory`, `fastlogo` | `kernel/dts/sun50i-h726-hy320f.dts` (`memory@40000000`, `chosen/framebuffer@...`, `reserved-memory`) |
| **Display path** | `lvds0`, `panel0`, `tvdisp`, `ksc` | Confirm LVDS + resolution/timing matches; `h726-afbd` reads live timing from LVDS `buf` |
| **Wi-Fi / Bluetooth** | `sdmmc@4021000` (`sdc1`), `rfkill`, `wlan_regon`, `bt_rst`, `lsmod` | `kernel/dts/...`, `tools/wifiup` (PIO mux & `WL_REG_ON`/`BT_RST`), and kernel Wi-Fi driver if not AIC8800D80 |
| **Audio amp / jack** | `codec@2030000`, `pa-gpios` / speaker enable pin | `kernel/dts/...` (HY320F uses `PL2` for speaker amp enable) |
| **Motorized focus** | `motor_ctr` / `motor-control`, `limiter-up` | `tools/hy320f-focus.c` (phase GPIOs, half-step sequence, end-stop GPIO) |
| **IR receiver** | `s_ir_rx` / `ir@7040000` pin & `cir_param` | `kernel/dts/...` and `config/hy320f-ir.toml` |
| **Accelerometer** | `sc7a20` or other I2C G-sensor under `twi` | `kernel/dts/...` (used for auto-keystone tilt) |
| **USB ports** | `usbc0`, `ehci0`, `ohci0`, `ehci1`, `ohci1` | `kernel/dts/...` and `kernel/initramfs/init` |
| **PMIC / CPUFreq** | `dcdc2` / CPU regulator & OPP table | `kernel/dts/...` (`cpu_opp_table`, `cpu-supply`) |

---

## Step 3 — Create a board DTS and verify first boot on Slot B

1. **Copy the HY320F DTS** as a starting point, e.g.:
   ```bash
   cp kernel/dts/sun50i-h726-hy320f.dts kernel/dts/sun50i-h726-<board>.dts
   ```
2. **Update the essentials for first boot:**
   - `model` and `compatible`
   - `memory@40000000` (e.g. `<0x0 0x40000000 0x0 0x80000000>` for 2 GiB — note U-Boot also applies memory fixups, and CMA/scanout buffers stay below 4 GiB)
   - `chosen/framebuffer@...` and `reserved-memory` if your stock `fastlogo` buffer sits at a different address (especially likely on 2 GiB units)
   - Verify your `vendor_boot` partition header and load addresses match `tools/pack.sh` (header version 4, `board` containing `arm64`, `kernel_addr = 0x42000000`, `dtb_addr = 0x44000000`).
3. **Point `kernel/build.sh` and `tools/pack.sh`** at your new DTB, build with `USBCON=1`, and flash **only slot B** (`boot_b`, `vendor_boot_b`, `init_boot_b`).
4. **Keep the USB-A PC cable plugged in on first boot:**
   - In `USBCON=1` mode, the initramfs exposes a USB serial gadget console for ~20 seconds before switching the USB port to host mode. Use that console to inspect `dmesg`, verify display scanout, and debug any missing peripherals.
   - If the kernel hangs or panics, U-Boot's slot-B retry counter automatically falls back to stock Android on slot A.

---

## Step 4 — Bring up board-specific peripherals

Once Debian boots to a shell (or desktop) on your board:

1. **Display & GPU:** Check `dmesg | grep -E "h726|afbd|panfrost|ksc"` and verify `kmscube` / `labwc` renders cleanly at your panel's native resolution.
2. **Wi-Fi & Bluetooth:**
   - If `lsmod` on Android showed `aic8800*`, update the `WL_REG_ON` / `BT_RST` / SDIO pins in `tools/wifiup` to match your stock DTS.
   - If your board uses a different Wi-Fi/BT chip, swap the out-of-tree driver in `kernel/build.sh` and firmware in `tools/mkrootfs.sh`.
3. **Motorized lens focus:**
   - Update the 4 phase GPIOs and end-stop GPIO in `tools/hy320f-focus.c` from your stock `motor_ctr` DT node.
   - Test with small step counts first (`hy320f-focus move 50`) and confirm `hy320f-focus limit` triggers at the end of travel.
4. **IR remote:**
   - Run `ir-keytable -t` on the projector, press every key on your remote, and create your own keymap based on `config/hy320f-ir.toml`.
5. **Audio:**
   - Verify the speaker amplifier enable GPIO in your DTS and test `speaker-test -D hw:0,0 -c 2 -r 48000 -f S16_LE`.
   - For MSP DSP audio (and HDMI-in audio), extract `msp-patch.bin` from your own stock `/vendor/lib/libhalsound.so` (note: the byte offset may differ between firmware builds — search for the `MSPM` header rather than assuming the HY320F offset).
6. **HDMI-in (optional):**
   - Follow [docs/hdmi-input.md](hdmi-input.md) to capture register snapshots from your own unit's stock Android into `/var/lib/hy320f/hdmi-ref`.

---

## Contributing a new board

If you get another H726 projector booting and want to share it back:
- Keep `sun50i-h726-hy320f.dts` and existing HY320F defaults working.
- Add your board as a separate DTS (`kernel/dts/sun50i-h726-<board>.dts`) and board config/keymap rather than overwriting HY320F values.
- Never commit proprietary firmware blobs, stock `.img` dumps, `msp-patch.bin`, or raw `hdmi-ref` captures.
