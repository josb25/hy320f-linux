# Dual boot without a PC

Status (2026-11-18): both directions work on the device, no cable: the
Linux tile on Android, and Power → Restart into Android in the launcher.

The stock U-Boot starts the A/B slot with the highest priority that is
bootable. Slot a is the stock Android; slot b holds our Linux (see
[first-boot-test.md](first-boot-test.md)). The choice lives in the AOSP
`bootloader_control` struct at offset 2048 of the eMMC `misc` partition. Until
now only the PC wrote it, through fastbootd as a one-shot.

Each system now switches to the other itself:

| From | How | What it writes |
|---|---|---|
| Android | the **Linux** tile (`android/linux-switch`, an app without permissions) | `setActiveBootSlot(1)` through Android's boot HAL (HIDL `android.hardware.boot@1.2`; this Android has no `bootctl`, so the app runs its own `BootHal` class under `app_process`, where the hidden HwBinder API is allowed): b priority 15, 7 tries; then a restart (`setprop sys.powerctl reboot`; if Android refuses it, switch the projector off and on) |
| Linux | launcher → Power → **Restart into Android** | `tools/hy320f-bootslot android --reboot` (root, via `hy320f-to-android.service`, which polkit lets the `tv` user start): a priority 15, b 14 |

Linux marks its own slot successful a minute after boot
(`hy320f-boot-ok.timer` → `hy320f-bootslot linux-ok`). A Linux that hangs or
resets before then is not marked, so U-Boot counts its tries down and goes
back to Android after a few starts. Power on starts whichever system was
used last.

Safety:
- `hy320f-bootslot` refuses a struct with the wrong magic or CRC, writes only
  those 32 bytes, reads them back, and makes Android next only when slot a is
  marked successful.
- The PC path still works as before: fastbootd, `tools/misc_oneshot.py`.

Checked on the device:
1. App access to the boot HAL: works (2026-11-18). The app's own user may
   call it through `BootHal` under `app_process`; SELinux is permissive on
   this unit.
2. Whether an app may set `sys.powerctl` (permissive SELinux, again).
3. Mainline eMMC writes: work (2026-11-18, `linux-ok`, read back). The
   initramfs flags the disk and every partition read-only; the tool lifts
   only the disk's and misc's flags for the write, so every other partition
   stays read-only, and sets both again after.

Build the app: `android/linux-switch/build.sh` (Android SDK build-tools and a
JDK; no Gradle). Install it once over USB: `adb install linux-switch.apk`.
