#!/usr/bin/env python3
"""Validate the prepared local Main10 fixture and its exact decoded pixels."""
from fractions import Fraction
import hashlib
import json
from pathlib import Path
import sys

folder=Path(sys.argv[1]);probe=json.loads((folder/'clip-probe.json').read_text(encoding='utf-8'))
stream=probe['streams'][0];frame=probe['frames'][0]
expected={'codec_name':'hevc','profile':'Main 10','width':1920,'height':1080,
          'pix_fmt':'yuv420p10le','color_space':'bt2020nc','color_transfer':'smpte2084',
          'color_primaries':'bt2020','color_range':'tv'}
for key,value in expected.items():
    if stream.get(key)!=value:raise ValueError(f'{key}: {stream.get(key)!r}, expected {value!r}')
side={s['side_data_type']:s for s in frame['side_data_list']}
md=side['Mastering display metadata'];cll=side['Content light level metadata']
if Fraction(md['max_luminance'])!=1000 or Fraction(md['min_luminance'])!=Fraction(1,10000):
    raise ValueError('unexpected mastering luminance')
if cll['max_content']!=1000 or cll['max_average']!=400:raise ValueError('unexpected CLL/FALL')
original=(folder/'patterns/pq-gray10.yuv').read_bytes();decoded=(folder/'decoded-first.yuv').read_bytes()
if decoded!=original:raise ValueError('lossless Main10 decoded pixels differ')
files=['hevc-hdr10-reference.mp4','patterns/pq-gray10.yuv','decoded-first.yuv','clip-probe.json']
report={'result':'PASS','offline_only':True,'displayed_on_projector':False,
        'fixture':expected,'mastering_max_nits':1000,'mastering_min_nits':'1/10000',
        'max_cll':1000,'max_fall':400,'software_decode_bit_exact':True,
        'sha256':{f:hashlib.sha256((folder/f).read_bytes()).hexdigest() for f in files}}
(folder/'clip-validation.json').write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
print('HDR fixture: lossless Main10, PQ/BT.2020 limited, exact metadata and decoded pixels passed')
