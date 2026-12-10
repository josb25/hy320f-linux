# First AArch64 boot test (plan, not executed)

Goal: run the mainline arm64 kernel once from slot B, without touching anything
slot A needs to boot Android. Two variants:

| Variant | Build | Needs UART | Signal |
|---|---|---|---|
| **Smoke** | `SMOKE=1 kernel/build.sh` → `out/smoke/` | no | timing: `/init` resets the board 30 s after reaching userspace |
| **Console** | `kernel/build.sh` → `out/` | yes (RX only) | earlycon + busybox shell on ttyS0 |

Nothing here has been run. Every write below is outside the research project's
phase-1 flash policy and needs an explicit go-ahead first.

## Test order: split the variables

| Test | slot B contents | A pass proves |
|---|---|---|
| **1 · ref32** | everything cloned from slot A; only `boot_b` = stock `boot_a` with the reference port's proven 32-bit kernel (`ref32/build.sh` + `tools/pack_ref32.py` → `out/ref32/boot_b-ref32-smoke.img`) | slot-B loop, env/vbmeta clone and the H726 mainline basics work on **this HY320F board** |
| **2 · arm64 smoke** | as below: our `boot_b`, `vendor_boot_b`, `init_boot_b` | the AArch64 handoff and our images |

Test 1 uses the reference port's kernel (hoangphi01/h726-customOS @ `1f92a59`)
unmodified: zImage plus its appended bring-up DTB, earlycon, `nr_cpus=1` and
the decompressor watchdog disarm. The only change is the 30-second smoke reset
added to its `/init`. Its reset goes through PSCI 0.2 `SYSTEM_RESET` (SMC32 to BL31).
Test 1 runs via the stock flow: vendor_boot_b is the stock one (name `arm`), so it
uses the AArch32 jump to `0x40008000` and the zImage runs in place. The packed image
differs from stock `boot_a` only in `[0x1000, 0x26a6a94)`. It reads exactly like
the smoke table below. If test 1 fails and test 2 is never run, the problem is the
board or the loop, not our arm64 work.

## What slot B must contain

Lessons from the H726 reference port (`re/uboot-console.md`, `DIARY.md`) plus the
stock env dump (`E:\HY320F-analysis\2026-11-06\boot-chain\partitions\env_a.img`):

* **`env_b` must be a valid copy of `env_a`.** The stock `env_b` fails CRC, so U-Boot
  falls back to its default env (`bootcmd=run distro_bootcmd`, undefined) and stops
  at `=>`. That looks like a dead kernel. Cloning `env_a` gives slot B the stock
  `bootcmd=run setargs_nand boot_normal`, which runs
  `sunxi_flash read 40007000 boot; bootm 40007000`.
* `vbmeta_b` and `dtbo_b` are clones of slot A (same orange / verity-disabled state).
* `boot_b`, `vendor_boot_b` and `init_boot_b` are ours (`tools/pack.sh`).
* Stock recovery/fastbootd live in the vendor_boot ramdisk. Our `vendor_boot_b`
  has none, so slot B has no fastbootd. Slot A keeps its own.

### Load addresses (why 0x42000000)

`boot_normal` puts the boot image header at `0x40007000`, so the kernel payload
starts at `0x40008000`. Stock `kernel_addr` is exactly that address (32-bit
zImage, executed in place). bootm resets the board with
`ERROR: new format image overwritten` when the kernel target overlaps the blob
(`common_bootm.c` `bootm_load_os`). An arm64 Image needs a 2 MiB aligned base, so
the blob-overlapping `0x40200000` fails. Ours:

| Item | Address | Check |
|---|---|---|
| boot blob | `0x40007000` – `0x41b14000` (27 MiB Image) | `pack.sh` asserts blob end ≤ kernel |
| kernel (Image + BSS) | `0x42000000` – `0x43b80000` | `build.sh` asserts end ≤ DTB |
| DTB | `0x44000000` (= stock `CONFIG_SUNXI_FDT_ADDR`) | env has no `load_dtb_addr` |
| ramdisk (empty) | `0x44100000` | |
| vendor_boot staging | `0x49000000` (`CONFIG_SUNXI_VENDOR_BOOT_ADDR`) | above BL31/OP-TEE |

## Procedure (stock fastbootd; this unit has no root)

