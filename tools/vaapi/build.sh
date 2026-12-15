#!/bin/bash
# Cross-build the Linux 6.x stateless V4L2-Request VA-API driver (aarch64)
# into out/vaapi/v4l2_request_drv_video.so.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
SRC="$HERE/libva-v4l2-request"
WORK="${WORK:-/build/vaapi}"
OUT="${OUT:-$ROOT/out/vaapi}"

mkdir -p "$WORK" "$OUT"

export PKG_CONFIG_LIBDIR="/usr/lib/aarch64-linux-gnu/pkgconfig:/usr/share/pkgconfig"

rm -rf "$WORK/build"
meson setup \
	--cross-file "$HERE/cross-aarch64.ini" \
	--buildtype=release \
	-Ddriverdir=/opt/hy320f-vaapi \
	"$WORK/build" \
	"$SRC"

ninja -C "$WORK/build"
install -m755 "$WORK/build/src/v4l2_request_drv_video.so" "$OUT/v4l2_request_drv_video.so"
aarch64-linux-gnu-strip --strip-unneeded "$OUT/v4l2_request_drv_video.so"

echo ">> staged $OUT/v4l2_request_drv_video.so"
ls -lh "$OUT/v4l2_request_drv_video.so"
