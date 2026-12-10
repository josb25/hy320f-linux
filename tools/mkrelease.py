#!/usr/bin/env python3
"""Developer tool: package build outputs as the HY320F install-stick release.

Users never run this. They run tools/mkstick.py, which downloads the zip this
makes (a GitHub release asset `hy320f-stick-<date>.zip`) and writes it to a USB
stick.

  tools/mkrelease.py OUTDIR --rootfs out/clean/rootfs.erofs --state out/clean/state.img
                     --zip hy320f-stick-YYYYMMDD.zip

What the stick does (docs/stick-install.md): the stock U-Boot runs
`auto_update_check 1` on every boot. Because `/soc/auto_update/select_mode` is
1, no key press is needed. It loads `update/auto_update.txt` from the first
FAT partition of the first USB disk. A file `update/update.img` must also
exist, but U-Boot only checks that it is there. Each line
`sunxi_flash write <file> <partition>` writes the file to the start of that
eMMC partition. After the last line the normal boot continues.

No personal or unit data goes into the release:
  * env_b, vbmeta_b, dtbo_b and misc are generated, not copied from a unit.
  * bootloader_b is not written. The first Linux boot clones vbmeta, dtbo
    and bootloader from the unit's own slot a (tools/hy320f-stick-firstboot).
  * There is no SSH key; mkstick.py makes one per stick.
  * Build the rootfs with `mkrootfs.sh CLEAN=1`. This tool refuses any file
    that names this PC or its user. It cannot look inside rootfs.erofs.
  --stock DIR (your own unit's vbmeta_a/dtbo_a/bootloader_a dumps) is for
  your own tests only; never publish such a release.

Safety rules this tool enforces:
  * It writes only `*_b` partitions and `misc`; it never writes slot a.
  * No line ever names `firmware`; that word would make U-Boot run its full,
    wiping firmware flash.
  * No `%` and no `#` in the script, because U-Boot's parser treats them
    specially.
  * misc is written last, so slot b becomes active only after its images
    are written.
"""
import argparse
import getpass
import hashlib
import os
import shutil
import socket
import struct
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)

# Partition sizes on the HY320F eMMC (same GPT on every unit we know of).
PART_SIZE = {
    "env_b": 256 << 10, "vbmeta_b": 128 << 10, "dtbo_b": 2 << 20,
    "init_boot_b": 8 << 20, "vendor_boot_b": 32 << 20, "boot_b": 64 << 20,
    "bootloader_b": 32 << 20, "misc": 16 << 20,
}
FAT32_MAX = (4 << 30) - 1
ENV_SIZE = 0x20000  # CONFIG_ENV_SIZE of the stock U-Boot: 128 KiB, 4-byte CRC


def env_image(text_path):
    """U-Boot env from config/hy320f-uboot-env.txt, in the stock layout.

    The stock env_a holds a NUL right after the CRC, then the variables. Built
    this way, the stock variables give env_a's first 128 KiB byte for byte
    (checked against the 2026-11-06 dump)."""
    lines = [l for l in open(text_path, "rb").read().split(b"\n") if l.strip()]
    for line in lines:
        if b"=" not in line:
            sys.exit(f"{text_path}: not a name=value line: {line[:40]!r}")
    data = b"\0" + b"\0".join(lines) + b"\0\0"
    if len(data) > ENV_SIZE - 4:
        sys.exit("U-Boot env too large")
    data += b"\0" * (ENV_SIZE - 4 - len(data))
    return struct.pack("<I", zlib.crc32(data)) + data


def vbmeta_image():
    """A vbmeta with no key, no descriptors and flags 3 (verity and
    verification disabled): the same as `avbtool make_vbmeta_image --flags 3`
    without --key. The unit is unlocked (orange), so U-Boot does not need a
    signature."""
    h = bytearray(256)
    h[0:4] = b"AVB0"
    struct.pack_into(">II", h, 4, 1, 0)       # libavb 1.0
    # auth/aux block sizes, algorithm (NONE) and all offsets stay 0.
    struct.pack_into(">I", h, 120, 3)         # flags: HASHTREE_DISABLED | VERIFICATION_DISABLED
    rel = b"hy320f mkstick"
    h[128:128 + len(rel)] = rel
    return bytes(h) + b"\0" * (4096 - 256)


def dtbo_image():
    """An Android DT overlay table with no entries (dt_table_header only)."""
    return struct.pack(">8I", 0xD7B7AB1E, 32, 32, 32, 0, 32, 2048, 0)