Checked 2026-11-09 on the test unit (build
`Projector_20260312.160337`, slot `_a`, `orange`): the adb shell is uid 2000
without `su` and cannot read `misc`, `env_b` or `boot_b`. Stock **fastbootd**
(`adb reboot fastboot`) reports `unlocked: yes`, `is-userspace: yes`, and every
needed partition as raw and non-logical with the expected sizes:
`boot_b` 64 MiB, `vendor_boot_b` 32 MiB, `init_boot_b` 8 MiB, `env_b` 256 KiB,
`vbmeta_b` 128 KiB, `dtbo_b` 2 MiB, `misc` 16 MiB, and `max-download-size` 256 MiB.
The other agent's G4 test already proved a same-bytes raw write through this
fastbootd. Readback (`fetch`) is refused on user builds, so the "before" state
is the 2026-11-06 eMMC image (`E:/HY320F-analysis/2026-11-06/boot-chain/partitions`).
Its `misc` first 4 KiB hashes to `56c73102…`. That is the same value the other
agent sampled live on 2026-11-09 (`hy320f-treble/reports/first-fastbootd-test.md`).

`slot-successful` in this fastbootd is reported **inverted** (a: no, b: yes,
while the raw bits are a = successful and b = not). That is a known Android 14
fastbootd quirk documented in that report. Do not use fastboot `set_active`:
it would give b 7 tries. `misc_oneshot.py` sets tries = 1.

```sh
P=E:/HY320F-analysis/2026-11-06/boot-chain/partitions
adb reboot fastboot
# 1. Clone the slot-A pieces that are not ours (from the verified dump):
fastboot flash env_b    $P/env_a.img
fastboot flash vbmeta_b $P/vbmeta_a.img
fastboot flash dtbo_b   $P/dtbo_a.img
fastboot flash bootloader_b $P/bootloader_a.img   # logo + display setup; factory bootloader_b is empty
# 2a. Test 1 (ref32): slot A's vendor_boot/init_boot, our boot_b
fastboot flash vendor_boot_b $P/vendor_boot_a.img
fastboot flash init_boot_b   $P/init_boot_a.img
fastboot flash boot_b        out/ref32/boot_b-ref32-smoke.img
# 2b. Test 2 (arm64 smoke) instead:
#   (SCREEN=1 images: out/screen/ instead of out/smoke/)
#   fastboot flash boot_b out/smoke/boot-hy320f-arm64.img
#   fastboot flash vendor_boot_b out/smoke/vendor_boot-hy320f-arm64.img
#   fastboot flash init_boot_b out/smoke/init_boot-hy320f-arm64.img
# 3. Arm the one-shot last (4 KiB write, only bytes 2048..2079 differ from stock):
python tools/misc_oneshot.py arm-b misc4k.bin misc4k-armed.bin   # misc4k.bin = first 4 KiB of $P/misc.img
fastboot flash misc misc4k-armed.bin
fastboot reboot
```

`misc_oneshot.py` patches the AOSP `bootloader_control` at misc+2048. It sets
slot b to prio 15, tries 1, not successful, moves slot a from prio 15 to 14 and
fixes the CRC32. It refuses if slot a is not marked successful. U-Boot decrements
b to tries 0 before booting it, so any reset or power cycle returns to slot a.
Open points:
* A 4 KiB image is expected to overwrite only the first 4 KiB of the raw
  partition. That is inferred from AOSP fastbootd's raw-flash path and not yet
  observed on this unit.
* Whether the vendor U-Boot really honours `tries_remaining` was observed on the
  reference port's HY300 Ultra, not yet here.

## Reading the smoke test without UART

Watch the projected image from power-on. `CONFIG_PANIC_TIMEOUT=0`, so a kernel
panic hangs rather than resets.

| Observation | Meaning |
|---|---|
| Splash, then a restart within ~2–5 s, Android comes up | U-Boot refused the image: overlap/reset, ramdisk checksum (`CONFIG_SUNXI_INITRD_ROUTINE` → `do_reset`), or similar. Not the kernel. |
| Splash stays forever | Kernel hung or panicked (or PSCI reset failed after init). Power-cycle → Android. |
| Splash stays ~30–35 s, then restart, Android comes up | **Kernel reached `/init` in AArch64**: the smoke `/init` slept 30 s and reset via PSCI SYSTEM_RESET. |
| Restart at an odd time (5–25 s) | Something else reset the SoC (a watchdog U-Boot left running?). Repeat once to check timing. |
| `=>`-like silence with no splash change, and Android never returns on power cycle | Unexpected: FEL recovery (`adb` is gone, so use the FLASH button next to HDMI). |

