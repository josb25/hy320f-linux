#!/usr/bin/env python3
"""HY320F Linux installer: makes a USB stick that installs Linux on the projector.

  python mkstick.py G:                  (Windows: the stick's drive letter)
  python3 mkstick.py /media/me/STICK    (Linux: the stick's mount point)

Then plug the stick straight into the switched-off projector and switch it
on. The stock bootloader writes Linux into the projector's second boot slot
from the stick. No PC cable, adb or fastbootd is needed, and stock Android
stays untouched. See INSTALL.txt on the stick and docs/stick-install.md.

What it does:
  1. Gets the release package (hy320f-stick-<date>.zip). By default that is
     the latest GitHub release of josb25/hy320f-linux. The repository is
     private for now, so this needs the GitHub CLI logged in (`gh auth
     login`) or GITHUB_TOKEN. Otherwise download the zip yourself and pass
     --release.
  2. Checks that the target is a USB stick whose first partition is FAT32
     with an MBR partition table, and that it has room. On Windows,
     --format erases the stick and makes it so, after you type its drive
     letter.
  3. Copies every file and reads it back against the release's SHA256SUMS.
     update/auto_update.txt is written last, so a half-written stick never
     starts an install.
  4. Gives the stick its own SSH key. The private half is saved on this PC
     (--ssh-key, default ~/.ssh/hy320f_stick_ed25519, reused if it exists);
     only the public half goes onto the stick.
     Log in later: ssh -i ~/.ssh/hy320f_stick_ed25519 root@<projector>

Needs only Python 3.8+ (and ssh-keygen, which Windows 10+ and Linux ship).
"""
import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import urllib.error
import urllib.request
import zipfile

REPO = "josb25/hy320f-linux"
ASSET_PREFIX = "hy320f-stick-"
BACKUP_ROOM = 3 << 30  # the first boot saves ~2.6 GB of stock firmware backup


