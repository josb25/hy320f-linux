# Installing from a USB stick, without a PC cable

Status (2026-11-29): the whole flow ran end to end on this unit, from the
GitHub release through `mkstick.py` to Linux on slot b. It also passed from
a simulated factory slot b (empty `bootloader_b`/`vbmeta_b`/`dtbo_b`). Not
yet run on a second unit or another firmware version.

Goal: on a new, stock HY320F, the user prepares a stick or SD card on any PC,
plugs it into the projector and switches it on, and Linux boots. No USB-A to A
cable, adb or fastbootd.

## What the stock U-Boot already does (from `work/bl31/u-boot.bin`)

Board init runs `auto_update_check 1` (its handler is at 0x4a066204) on **every
boot**:

1. It reads `/soc/auto_update/select_mode` from U-Boot's FDT. On this unit it is
   `1`, which means it checks without any key press. `0` would skip the check,
   and `2` would require the GPADC key.
2. It probes TF card 0, then runs `usb reset`, and loads
   `update/auto_update.txt` from `usb 0` (the first FAT partition).
3. `update/update.img` must **exist**. The code only checks that it exists;
   otherwise it logs "zztest--…update.img not found" and stops. A dummy file
   is enough.
4. If any line's fourth word is `firmware`, U-Boot runs the full sprite
   firmware flash, which wipes the device. **Never put such a line in the
   file.**
5. Otherwise, each line `w0 w1 <file> w3` becomes
   `fatsize usb 0 <file>`. U-Boot loads the file (in 8 MiB chunks) and runs
   `w0 w1 0x<buf> w3 0x<size>`. So each line looks like
   `sunxi_flash write update/boot_b.fex boot_b`. `#` starts a comment.
   U-Boot sleeps 10 s after each line.
6. Afterwards `/soc/platform/next_work` is `1`. The action handler maps 1 to
   "NULL", so **boot continues normally** with the usual A/B slot choice
   from `misc`. It does not reboot, so there is no update loop.

## Install flow (implemented, not yet run end to end)

### The installer: [`tools/mkstick.py`](../tools/mkstick.py)

One command, the same for everyone. It needs only Python 3.8+ and
`ssh-keygen`.

```
python tools/mkstick.py G:            # Windows: the stick's drive letter
python3 tools/mkstick.py /media/STICK # Linux: the stick's mount point
```

1. It downloads the latest GitHub release asset `hy320f-stick-<date>.zip` of
   `josb25/hy320f-linux`. While the repository is private, that needs
   `gh auth login` or `GITHUB_TOKEN`. `--release FILE` uses a zip that is
   already downloaded.
2. It checks the stick before downloading anything:
   - it must be a USB disk, and not a boot disk;
   - it must have an MBR partition table, and the drive must be partition 1,
     formatted FAT32. U-Boot reads neither GPT nor exFAT;
   - it must have room for the files plus 3 GiB for the first-boot backup,
     so use 8 GB or more;
   - an existing `update/` folder needs `--force`.

   `--format` (Windows) erases the stick and makes it one MBR FAT32
   partition. It asks you to type the drive letter first. It refuses disks
   over 32 GB, disks with more than one partition, and boot disks.
3. It copies each file straight from the zip, then reads it back and checks
   it against the release's `SHA256SUMS`. That checks the download and the
   stick together. `update/auto_update.txt` comes last, so a half-written
   stick never starts an install.
4. It gives the stick its own SSH key (below).

The stick stays plugged in, straight into the socket with no hub, because
Linux runs from it.

### Making a release: [`tools/mkrelease.py`](../tools/mkrelease.py) (developers only)

This packages the build outputs into the zip the installer downloads. The
zip gets uploaded as a GitHub release asset.

```
CLEAN=1 VARIANT=rusttv tools/mkrootfs.sh; tools/mkimmutable.sh /tmp/hy320f-rootfs out/clean
tools/mkrelease.py out/release --rootfs out/clean/rootfs.erofs --state out/clean/state.img     --zip hy320f-stick-YYYYMMDD.zip
```

```
update/auto_update.txt    env_b, vbmeta_b, dtbo_b, init_boot_b, vendor_boot_b, boot_b, then misc
update/update.img         gate file (text; U-Boot only checks that it exists)
update/*.fex              the files those lines write
update/hy320f-clone-from-a  "vbmeta dtbo bootloader": what the first boot clones from slot a
hy320f/rootfs.erofs       ~1 GB read-only system (the kernel has VFAT built in)
hy320f/state.img          an empty overlay (Wi-Fi and other settings live here later)
android/linux-switch.apk  the Linux tile for Android
INSTALL.txt, SHA256SUMS
```

