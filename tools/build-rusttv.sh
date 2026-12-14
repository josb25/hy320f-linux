#!/bin/bash
# Cross-build the RustTV Linux launcher + RemoteDesktop portal for HY320F (aarch64)
# and stage the binaries + themes into out/rusttv/ for tools/mkrootfs.sh.
#
# Prerequisites on Debian/Ubuntu x86_64 host (or WSL2):
#   - Rust toolchain (rustup) with target aarch64-unknown-linux-gnu
#   - gcc-aarch64-linux-gnu, g++-aarch64-linux-gnu, pkg-config, clang
#   - arm64 dev libraries:
#       dpkg --add-architecture arm64 && apt-get update
#       apt-get install -y libfontconfig1-dev:arm64 libfreetype-dev:arm64 \
#         libwayland-dev:arm64 libxkbcommon-dev:arm64 libdbus-1-dev:arm64 \
#         libudev-dev:arm64 libgl1-mesa-dev:arm64 libegl1-mesa-dev:arm64
#
# Environment overrides:
#   RUSTTV_REPO   Git URL (default: https://github.com/josb25/rusttv.git)
#   RUSTTV_BRANCH Branch/tag to build (default: hy320f)
#   RUSTTV_DIR    Existing local checkout (skips cloning if set)
#   OUT           Output directory (default: <repo>/out/rusttv)
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/.." && pwd)"
OUT="${OUT:-$ROOT/out/rusttv}"
WORK="${WORK:-/build}"
RUSTTV_REPO="${RUSTTV_REPO:-https://github.com/josb25/rusttv.git}"
RUSTTV_BRANCH="${RUSTTV_BRANCH:-hy320f}"
RUSTTV_DIR="${RUSTTV_DIR:-$WORK/rusttv}"

mkdir -p "$WORK" "$OUT"

if [ ! -d "$RUSTTV_DIR/.git" ]; then
	echo ">> cloning $RUSTTV_REPO (branch $RUSTTV_BRANCH)"
	git clone --depth 1 --branch "$RUSTTV_BRANCH" "$RUSTTV_REPO" "$RUSTTV_DIR"
else
	echo ">> using existing RustTV checkout at $RUSTTV_DIR"
fi

if ! command -v cargo >/dev/null 2>&1; then
	echo "error: cargo not found; install Rust via https://rustup.rs and run:"
	echo "  rustup target add aarch64-unknown-linux-gnu"
	exit 1
fi

export CARGO_TARGET_AARCH64_UNKNOWN_LINUX_GNU_LINKER="${CARGO_TARGET_AARCH64_UNKNOWN_LINUX_GNU_LINKER:-aarch64-linux-gnu-gcc}"
export CC_aarch64_unknown_linux_gnu="${CC_aarch64_unknown_linux_gnu:-aarch64-linux-gnu-gcc}"
export CXX_aarch64_unknown_linux_gnu="${CXX_aarch64_unknown_linux_gnu:-aarch64-linux-gnu-g++}"
export PKG_CONFIG_ALLOW_CROSS=1
export PKG_CONFIG_LIBDIR="/usr/lib/aarch64-linux-gnu/pkgconfig:/usr/share/pkgconfig"

echo ">> building rusttv-launcher-linux and rusttv-portal (aarch64-unknown-linux-gnu)"
cd "$RUSTTV_DIR"
if command -v rustup >/dev/null 2>&1; then
	rustup target add aarch64-unknown-linux-gnu
fi
cargo build --release \
	--target aarch64-unknown-linux-gnu \
	-p rusttv-launcher \
	--features linux,gpu-skia \
	--bin rusttv-launcher-linux \
	--bin rusttv-portal

TARGET_DIR="${CARGO_TARGET_DIR:-$RUSTTV_DIR/target}/aarch64-unknown-linux-gnu/release"
install -m755 "$TARGET_DIR/rusttv-launcher-linux" "$OUT/rusttv-launcher-linux"
install -m755 "$TARGET_DIR/rusttv-portal" "$OUT/rusttv-portal"

if [ -d "$RUSTTV_DIR/themes" ]; then
	rm -rf "$OUT/themes"
	mkdir -p "$OUT/themes"
	for item in "$RUSTTV_DIR/themes"/*.toml "$RUSTTV_DIR/themes"/*.svg "$RUSTTV_DIR/themes"/*-pro; do
		[ -e "$item" ] && cp -a "$item" "$OUT/themes/"
	done
fi

echo ">> staged RustTV binaries and themes in $OUT"
ls -lh "$OUT/rusttv-launcher-linux" "$OUT/rusttv-portal"
