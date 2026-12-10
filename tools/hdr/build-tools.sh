#!/bin/bash
# Build local laboratory tools; does not install, flash or contact a projector.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
OUT="${OUT:-$ROOT/out/hdr-reference}"
export OUT
bash "$ROOT/tools/svp/build-tools.sh"
"${CC:-aarch64-linux-gnu-gcc}" -O2 -Wall -Wextra -Werror -I/usr/include/libdrm \
  "$HERE/nv12-hdr-pattern.c" -ldrm -o "$OUT/nv12-hdr-pattern"
sha256sum "$OUT/nv12-hdr-pattern"