What `mkrelease.py` generates, without any vendor or unit files:
- `env_b`: from [`config/hy320f-uboot-env.txt`](../config/hy320f-uboot-env.txt),
  the 34 stock variables. They hold no unit-specific values, and the build
  reproduces the stock `env_a`'s first 128 KiB byte for byte. The format is a
  4-byte CRC, a NUL, then the variables.
- `vbmeta_b`: an AVB header with no key and no descriptors, flags 3 (what
  `avbtool make_vbmeta_image --flags 3` makes without a key). The unit is
  orange (unlocked).
- `dtbo_b`: an Android DT table header with zero entries.
- `misc`: the first 4 KiB, holding an empty BCB and a bootloader_control
  with a = prio 14/1 try/successful and b = prio 15/7 tries.
  `misc_oneshot.py show` decodes it.
- `bootloader_b` is not written, so a factory unit's first Linux boot has no
  U-Boot logo.

`--stock DIR` writes your own unit's `vbmeta_a`/`dtbo_a`/`bootloader_a` dumps
to slot b directly instead. That is for your own tests only; never publish
such a release.

`mkrelease.py` refuses any partition other than `*_b` and `misc`, and any
script containing `firmware`, `%` or `#`. It writes misc last.

**SSH key per stick.** `mkstick.py` creates an ed25519 key pair with
`ssh-keygen` (comment `hy320f-stick`, no passphrase). The private key stays
on the PC that writes the stick: `--ssh-key`, default
`~/.ssh/hy320f_stick_ed25519`. It is reused if it exists and never
overwritten. Only the public key goes on the stick, as
`hy320f/authorized_keys`. On every boot `hy320f-stick-sshkey.service`
([`tools/hy320f-stick-sshkey`](../tools/hy320f-stick-sshkey)) adds each plain
key line from there to root's `authorized_keys`, once. Lines with options are
skipped. Log in with `ssh -i ~/.ssh/hy320f_stick_ed25519 root@<projector>`.

**No personal data in a release.**
- Build the rootfs with `CLEAN=1`. That sets `SSH_PUBKEY=none`, so it takes
  no `~/.ssh` key, and it leaves out `work/hdmi-ref`, this unit's stock HDMI
  register snapshots.
- Include no Wi-Fi or other user state. `state.img` must be the empty one
  that `mkimmutable.sh` makes.
- `kernel/build.sh` sets `KBUILD_BUILD_USER=hy320f` and
  `KBUILD_BUILD_HOST=build`. Before that, the kernel version string named the
  build PC.
- `mkrelease.py` refuses any file that names this PC or its user. It cannot
  look inside the compressed `rootfs.erofs`, so a scan of the rootfs tree
  belongs in the release check.

Steps on the projector:
1. Power on with the stick in. U-Boot writes slot b and misc (seven lines with
   10 s pauses, about 1–2 minutes), then boots. Not yet known: whether this
   boot already uses the new misc, or still starts the old slot (Android) once.
2. The initramfs finds `hy320f/rootfs.erofs`.
3. `hy320f-stick-firstboot.service` ([`tools/hy320f-stick-firstboot`](../tools/hy320f-stick-firstboot)),
   enabled by `mkrootfs.sh`, runs when `/media/stick/update` exists. Every
   step can be repeated, so a power cut in the middle is harmless:
   - renames `auto_update.txt` to `auto_update.done`. Otherwise U-Boot
     re-arms slot b on every boot, Android boots included.
   - backs up the unit's stock state to `hy320f/backup/` on the stick once:
     every partition except `*_b` and userdata, both eMMC boot areas, and the
     first 20 MiB of the disk. That is 2.6 GB raw; `super`, `media_data` and
     `treadahead` are gzipped. `SHA256SUMS` lists the raw hashes. From that
     backup, `hy320f-treble/tools/aw_restore_image.py` can build the unit's
     own PhoenixSuit image. The backup holds unit-unique data, so it stays on
     the user's stick.
   - clones the partitions named in `hy320f-clone-from-a` from slot a to
     slot b, where they differ. It reads them back to check, runs
     `hy320f-bootslot linux-ok` and reboots once.
   - logs to `update/install-log.txt` on the stick.
   A read-only dry run on this unit (2026-11-29) listed the backup sources
   and found slot b already equal to slot a for all three, so nothing was
   written.
4. Android, optional: install `android/linux-switch.apk` with the stock
   FileManager (USB tile, USB debugging off) for the Linux tile.

Factory slot B is all zero. [INSTALL.md](../INSTALL.md) flashes only
`boot_b`/`vendor_boot_b`/`init_boot_b`, but a factory unit also needs `env_b`
(otherwise U-Boot falls to the `=>` prompt), `vbmeta_b`, `dtbo_b` and
`bootloader_b` (see [first-boot-test.md](first-boot-test.md) and
[display.md](display.md)).

