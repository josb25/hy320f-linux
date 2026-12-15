#!/bin/bash
# Turnkey build script for HY320F mainline Linux (kernel + boot images +
# Cedrus VA-API driver + RustTV launcher + Debian arm64 rootfs.img).
#
# Run as root on a Debian/Ubuntu x86_64 host or WSL2 distro (see INSTALL.md
# for the required apt packages and Rust target setup):
#
#   sudo ./tools/build-all.sh
#
# Optional environment variables:
#   SSH_PUBKEY    Path to SSH public key for root login (default: ~/.ssh/id_ed25519.pub)
#   LOCALE        Default locale in the rootfs (default: en_US.UTF-8)
#   WIFI_COUNTRY  Two-letter Wi-Fi regulatory code (default: US)
#   SKIP_VAAPI    Set to 1 to skip building libva-v4l2-request VA-API driver
#   SKIP_RUSTTV   Set to 1 to skip building RustTV (if out/rusttv/ is already populated)
#   RUSTTV_DIR    Use an existing local checkout of rusttv instead of cloning
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/.." && pwd)"

if [ "$(id -u)" -ne 0 ]; then
	echo "error: run as root (e.g. sudo ./tools/build-all.sh) so mmdebstrap and mke2fs can build the rootfs."
	exit 1
fi

echo "=== [1/5] Building Linux 6.18.62 arm64 kernel + modules (USBCON=1) ==="
USBCON=1 bash "$ROOT/kernel/build.sh"

echo "=== [2/5] Packing Android v4 boot / vendor_boot / init_boot images ==="
OUT="$ROOT/out/usbcon" bash "$ROOT/tools/pack.sh"

if [ "${SKIP_VAAPI:-0}" != 1 ]; then
	echo "=== [3/5] Cross-building libva-v4l2-request VA-API driver (Cedrus) ==="
	bash "$ROOT/tools/vaapi/build.sh"
else
	echo "=== [3/5] Skipping Cedrus VA-API build (SKIP_VAAPI=1) ==="
fi

if [ "${SKIP_RUSTTV:-0}" != 1 ]; then
	echo "=== [4/5] Cross-building RustTV launcher + portal + skins ==="
	bash "$ROOT/tools/build-rusttv.sh"
else
	echo "=== [4/5] Skipping RustTV build (SKIP_RUSTTV=1) ==="
fi

echo "=== [5/5] Building Debian arm64 rootfs image (VARIANT=rusttv) ==="
VARIANT=rusttv bash "$ROOT/tools/mkrootfs.sh"

cat <<EOF

====================================================================
Build complete! Output files:
  Boot images (flash to slot B via fastbootd):
    $ROOT/out/usbcon/boot-hy320f-arm64.img
    $ROOT/out/usbcon/vendor_boot-hy320f-arm64.img
    $ROOT/out/usbcon/init_boot-hy320f-arm64.img

  Root filesystem (copy to <USB drive>/hy320f/rootfs.img):
    $ROOT/out/rootfs/rootfs.img

See INSTALL.md for flashing and first-boot instructions.
====================================================================
EOF
