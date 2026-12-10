#!/bin/bash
# Host-only comparison; never contacts a projector or Jellyfin server.
set -euo pipefail
if [ "$#" != 2 ]; then echo "usage: $0 FIXTURE_DIRECTORY NEW_OUTPUT_DIRECTORY"; exit 2; fi
fixture="$(realpath "$1")"
out="$2"
mkdir "$out"
clip="$fixture/hevc-hdr10-reference.mp4"
echo "ca87b2bd88e8748098e6d04d97b7de2d68466abc2b6cb8ab2183a7bbfe905a0f  $clip" | sha256sum -c -
ffmpeg -hide_banner -loglevel error -i "$clip" -frames:v 1 -vf \
 'zscale=transfer=linear:npl=100,format=gbrpf32le,zscale=primaries=bt709,tonemap=tonemap=mobius:param=0.3:desat=0:peak=10,zscale=transfer=bt709:matrix=bt709:range=limited,format=yuv420p' \
 -f rawvideo "$out/sdr-mobius-nominal100.yuv"
ffmpeg -hide_banner -loglevel error -f rawvideo -pixel_format yuv420p -video_size 1920x1080 \
 -color_range tv -colorspace bt709 -color_trc bt709 -color_primaries bt709 \
 -i "$out/sdr-mobius-nominal100.yuv" -frames:v 1 "$out/sdr-mobius-nominal100.png"
ffmpeg -version > "$out/ffmpeg-version.txt"
python3 - "$out" <<'PY'
import hashlib,json,sys
from pathlib import Path
p=Path(sys.argv[1]);raw=(p/'sdr-mobius-nominal100.yuv').read_bytes()
assert len(raw)==1920*1080*3//2
gray=[raw[540*1920+120+i*240] for i in range(8)]
assert gray==sorted(gray) and gray[0]==16 and gray[-1]>=230 and len(set(gray))>=7,gray
assert set(raw[1920*1080:])=={128}
report={'offline_only':True,'displayed_on_projector':False,'algorithm':'Mobius, FFmpeg/zimg float linear-light pipeline',
        'nominal_sdr_nits':100,'source_peak_nits':1000,'gray_y_limited':gray,
        'limits':['comparison only; different curve/gamut/gamma from vendor SVP',
                  'no projector luminance calibration or SVP correctness established'],
        'sha256':{f.name:hashlib.sha256(f.read_bytes()).hexdigest() for f in p.iterdir() if f.is_file()}}
(p/'reference.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
print('Independent software HDR-to-SDR reference: monotonic neutral gray and legal levels passed',gray)
PY