The splash is expected to stay up because the kernel has no display driver and the
splash framebuffer (`0x79000000` window) is `no-map` reserved. A GPIO beacon
(panel enable PH15/PH19 or the focus motor PH13/PH18/PH6/PH7 from the live DT) would
give a richer signal, but the H726 PIO bank stride (0x24 vs 0x30) is not
confirmed. A wrong guess would rewrite the mux of another bank, so the smoke test
uses timing only.

## After the test

1. Confirm Android is back on slot A (`getprop ro.boot.slot_suffix` = `_a`).
2. Restore the stock A/B state: `fastboot flash misc misc4k.bin` (stock first
   4 KiB, b prio 15 / tries 7). The slot-B partitions can stay for the next
   iteration. To return slot B to factory state, flash back the 2026-11-06
   `*_b.img` dumps.

## Console variant (once UART is wired)

Same procedure with `out/` images. Expected: BL31 `Next image spsr = 0x3c5`,
`Booting Linux on physical CPU 0x0`, `Machine model: Magcubic HY320F (H726)`,
initramfs banner, shell on ttyS0. HY300 Ultra pads: 3-pad cluster near `LED`,
middle = TX (PH0), 115200 8N1.

* BL31 prints spsr `0x1d3`: U-Boot still forced 32-bit (check the vendor_boot name).
* Silence after BL31: kernel entry problem. Try `nr_cpus=1`, or check that U-Boot
  printed `kernel_addr:42000000`.

## Results

### 2026-11-09 · Test 1 (ref32), run 1

Writes through stock fastbootd, all `OKAY`: `env_b`, `vbmeta_b`, `dtbo_b`,
`vendor_boot_b` and `init_boot_b` from the verified 2026-11-06 slot-A dumps;
`boot_b` = `boot_b-ref32-smoke.img` (sha256 `6152bc72…`); `misc` armed with a
6-byte change. `fastboot reboot` at 23:09:05.

| Observation | |
|---|---|
| USB | `1F3A:EFE8` (FEL ID) on a real port at about +2 s, then nothing (no adb or fastboot) for more than 5 min |
| Projector | image **black**, status LED **blue** (running, not standby); no self-reset |
| Recovery | unplug power and USB, replug, press power → Android on slot `_a` |
| fastbootd afterwards | `slot-unbootable:b: yes` (was `no`): **U-Boot booted slot B and used its one try**. The one-shot works on this unit. |
| Cleanup | stock `misc` first 4 KiB flashed back → `slot-unbootable:b: no`; Android on `_a` |

Reading: the slot-B loop and the one-shot fallback work here. The user
confirmed the **light source and the fan stayed on while the LCD showed black**,
and there was no visible damage. So the black is the display path, not the
light. The most likely cause: the reference CCU registers `pll-peri0` (CCU `0x020`,
enable bit 27) **without `CLK_IS_CRITICAL`**, so `clk: Disabling unused clocks`
(about 2.1 s in their log) switches off the peripheral PLL the display engine runs
from. That puts the kernel at least at `late_initcall_sync`. It then either never
ran `/init`, or `/init` ran and `reboot -f` (PSCI 0.2 `SYSTEM_RESET`) did not reset
the board. Timing alone cannot separate these. Our arm64 build avoids this
blanking: PERI0/PERI1 are `CLK_IS_CRITICAL`, and the cmdline has `clk_ignore_unused`.

A black LCD under a running light source absorbs the light. Keep hung test runs
short: power-cycle within about a minute once the result is clear, and only
with the fan audibly running.

Side effect to remember: slot B now holds the ref32 kernel with stock `misc`
(b prio 15, tries 7). If slot A ever fails to boot, U-Boot would try that slot B.
Before this test, slot B was empty and would not have booted either.

Next (test 1b): the same kernel with `clk_ignore_unused`, so the splash should
stay. `/init` then resets about 5 s after start. Splash for about 10 s and then a
restart means `/init` and PSCI reset both work. Splash forever is ambiguous again,
so a visible userspace signal is still being designed.