def stick_ssh_key(priv):
    """Create (or reuse) the stick's key pair and return the public key line.

    The comment is a fixed "hy320f-stick", not ssh-keygen's default
    user@host, so the stick carries no name of the PC or its user."""
    priv = os.path.abspath(os.path.expanduser(priv))
    pub = priv + ".pub"
    if os.path.exists(priv) != os.path.exists(pub):
        sys.exit(f"{priv}: only one half of the key pair exists; fix or pick another --ssh-key")
    if os.path.exists(priv):
        print(f"SSH key: reusing {priv}")
    else:
        keygen = shutil.which("ssh-keygen")
        if not keygen:
            sys.exit("ssh-keygen not found (install OpenSSH), or pass --ssh-key with an existing key")
        os.makedirs(os.path.dirname(priv), exist_ok=True)
        subprocess.run([keygen, "-q", "-t", "ed25519", "-N", "", "-C", "hy320f-stick", "-f", priv],
                       stdin=subprocess.DEVNULL, check=True)
        print(f"SSH key: created {priv} (private, stays on this PC)")
    line = open(pub).read().strip()
    if not line.startswith("ssh-ed25519 ") or "\n" in line:
        sys.exit(f"{pub}: expected one ssh-ed25519 public key line")
    return line


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def ps(cmd):
    r = subprocess.run(["powershell", "-NoProfile", "-NonInteractive", "-Command", cmd],
                       capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit(f"PowerShell failed: {r.stderr.strip() or r.stdout.strip()}")
    return r.stdout.strip()


def stick_info(target):
    """Return (root path, description dict) for the stick, or exit.

    Windows: target is a drive letter (G or G:). Linux: the mount point."""
    if os.name == "nt":
        letter = target.strip().rstrip(":\\/").upper()
        if len(letter) != 1 or not letter.isalpha():
            sys.exit("give the stick as a drive letter, e.g. G:")
        if letter == os.environ.get("SystemDrive", "C:")[0].upper():
            sys.exit("that is the system drive")
        out = ps(f"$p = Get-Partition -DriveLetter {letter}; $d = Get-Disk -Number $p.DiskNumber; "
                 f"$v = Get-Volume -DriveLetter {letter}; "
                 "'{0}|{1}|{2}|{3}|{4}|{5}|{6}|{7}' -f $d.BusType, $d.PartitionStyle, $p.PartitionNumber, "
                 "$v.FileSystem, $d.Size, $d.FriendlyName, $d.NumberOfPartitions, $d.IsBoot")
        bus, style, pnum, fs, size, name, nparts, isboot = out.split("|")
        info = dict(bus=bus, style=style, part=int(pnum), fs=fs, size=int(size), name=name,
                    nparts=int(nparts), isboot=isboot == "True", letter=letter)
        return f"{letter}:\\", info
    root = os.path.abspath(target)
    if not os.path.ismount(root):
        sys.exit(f"{root} is not a mount point; mount the stick's partition and give its path")
    r = subprocess.run(["findmnt", "-no", "SOURCE,FSTYPE", "--target", root], capture_output=True, text=True)
    src, fs = (r.stdout.split() + ["", ""])[:2]
    dev = os.path.basename(src)
    disk = os.path.basename(os.path.realpath(f"/sys/class/block/{dev}/.."))
    style = subprocess.run(["lsblk", "-dno", "PTTYPE", f"/dev/{disk}"], capture_output=True, text=True).stdout.strip()
    tran = subprocess.run(["lsblk", "-dno", "TRAN", f"/dev/{disk}"], capture_output=True, text=True).stdout.strip()
    pnum = int(open(f"/sys/class/block/{dev}/partition").read()) if os.path.exists(f"/sys/class/block/{dev}/partition") else 0
    size = int(open(f"/sys/block/{disk}/size").read()) * 512
    return root, dict(bus=tran.upper(), style="MBR" if style == "dos" else style.upper(), part=pnum,
                      fs="FAT32" if fs == "vfat" else fs, size=size, name=disk, nparts=None, isboot=False)


def check_stick(info):
    problems = []
    if info["bus"] != "USB":
        problems.append(f"it is not a USB disk (bus {info['bus'] or 'unknown'})")
    if info["isboot"]:
        problems.append("it is a boot disk of this PC")
    if info["style"] != "MBR":
        problems.append(f"its partition table is {info['style']}, not MBR")
    if info["part"] != 1:
        problems.append(f"this is partition {info['part']}; the projector reads only the first one")
    if info["fs"] != "FAT32":
        problems.append(f"it is formatted {info['fs'] or 'unknown'}, not FAT32")
    return problems


def format_stick_windows(info):
    """Re-create the stick as one MBR FAT32 partition. Asks first."""
    if info["bus"] != "USB" or info["isboot"]:
        sys.exit("refusing to format: not a USB stick, or a boot disk")
    if (info["nparts"] or 0) > 1:
        sys.exit(f"refusing to format: '{info['name']}' has {info['nparts']} partitions, so it is "
                 "probably not a spare stick. Use a stick with nothing on it you need.")
    if info["size"] > 32 * 10**9 * 1.08:
        sys.exit("Windows formats FAT32 only up to 32 GB; use a smaller stick "
                 "(or format it FAT32 with another tool)")
    gb = info["size"] / 1e9
    print(f"\nThis ERASES the whole disk '{info['name']}' ({gb:.1f} GB, drive {info['letter']}:).")
    if input(f"Type {info['letter']} to erase it: ").strip().upper() != info["letter"]:
        sys.exit("not formatted")
    num = ps(f"(Get-Partition -DriveLetter {info['letter']}).DiskNumber")
    ps(f"$ErrorActionPreference='Stop'; Clear-Disk -Number {num} -RemoveData -RemoveOEM -Confirm:$false; "
       f"Initialize-Disk -Number {num} -PartitionStyle MBR; "
       f"$p = New-Partition -DiskNumber {num} -UseMaximumSize -DriveLetter {info['letter']}; "
       f"Format-Volume -Partition $p -FileSystem FAT32 -NewFileSystemLabel HY320F -Confirm:$false | Out-Null")


class Release:
    """The release package, read straight from the zip (nothing unpacked) or
    from an unpacked folder."""

    def __init__(self, path):
        self.path = path
        self.zip = zipfile.ZipFile(path) if zipfile.is_zipfile(path) else None
        if not self.zip and not os.path.isfile(os.path.join(path, "SHA256SUMS")):
            sys.exit(f"{path}: not a release zip or folder (no SHA256SUMS)")
        self.sums = {}
        for line in self.open("SHA256SUMS").read().decode().splitlines():
            h, rel = line.split("  ", 1)
            if rel.startswith("/") or ".." in rel.split("/"):
                sys.exit(f"bad path in SHA256SUMS: {rel}")
            self.sums[rel] = h
        if "update/auto_update.txt" not in self.sums:
            sys.exit(f"{path}: not an HY320F install release")

    def open(self, rel):
        if self.zip:
            return self.zip.open(rel)
        return open(os.path.join(self.path, *rel.split("/")), "rb")

    def size(self, rel):
        if self.zip:
            return self.zip.getinfo(rel).file_size
        return os.path.getsize(os.path.join(self.path, *rel.split("/")))


def gh_token():
    tok = os.environ.get("GITHUB_TOKEN") or os.environ.get("GH_TOKEN")
    gh = shutil.which("gh")
    if not tok and gh:
        r = subprocess.run([gh, "auth", "token"], capture_output=True, text=True)
        tok = r.stdout.strip() if r.returncode == 0 else None
    return tok


def api(url, tok, accept="application/vnd.github+json"):
    req = urllib.request.Request(url, headers={"Accept": accept, "User-Agent": "hy320f-mkstick"})
    if tok:
        req.add_header("Authorization", f"Bearer {tok}")
    return urllib.request.urlopen(req, timeout=60)


def fetch_release(dest):
    """Download the newest release zip of REPO into dest; return its path."""
    tok = gh_token()
    try:
        rel = json.load(api(f"https://api.github.com/repos/{REPO}/releases/latest", tok))
    except urllib.error.HTTPError as e:
        if e.code == 404 and tok:
            sys.exit(f"github.com/{REPO} has no published release yet (or this GitHub login cannot "
                     f"see it). Download a {ASSET_PREFIX}*.zip and pass --release.")
        if e.code == 404:
            sys.exit(f"no release found at github.com/{REPO}. The repository is private for now: "
                     "log in with `gh auth login` (or set GITHUB_TOKEN), or download the "
                     f"{ASSET_PREFIX}*.zip yourself and pass --release.")
        raise
    assets = [x for x in rel.get("assets", []) if x["name"].startswith(ASSET_PREFIX) and x["name"].endswith(".zip")]
    if not assets:
        sys.exit(f"release {rel.get('tag_name')} has no {ASSET_PREFIX}*.zip")
    asset = assets[0]
    out = os.path.join(dest, asset["name"])
    print(f"downloading {asset['name']} ({asset['size'] >> 20} MiB) from release {rel['tag_name']} ...")
    # The asset API URL works for private repositories with a token.
    with api(asset["url"], tok, accept="application/octet-stream") as r, open(out, "wb") as f:
        done = 0
        while True:
            b = r.read(1 << 20)
            if not b:
                break
            f.write(b)
            done += len(b)
            print(f"\r  {done >> 20} / {asset['size'] >> 20} MiB", end="", flush=True)
    print()
    return out


def copy_verified(release, rel, dst):
    """Copy one release file to the stick, flush it, read it back and compare
    with SHA256SUMS. That checks the download and the stick together."""
    tmp = dst + ".part"
    with release.open(rel) as src, open(tmp, "wb") as f:
        shutil.copyfileobj(src, f, 4 << 20)
        f.flush()
        os.fsync(f.fileno())
    if sha256(tmp) != release.sums[rel]:
        os.remove(tmp)
        sys.exit(f"{rel}: the copy on the stick does not match the release. Is the download "
                 "damaged, or the stick faulty? Try again or use another stick.")
    os.replace(tmp, dst)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[1],
                                 epilog="Example: python mkstick.py G:   (or add --format for a fresh stick)")
    ap.add_argument("stick", help="Windows: the stick's drive letter (G:); Linux: its mount point")
    ap.add_argument("--release", help="a downloaded hy320f-stick-*.zip (or unpacked folder); "
                                      "default: the latest GitHub release")
    ap.add_argument("--format", action="store_true",
                    help="Windows: erase the stick and make it one MBR FAT32 partition (asks first)")
    ap.add_argument("--force", action="store_true", help="overwrite the files of an existing install stick")
    ap.add_argument("--ssh-key", default=os.path.join("~", ".ssh", "hy320f_stick_ed25519"),
                    help="private SSH key file on this PC; created if missing")
    a = ap.parse_args()

    # Check the stick before any download, so a wrong target fails fast.
    root, info = stick_info(a.stick)
    problems = check_stick(info)
    if problems and a.format and os.name == "nt":
        format_stick_windows(info)
        root, info = stick_info(a.stick)
        problems = check_stick(info)
    if problems:
        hint = (" Run again with --format to erase it and make it FAT32/MBR." if os.name == "nt"
                else " Make it one MBR partition with FAT32 (e.g. sudo mkfs.vfat -F 32 /dev/sdX1).")
        sys.exit("this stick cannot be used: " + "; ".join(problems) + "." + hint)
    if os.path.exists(os.path.join(root, "update")) and not a.force:
        sys.exit(f"{root} already has an update folder (an earlier install stick?). "
                 "Use --force to overwrite its files.")

    tmpdir = None
    try:
        path = a.release
        if not path:
            tmpdir = tempfile.mkdtemp(prefix="hy320f-stick-")
            path = fetch_release(tmpdir)
        release = Release(os.path.abspath(path))

        need = sum(release.size(r) for r in release.sums)
        free = shutil.disk_usage(root).free
        if free < need + BACKUP_ROOM:
            sys.exit(f"not enough space on the stick: {free >> 20} MiB free, need {(need + BACKUP_ROOM) >> 20} MiB "
                     "(the files plus room for the stock firmware backup). Use an 8 GB or larger stick.")

        print(f"writing to {root} ({info['name']}, {info['size'] / 1e9:.1f} GB)")
        order = sorted(release.sums, key=lambda r: (r.startswith("update/"), r == "update/auto_update.txt", r))
        for rel in order:
            dst = os.path.join(root, *rel.split("/"))
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            print(f"  {rel} ({release.size(rel) >> 20} MiB)" if release.size(rel) >= 1 << 20 else f"  {rel}")
            copy_verified(release, rel, dst)
        with release.open("SHA256SUMS") as src, open(os.path.join(root, "SHA256SUMS"), "wb") as f:
            shutil.copyfileobj(src, f)

        pub = stick_ssh_key(a.ssh_key)
        with open(os.path.join(root, "hy320f", "authorized_keys"), "w", newline="\n") as f:
            f.write(pub + "\n")
            f.flush()
            os.fsync(f.fileno())
        if release.zip:
            release.zip.close()
    finally:
        if tmpdir:
            shutil.rmtree(tmpdir, ignore_errors=True)

    print("\nDone. Eject the stick, plug it straight into the switched-off projector")
    print("(no hub) and switch it on. INSTALL.txt on the stick has the details.")
    print(f"SSH later: ssh -i {os.path.expanduser(a.ssh_key)} root@<projector address>")


if __name__ == "__main__":
    main()
