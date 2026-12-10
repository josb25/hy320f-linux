#!/bin/bash
# Test clips for register dumps under stock Android: identical content,
# 4K HEVC Main10, 60 s; one HDR10 (PQ/BT.2020 + static metadata), one SDR BT.709.
set -euo pipefail
OUT=${1:-.}
SRC="testsrc2=size=3840x2160:rate=24:duration=60"
COMMON=(-hide_banner -loglevel error -y -f lavfi -i "$SRC" -pix_fmt yuv420p10le
        -c:v libx265 -preset ultrafast -crf 26 -tag:v hvc1 -movflags +faststart)
ffmpeg "${COMMON[@]}" \
  -color_primaries bt2020 -color_trc smpte2084 -colorspace bt2020nc -color_range tv \
  -x265-params "log-level=error:hdr10=1:repeat-headers=1:colorprim=bt2020:transfer=smpte2084:colormatrix=bt2020nc:master-display=G(13250,34500)B(7500,3000)R(34000,16000)WP(15635,16450)L(10000000,1):max-cll=1000,400" \
  "$OUT/hdr10-test.mp4"
ffmpeg "${COMMON[@]}" \
  -color_primaries bt709 -color_trc bt709 -colorspace bt709 -color_range tv \
  -x265-params "log-level=error:repeat-headers=1:colorprim=bt709:transfer=bt709:colormatrix=bt709" \
  "$OUT/sdr-test.mp4"
ls -l "$OUT"/hdr10-test.mp4 "$OUT"/sdr-test.mp4