## Open questions, to test in this order

1. **Proof of the mechanism: PASSED (2026-11-29).** The test stick (8 GB,
   FAT32/MBR, files in `out/stick-test/`) was plugged **directly** into the
   socket. Its `auto_update.txt` held the single line
   `sunxi_flash write update/marker.fex Reserve0_b` and `update.img` was a
   62-byte dummy. After one power-on, Linux read the 4 KiB marker back from
   `Reserve0_b` (mmcblk0p28) byte for byte (sha256 `4ddfc0e8…79fb`); the rest
   of the partition stayed zero. `vbmeta_a`/`dtbo_a` were unchanged, and the
   slot state was unchanged (b active, tries 6). Still open: whether U-Boot
   sees the stick through the hub next to the SD reader.
2. Whether slot b boots with the generated `vbmeta_b`/`dtbo_b` and an empty
   `bootloader_b`, which is what a factory unit gets. **Half answered
   (2026-11-29, end-to-end run):** release `stick-20261129`, written by
   `mkstick.py G: --force` from GitHub; all files read back against
   `SHA256SUMS`. With the stick straight in the socket and no SD card, U-Boot
   wrote all seven lines: `env_b`, `vbmeta_b`, `dtbo_b`, `init_boot_b`,
   `vendor_boot_b` and `boot_b` matched the stick byte for byte afterwards.
   Linux booted from `rootfs.erofs` with the **generated** `vbmeta_b` and
   `dtbo_b`. First boot renamed the script, backed up 20 images plus
   `super`/`treadahead` (gzip) and cloned `vbmeta`/`dtbo` from a. It
   restarted once, came back on slot b (prio 15, 7 tries, successful), and
   SSH with the stick key worked.
   **Factory state: PASSED (same day).** `bootloader_b`, `vbmeta_b` and
   `dtbo_b` were zeroed and the stick re-armed (`auto_update.done` renamed
   back, clone list restored). On the next boot the screen stayed black (no
   logo: `bootloader_b` holds it), then the Linux console appeared. First
   boot skipped the backup (its `SHA256SUMS` exists), cloned all three from
   slot a about 70 s after the reboot, and restarted with the boot logo
   back. All three now equal slot a. So an empty `bootloader_b` boots; no
   logo FAT of our own is needed.
3. How long it takes. Slot b was already active here, so the U-Boot writes
   only showed as a longer start. First boot took 32 minutes (14:14–14:46),
   almost all of it `super` (2 GiB through `gzip -1` at Nice 10, written to
   the same stick the system runs from). Meanwhile the launcher stalls on a
   still screen and sshd answers slowly (it needed `ConnectTimeout=120`).
   Still unknown: what the screen and LED show during the U-Boot writes.
   Measured on the projector afterwards (8 GB "General UDisk", 480M link):
   eMMC read 82.5 MB/s, `gzip -1` ~12 MB/s, stick read 24 MB/s, **stick
   write 0.97 MB/s** (256 MiB with fsync). The stick is the bottleneck: the
   backup writes ~1 GB, which takes ~20 minutes at that speed. A stick that
   writes 10–30 MB/s should bring first boot down to about 5 minutes, and
   everyday writes to `state.img` get faster too. Recommend a decent stick.
4. Whether stock Android allows APK installs from the file manager ("unknown
   sources"). Partly answered on 2026-11-29: the stock FileManager (the USB tile
   on the home screen) shows a USB stick only while **USB debugging is off**.
   With it on, the single socket stays in device mode (`persist.sys.usb0device=1`)
   and the app lists internal storage only. **Installing from the stick works**:
   `linux-switch.apk` was opened in FileManager from the stick's exFAT
   partition and updated the installed app. A fresh install (app uninstalled
   first) also works, and the tile switches to Linux.
   Stock Android also reads exFAT.

## 2026-11-29: no sound after a stick install (module tree from another build)

The installed rootfs carried `modules.tar` from an older kernel build than the
one in the boot image (#22, `Sun Nov 29 14:02:14 CET 2026`). The initramfs
compares `/lib/modules/<rel>/.hy320f-full` with `uname -v`, saw a mismatch and
replaced the tree with its boot set (15 modules: Wi-Fi, GPU, video). With
no `sun4i-codec` there was no ALSA card, and PipeWire only had "Dummy Output".
Fixed on the device by unpacking the matching `out/usbcon/modules.tar` and
running `depmod`; the marker now matches, so the tree survives reboots. Rule:
rebuild the rootfs (or at least its module tree) after every kernel build
that goes into a release.