def misc_image():
    """The first 4 KiB of misc: empty bootloader message (normal boot) plus
    the AOSP bootloader_control at 2048 with slot b active.

    Slot a: priority 14, 1 try, successful (Android stays the fallback).
    Slot b: priority 15, 7 tries, not yet successful. Android's boot HAL
    writes the same for setActiveBootSlot(1). Linux marks it successful
    (hy320f-bootslot linux-ok). If it never comes up, U-Boot counts the
    tries down and falls back to Android, unless this stick is still
    re-arming it."""
    def slot(prio, tries, ok):
        return prio | (tries << 4) | (ok << 7)
    bc = bytearray(32)
    bc[0:4] = b"b\0\0\0"                      # slot_suffix, as the HAL leaves it
    struct.pack_into("<I", bc, 4, 0x42414342)  # "BCAB"
    bc[8] = 1                                 # version
    bc[9] = 2                                 # nb_slot = 2, recovery tries 0, merge none
    struct.pack_into("<HH", bc, 12, slot(14, 1, 1), slot(15, 7, 0))
    struct.pack_into("<I", bc, 28, zlib.crc32(bytes(bc[:28])))
    return bytes(2048) + bytes(bc) + bytes(4096 - 2048 - 32)


def personal_names():
    """This PC's user and host names, as they might leak into built files."""
    names = set()
    for n in (getpass.getuser(), socket.gethostname(), os.environ.get("SUDO_USER", "")):
        n = (n or "").strip()
        if len(n) >= 4 and n.lower() not in ("root", "user", "build", "localhost"):
            names.add(n)
    return names


def scan_personal(paths):
    """Refuse a stick whose files name this PC or its user (e.g. a kernel
    built before kernel/build.sh set KBUILD_BUILD_USER/HOST). Compressed
    files (rootfs.erofs) cannot be checked this way."""
    names = [n.encode() for n in personal_names()]
    for path in paths:
        low = open(path, "rb").read().lower()
        for n in names:
            if n.lower() in low:
                sys.exit(f"{path} contains {n.decode()!r} (this PC's user or host name). "
                         "Rebuild it (kernel/build.sh now uses a neutral builder name) or "
                         "find out where it comes from.")


def check_header(path, magic, what):
    with open(path, "rb") as f:
        if f.read(len(magic)) != magic:
            sys.exit(f"{path}: not a {what} image")


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def build_release(a):
    """Developer side: build outputs -> a release folder (and zip) that holds
    no personal or unit data. The SSH key is added later, per stick."""
    out = os.path.abspath(a.outdir)
    upd = os.path.join(out, "update")
    if os.path.exists(out) and os.listdir(out):
        sys.exit(f"{out} is not empty; use a new folder")
    os.makedirs(upd)

    lines = []  # (file under update/, partition)

    def put(name, data, part):
        with open(os.path.join(upd, name), "wb") as f:
            f.write(data)
        lines.append((name, part))

    def copy(src, name, part):
        shutil.copyfile(src, os.path.join(upd, name))
        lines.append((name, part))

    put("env_b.fex", env_image(a.env), "env_b")
    if a.stock:
        for p in ("vbmeta", "dtbo", "bootloader"):
            copy(os.path.join(a.stock, f"{p}_a.img"), f"{p}_b.fex", f"{p}_b")
    else:
        put("vbmeta_b.fex", vbmeta_image(), "vbmeta_b")
        put("dtbo_b.fex", dtbo_image(), "dtbo_b")
    for p in ("init_boot", "vendor_boot", "boot"):
        src = os.path.join(a.boot_dir, f"{p}-hy320f-arm64.img")
        check_header(src, b"VNDRBOOT" if p == "vendor_boot" else b"ANDROID!", p)
        copy(src, f"{p}_b.fex", f"{p}_b")
    put("misc.fex", misc_image(), "misc")  # last: slot b goes active only now

    # U-Boot's gate file: only its existence is checked. Text, so it can never
    # pass as an IMAGEWTY firmware image.
    with open(os.path.join(upd, "update.img"), "w") as f:
        f.write("HY320F install stick: gate file for U-Boot auto_update, not a firmware image\n")
    # Tell the first Linux boot what to finish (tools/hy320f-stick-firstboot).
    with open(os.path.join(upd, "hy320f-clone-from-a"), "w") as f:
        f.write("" if a.stock else "vbmeta dtbo bootloader\n")

    script = ""
    for name, part in lines:
        if not (part.endswith("_b") or part == "misc") or part not in PART_SIZE:
            sys.exit(f"refusing partition {part}")
        size = os.path.getsize(os.path.join(upd, name))
        if size == 0 or size > PART_SIZE[part]:
            sys.exit(f"{name}: {size} bytes does not fit {part}")
        script += f"sunxi_flash write update/{name} {part}\n"
    if "firmware" in script or "%" in script or "#" in script:
        sys.exit("script contains a forbidden word or character")
    with open(os.path.join(upd, "auto_update.txt"), "w", newline="\n") as f:
        f.write(script)

    hy = os.path.join(out, "hy320f")
    os.makedirs(hy)
    for src, name in ((a.rootfs, None), (a.state, "state.img")):
        if not src:
            continue
        if os.path.getsize(src) > FAT32_MAX:
            sys.exit(f"{src} is larger than FAT32 allows (4 GiB)")
        shutil.copyfile(src, os.path.join(hy, name or os.path.basename(src)))
    if a.apk and os.path.exists(a.apk):
        os.makedirs(os.path.join(out, "android"))
        shutil.copyfile(a.apk, os.path.join(out, "android", "linux-switch.apk"))

    scan_personal([os.path.join(d, f) for d, _, fs in os.walk(out) for f in fs
                   if not f.endswith((".erofs", ".sqsh", ".img"))]
                  + [os.path.join(upd, "update.img")])
    with open(os.path.join(out, "INSTALL.txt"), "w", newline="\r\n") as f:
        f.write(INSTALL)
    write_sums(out)
    print(script, end="")
    print(f"release folder ready: {out}")
    if a.zip:
        z = make_zip(out, a.zip)
        print(f"release zip ready:    {z}")


