#!/bin/bash
# Test 1 ("ref32"): the reference port's proven 32-bit H726 kernel
# (hoangphi01/h726-customOS, booted to a shell on an HY300 Ultra 2026-11-07),
# built unchanged except for a smoke-test /init that resets the board 30 s
# after reaching userspace. Purpose: prove the slot-B loop and the H726 kernel
# basics on THIS HY320F before testing our own arm64 images.
#
#   wsl -d hy320f-mainline -u root --exec bash /mnt/c/Tech/hy320f-mainline/ref32/build.sh
#
# Output: out/ref32/zImage-dtb (zImage + appended bring-up DTB).
set -euo pipefail
REF_COMMIT=1f92a59
HERE="$(cd "$(dirname "$0")" && pwd)"
REPO="$HERE/../upstream/h726-customOS"
W=/build/ref32
OUT="$HERE/../out/ref32"

G="git -c safe.directory=* -c core.filemode=false -c core.autocrlf=true -C $REPO"
got=$($G rev-parse --short=7 HEAD)
[ "$got" = "$REF_COMMIT" ] || { echo "reference repo at $got, expected $REF_COMMIT"; exit 1; }
[ -z "$($G status --porcelain kernel)" ] || { echo "reference kernel/ has local changes"; exit 1; }

echo ">> copy reference kernel/ (CRLF stripped from scripts)"
rm -rf "$W/src" && mkdir -p "$W/src"
cp -r "$REPO/kernel/." "$W/src/"
find "$W/src" -type f \( -name '*.sh' -o -name 'init' \) -exec sed -i 's/\r$//' {} +

echo ">> initramfs (reference /init + smoke reset)"
I="$W/initramfs"
rm -rf "$I" && mkdir -p "$I"/{bin,sbin,proc,sys,dev,etc}
install -m755 "$W/busybox/usr/bin/busybox" "$I/bin/busybox"
ln -s busybox "$I/bin/sh"
mknod "$I/dev/console" c 5 1
mknod "$I/dev/null" c 1 3
# Insert the smoke block right before the final interactive shell.
awk '
/^exec \/bin\/busybox sh/ {
	print "# --- HY320F smoke test (added by hy320f-mainline/ref32) ---"
	print "echo \"smoke test: rebooting in 30 s\""
	print "/bin/busybox sleep 30"
	print "/bin/busybox reboot -f"
	print "/bin/busybox sleep 5"
	print "echo b > /proc/sysrq-trigger"
}
{ print }' "$W/src/initramfs/init" > "$I/init"
chmod 755 "$I/init"
grep -q 'reboot -f' "$I/init"
head -1 "$I/init" | grep -qx '#!/bin/busybox sh'

echo ">> reference build.sh (HEARTBEAT=1 = earlycon + appended DTB + initramfs)"
HEARTBEAT=1 INITRAMFS="$I" bash "$W/src/build.sh" "$W" > "$W/build.log" 2>&1 || { tail -40 "$W/build.log"; exit 1; }

K="$W/linux-6.16.7"
grep -qx 'CONFIG_ARM_PSCI=y' "$K/.config" || { echo "no PSCI: reboot -f could not reset"; exit 1; }
grep -E '^CONFIG_(PANIC_TIMEOUT|CMDLINE|INITRAMFS_SOURCE)=' "$K/.config"
mkdir -p "$OUT"
cp "$K/arch/arm/boot/zImage-dtb" "$K/.config" "$OUT/"
sha256sum "$OUT/zImage-dtb"
ls -la "$OUT"
