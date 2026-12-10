#!/bin/bash
# Cross-build bounded SVP experiments with the existing v4l2-request FFmpeg.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
OUT="${OUT:-$ROOT/out/svp-next}"
PREFIX="${FFMPEG_PREFIX:-/build/ffmpeg/install/opt/hy320f-ffmpeg}"
CC="${CC:-aarch64-linux-gnu-gcc}"
mkdir -p "$OUT"
common=(-O2 -Wall -Wextra -Werror -I/usr/include/libdrm)
ffmpeg=(-I"$PREFIX/include" -L"$PREFIX/lib" -Wl,-rpath-link,"$PREFIX/lib"
        -Wl,-rpath,/opt/hy320f-ffmpeg/lib -lavformat -lavcodec -lavutil -ldrm)
"$CC" "${common[@]}" "$HERE/nv12-plane.c" -ldrm -o "$OUT/nv12-plane"
for tool in drm-decode-probe svp-video; do
    "$CC" "${common[@]}" "$HERE/$tool.c" "${ffmpeg[@]}" -o "$OUT/$tool"
done
install -m755 "$HERE/run-kms.py" "$OUT/run-kms.py"
sha256sum "$OUT"/nv12-plane "$OUT"/drm-decode-probe "$OUT"/svp-video "$OUT"/run-kms.py