### 2026-11-09 · Test 2 (arm64 smoke), run 1: **pass by timing**

Slot B as left by test 1 (`env_b`, `vbmeta_b`, `dtbo_b` = slot-A clones), plus
`boot_b`, `vendor_boot_b` and `init_boot_b` from `out/smoke/` (kernel 6.18.62
arm64 at `0x42000000`, DTB `0x44000000`, vendor_boot name `hy320f-arm64`). `misc`
armed, `fastboot reboot` at 23:29:12. Nobody touched the unit afterwards.

| Measurement | Time after `fastboot reboot` |
|---|---|
| adb back, slot `_a`, no power cycle | +58 s |
| Android kernel start (`now − /proc/uptime`) | **+46.9 s** |
| Baseline, the same `fastboot reboot` straight into Android | Android kernel start +7.5 s, adb +17 s |
| fastbootd afterwards | `slot-unbootable:b: yes`: slot B was booted and used its one try |

46.9 s = 7.5 s (boot chain to our kernel) + about 2 s (our kernel to `/init`)
+ 30 s (`/init` sleep) + 7.5 s (boot chain again after the reset). The only
thing that resets the board at that point is the smoke `/init` calling
`reboot -f`. So the **mainline 6.18 arm64 kernel ran in AArch64 on the HY320F,
reached its initramfs `/init`, and reset the board through PSCI `SYSTEM_RESET`**.
This confirms the "arm64" vendor_boot name → BL31 RUNNSOS mode-1 handoff, the
0x42000000 load address and our CCU/DTB enough to reach userspace.
`misc` was restored to stock afterwards (`slot-unbootable:b: no`), and Android
is up on `_a`. **Confirmed by eye** (user): the splash stayed up for about 30 s,
then the projector restarted into Android on its own.

### 2026-11-09 · Screen console (`SCREEN=1`), run 1

simple-framebuffer at the U-Boot splash buffer (`/soc/fastlogo` →
`0x7a53c000`, 1920×1080, stride 7680, assumed `a8r8g8b8`) with fbcon
TER16x32, and `/init` showing a summary for 90 s before the reset.
`fastboot reboot` at 23:52:28.

* Android kernel restarted at **+108.0 s** (expected for a full run:
  7.5 + about 2 + 90 + 7.5 ≈ 107 s). `slot-unbootable:b: yes`. The kernel, simplefb
  probe and `/init` all ran, and the reset worked.
* User: **LED on, fan on, image black**, no text visible. The splash was replaced,
  so something changed the scanout. Whether fbcon's clear reached the buffer
  while the text stayed invisible (format/alpha), or the display was stopped
  some other way, is open.
* `misc` restored, Android on `_a`.

Next: `FBTEST=1`. fbcon is unbound and 8 colour/alpha bands
(`tools/fb_pattern.py`) are written raw to `/dev/fb0` and held for 60 s. A photo
then gives the pixel format and alpha position, or shows that our writes do not
reach the scanout.

### 2026-11-10 · Framebuffer band test (`FBTEST=1`), run 1

Android kernel restarted at **+78.0 s** (expected ≈77 s): `/init` wrote the
pattern, held 60 s and reset; `slot-unbootable:b: yes`, then `misc` was
restored. User: **no bands visible** (black, as in the screen run).

Why: the splash is not a plain linear framebuffer. The U-Boot binary contains
`drivers/video/sunxi/fastlogo/fastosd/osd/drv_afbd.c`. The live DT `vs-osd`
(`fastosd_mode = 1`) and `vs-display` nodes list an **`afbd`** register block at
`0x05600000`, a `disp_afbd` clock and an `afbd_dec` interrupt. The OSD layer reads
the logo through an **AFBC decoder** (Arm Frame Buffer Compression). The
`fastlogo` field `0x30` is presumably the compressed format code. Linear pixels
written to `0x7a53c000` therefore break the AFBC headers and decode as black.
The nodes also carry `iommus`, which is a second thing to check: the address may
be an IOVA rather than a physical address.

Next (offline, no flash): disassemble the `drv_afbd.c` / `vs_osd_config` paths in
U-Boot (`work/bl31/u-boot.bin`) to find the AFBD control registers. The goal is
switching the layer to linear (bypass) from `/init` via `devmem`, or failing that
writing AFBC "uncompressed superblock" data.
