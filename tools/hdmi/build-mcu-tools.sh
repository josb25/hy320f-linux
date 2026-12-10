#!/bin/bash
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
OUT="${OUT:-$ROOT/out/hdmi-mcu-test}"
CC="${CC:-aarch64-linux-gnu-gcc}"
mkdir -p "$OUT"
for tool in mcu-stats mcu-query mcu-recent; do
    "$CC" -O2 -Wall -Wextra -Werror -I"$ROOT/kernel/include/uapi" \
        "$HERE/$tool.c" -o "$OUT/$tool"
done
sha256sum "$OUT/mcu-stats" "$OUT/mcu-query" "$OUT/mcu-recent"
