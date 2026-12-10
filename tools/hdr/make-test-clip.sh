#!/bin/bash
# Create an 8-second local HDR10/Main10 fixture; no device/network access.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
OUT=${1:?supply an ignored/private output directory}
mkdir -p "$OUT"
python3 "$HERE/pq-pattern.py" --out "$OUT/patterns"
clip="$OUT/hevc-hdr10-reference.mp4"
if [ -e "$clip" ]; then echo "Refusing to overwrite $clip" >&2; exit 1; fi
ffmpeg -hide_banner -loglevel error -stream_loop -1 -f rawvideo -pixel_format yuv420p10le \
  -video_size 1920x1080 -framerate 24 -i "$OUT/patterns/pq-gray10.yuv" \
  -t 8 -an -c:v libx265 -preset ultrafast -pix_fmt yuv420p10le \
  -color_primaries bt2020 -color_trc smpte2084 -colorspace bt2020nc -color_range tv \
  -x265-params 'pools=2:frame-threads=2:log-level=error:lossless=1:hdr10=1:repeat-headers=1:colorprim=bt2020:transfer=smpte2084:colormatrix=bt2020nc:master-display=G(13250,34500)B(7500,3000)R(34000,16000)WP(15635,16450)L(10000000,1):max-cll=1000,400' \
  -tag:v hvc1 -movflags +faststart "$clip"
ffprobe -v error -read_intervals '%+#1' -select_streams v:0 -show_streams -show_frames -of json "$clip" > "$OUT/clip-probe.json"
ffmpeg -hide_banner -loglevel error -i "$clip" -frames:v 1 -pix_fmt yuv420p10le -f rawvideo "$OUT/decoded-first.yuv"
cmp "$OUT/patterns/pq-gray10.yuv" "$OUT/decoded-first.yuv"
python3 "$HERE/validate-clip.py" "$OUT"
