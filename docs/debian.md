# Debian from a USB stick

**State (2026-11-10): works on hardware.** Debian 13.7 runs from a 32 GB exFAT SD
card in the hub's card reader, image at `hy320f/rootfs.img`. Checked over SSH
(`ssh -i ~/.ssh/hy320f_ed25519 root@hy320f`):

- `systemctl is-system-running`: `running`, no failed units; 916 MiB RAM
  visible, about 150 MiB used; 4 CPUs.
- `/` is `/dev/loop0` (ext4) backed by `/media/stick/hy320f/rootfs.img` on
  `/dev/sdc1` (exfat).
- Ethernet: Anker USB-C hub, AX88179 in CDC-NCM mode (driver `cdc_ncm`,
  interface `enxf8e43b9d4463`), DHCP 192.168.1.210, IPv6 too, DNS via
  resolved, NTP synced (the clock starts in April without it), `apt-get update`
  works, internet ping ~32 ms.
- Boot errors are only the expected ones: the initramfs probing whole disks
  (`/dev/sdc: Can't open blockdev`, exFAT "failed to read boot sector"), and a
  missing `/etc/default/locale` (added to the build script since).

This boot came from the slot-B one-shot of 03:19: the SD card went into the
hub while the initramfs was still searching, and it picked it up as a new
device.

Earlier the same day: Debian came up from a USB stick
and got 192.168.1.209 over DHCP through a hub's CDC-NCM Ethernet. SSH did not
start (fixed since, see below). Then the 16 GB "NAND USB2DISK" stick died
(Windows: No Media, 0 bytes), so later boots found no rootfs.

Lessons from the first boots:

- Debian's `ssh.service` runs `sshd -t` before anything appended to
  `ExecStartPre`, and that fails without host keys. The drop-in now resets
  `ExecStartPre` and runs `ssh-keygen -A` first.
- Loop on a FAT file cannot do `WRITE_ZEROES`: ext4 lazy init logged I/O errors.
  The image is now made with `lazy_itable_init=0,lazy_journal_init=0`.
- Hot-plugging a device into the bus-powered hub made a port reset fail
  (`cannot reset (err -71)`), and the stick on the same hub went offline. Root
  then went read-only. Plug everything in before boot, or use a powered hub.
- The initramfs tried each `sd*` device only once, so a stick that was not yet
  readable was skipped for good. It now retries each device for 20 s.

## How it works

- `tools/mkrootfs.sh` (WSL, root) builds Debian trixie arm64 with mmdebstrap and
  packs it into `out/rootfs/rootfs.img`, a 3 GiB ext4 image labelled
  `hy320f-root`. A file image is used so the stick can stay FAT32/exFAT: no
  reformatting, and updating it is a file copy from Windows. FAT32 limits the
  file to under 4 GiB.
- Copy it to `<stick>:\hy320f\rootfs.img`.
- The `USBCON=1` kernel boots as before. If no PC enumerates the USB console
  within 20 s, the socket switches to host mode (see
  [usb-console.md](usb-console.md)). Every 2 s the initramfs then mounts new
  `sd*` devices and looks for `hy320f/rootfs.img`. When found, it loop-mounts
  the image, moves the stick mount to `/media/stick`, and `switch_root`s into
  `/sbin/init` (systemd).
- With the PC cable attached, nothing changes: the initramfs shell on COMx.

## Debian setup

- Hostname `hy320f`. Root has no password; `tty1` (screen + USB keyboard) and
  `ttyS0` log in automatically.
- SSH: root login with your configured `SSH_PUBKEY` only. Host
  keys are generated on first boot.
- Network: systemd-networkd DHCP on every `e*` interface (USB Ethernet behind
  the hub), systemd-resolved, systemd-timesyncd (no RTC battery, so NTP sets
  the clock; apt needs a correct date).
- Journal is volatile (RAM); console loglevel 4 after boot.
- All drivers are built into the kernel; there are no modules.

## Work loop

1. PC cable in: flash kernels through Android fastboot (slot B one-shot).
2. Swap the PC cable for the hub (stick + Ethernet + keyboard).
3. `ssh -i ~/.ssh/hy320f_ed25519 root@<address shown by DHCP/router>`.

`reboot` returns to Android (the slot-B one-shot is used up).