def write_sums(root):
    with open(os.path.join(root, "SHA256SUMS"), "w", newline="\n") as f:
        for d, _, files in sorted(os.walk(root)):
            for fn in sorted(files):
                p = os.path.join(d, fn)
                rel = os.path.relpath(p, root).replace(os.sep, "/")
                if rel in ("SHA256SUMS", "hy320f/authorized_keys"):
                    continue
                f.write(f"{sha256(p)}  {rel}\n")


def make_zip(folder, zpath):
    import zipfile
    zpath = os.path.abspath(zpath)
    with zipfile.ZipFile(zpath, "w", allowZip64=True) as z:
        for d, _, files in sorted(os.walk(folder)):
            for fn in sorted(files):
                p = os.path.join(d, fn)
                rel = os.path.relpath(p, folder).replace(os.sep, "/")
                # rootfs.erofs is already zstd-compressed; state.img is mostly zeros.
                comp = zipfile.ZIP_STORED if fn.endswith((".erofs", ".sqsh")) else zipfile.ZIP_DEFLATED
                z.write(p, rel, compress_type=comp)
    return zpath


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[1])
    ap.add_argument("outdir", help="new, empty folder for the release files")
    ap.add_argument("--zip", help="also write the release zip (the GitHub release asset)")
    ap.add_argument("--boot-dir", default=os.path.join(ROOT, "out", "usbcon"))
    ap.add_argument("--rootfs", required=True, help="rootfs.erofs from a CLEAN=1 rootfs")
    ap.add_argument("--state", help="an EMPTY state.img (ext4, label hy320f-state)")
    ap.add_argument("--apk", default=os.path.join(ROOT, "android", "linux-switch", "linux-switch.apk"))
    ap.add_argument("--stock", help="your own unit's dumps (vbmeta_a/dtbo_a/bootloader_a.img); never publish")
    ap.add_argument("--env", default=os.path.join(ROOT, "config", "hy320f-uboot-env.txt"))
    build_release(ap.parse_args())


INSTALL = """HY320F Linux install stick
==========================

This stick installs Linux next to the projector's stock Android, without a
PC cable. Android (slot a) is not changed.

1. Switch the projector off at the mains. Plug this stick DIRECTLY into the
   projector's USB port (not through a hub) and switch it on.
2. The projector writes Linux into its second boot slot. This takes 1-2
   minutes. The screen may stay black meanwhile (the first Linux start has
   no boot logo yet); do not switch it off.
3. Linux starts. If Android starts instead, restart the projector once.
   On its first start Linux saves a backup of the projector's stock
   firmware to hy320f/backup/ on this stick (keep it: it is this
   projector's own data), finishes the install and restarts once more.
   That takes about 5 minutes on a good stick, and up to 30 on a slow
   one; the TV screen is very slow meanwhile.
   Do not switch it off; wait for the restart.
4. Leave the stick plugged in: Linux runs from it.

Switching systems
  Linux -> Android: Power menu -> Restart into Android.
  Android -> Linux: install android/linux-switch.apk from this stick with
  the FileManager behind the USB tile (USB debugging must be off), then use
  the "Linux" tile.

SSH
  The stick has its own SSH key; its private half stayed on the PC that wrote
  the stick (by default ~/.ssh/hy320f_stick_ed25519). Once the projector is
  on the network: ssh -i ~/.ssh/hy320f_stick_ed25519 root@<projector address>
"""

if __name__ == "__main__":
    main()
