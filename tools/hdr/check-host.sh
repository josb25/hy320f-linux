#!/bin/bash
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
tmp=$(mktemp -d /tmp/h726-hdr-check.XXXXXX)
trap 'rm -f "$tmp/hist" "$tmp/meta" "$tmp/p010"; rmdir "$tmp"' EXIT
flags=(-O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined)
gcc "${flags[@]}" -I"$ROOT/kernel/drivers/gpu/drm/tiny" "$HERE/test-hist.c" -o "$tmp/hist"
"$tmp/hist"
gcc "${flags[@]}" "$HERE/test-reference-metadata.c" -o "$tmp/meta"
"$tmp/meta"
gcc "${flags[@]}" "$HERE/test-p010-stage.c" -o "$tmp/p010"
"$tmp/p010"
python3 "$HERE/gen-reference.py" --check
python3 "$HERE/pq-pattern.py" --check
python3 -m unittest discover -s "$HERE" -p 'test_*.py' -v
python3 -m unittest discover -s "$ROOT/tools/android-re" -p 'test_elf_relocs.py' -v
