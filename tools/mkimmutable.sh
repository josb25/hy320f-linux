#!/bin/bash
# Convert a rootfs directory or ext4 rootfs.img into an immutable HY320F image
# pair: rootfs.erofs (or rootfs.sqsh) + state.img (persistent overlayfs state).
#
# Usage:
#   sudo ./tools/mkimmutable.sh <rootfs-dir-or-rootfs.img> [out-dir]
#
# Environment variables:
#   IMMUTABLE_FS   erofs (default, requires erofs-utils) or squashfs (squashfs-tools)
#   STATE_SIZE     Size of persistent state.img ext4 overlay (default: 1024M)
set -euo pipefail

if [ $# -lt 1 ]; then
	echo "usage: $0 <rootfs-dir-or-rootfs.img> [out-dir]" >&2
	exit 1
fi

SRC="$1"
HERE="$(cd "$(dirname "$0")" && pwd)"
OUT="${2:-$HERE/../out/immutable}"
IMMUTABLE_FS="${IMMUTABLE_FS:-erofs}"
STATE_SIZE="${STATE_SIZE:-1024M}"

mkdir -p "$OUT"

MNT=""
cleanup() {
	if [ -n "$MNT" ] && mountpoint -q "$MNT"; then
		umount "$MNT" || true
	fi
	[ -n "$MNT" ] && rmdir "$MNT" 2>/dev/null || true
}
trap cleanup EXIT

if [ -d "$SRC" ]; then
	ROOT_DIR="$SRC"
elif [ -f "$SRC" ]; then
	if [ "$(id -u)" -ne 0 ]; then
		echo "error: mounting $SRC requires root (run with sudo)" >&2
		exit 1
	fi
	MNT="$(mktemp -d /tmp/hy320f-imm-mnt.XXXXXX)"
	mount -o loop,ro "$SRC" "$MNT"
	ROOT_DIR="$MNT"
else
	echo "error: $SRC is neither a directory nor a regular file" >&2
	exit 1
fi

if [ ! -x "$ROOT_DIR/sbin/init" ]; then
	echo "error: $ROOT_DIR does not look like a Debian rootfs (missing /sbin/init)" >&2
	exit 1
fi

if [ "$IMMUTABLE_FS" = "erofs" ]; then
	if ! command -v mkfs.erofs >/dev/null 2>&1; then
		echo "error: mkfs.erofs not found (install erofs-utils, or set IMMUTABLE_FS=squashfs)" >&2
		exit 1
	fi
	IMG="$OUT/rootfs.erofs"
	rm -f "$IMG"
	echo ">> Building immutable EROFS image (zstd): $IMG"
	mkfs.erofs -zzstd "$IMG" "$ROOT_DIR"
elif [ "$IMMUTABLE_FS" = "squashfs" ]; then
	if ! command -v mksquashfs >/dev/null 2>&1; then
		echo "error: mksquashfs not found (install squashfs-tools)" >&2
		exit 1
	fi
	IMG="$OUT/rootfs.sqsh"
	rm -f "$IMG"
	echo ">> Building immutable SquashFS image (zstd): $IMG"
	mksquashfs "$ROOT_DIR" "$IMG" -comp zstd -noappend -no-progress
else
	echo "error: unsupported IMMUTABLE_FS=$IMMUTABLE_FS (expected erofs or squashfs)" >&2
	exit 1
fi

STATE_DIR="$(mktemp -d /tmp/hy320f-state.XXXXXX)"
mkdir -p "$STATE_DIR/upper" "$STATE_DIR/work"
STATE_IMG="$OUT/state.img"
rm -f "$STATE_IMG"
echo ">> Building persistent overlay state image ($STATE_SIZE): $STATE_IMG"
mke2fs -q -t ext4 -L hy320f-state -E lazy_itable_init=0,lazy_journal_init=0 \
	-d "$STATE_DIR" "$STATE_IMG" "$STATE_SIZE"
rm -rf "$STATE_DIR"

echo
echo "=== Immutable rootfs ready ==="
ls -lh "$IMG" "$STATE_IMG"
sha256sum "$IMG" "$STATE_IMG"
echo
echo "Copy both files to <USB drive>/hy320f/ (initramfs prefers rootfs.erofs/rootfs.sqsh over rootfs.img)."
