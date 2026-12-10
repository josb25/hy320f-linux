#!/usr/bin/env python3
"""Offline translation of stock VideoLatency accounting, not photon latency.

Evidence: lib_dp_app.so GetIncapBufferDelay 0x1b244, GetDetnBufferDelay
0x1b232, GetPPBufferDelay 0x1b2ec, and CalculateDelay 0x1b348.
Reads saved snapshots only. Never changes buffering, registers or modes.
"""
import argparse
import json
from pathlib import Path

REGISTERS=(0x05000040,0x05000440,0x052c0340,0x052fff20,
           0x052ffd70,0x052ffd8c,0x052ffe70,0x052ffe8c)

def ring3_delay(offset):
    return 2 if offset==1 else 1 if offset==2 else 0

def account(registers,input_hz,source='hdmi'):
    if not isinstance(input_hz,int) or not 1<=input_hz<=240:
        raise ValueError('integer input rate 1..240 Hz required by stock model')
    missing=[f'{a:08x}' for a in REGISTERS if a not in registers]
    if missing: raise ValueError('missing registers: '+', '.join(missing))
    if source not in ('hdmi','vdec'): raise ValueError('source must be hdmi or vdec')
    nr=registers[0x05000440]
    mode=(nr>>8)&15; offset=(nr>>12)&15
    if source=='vdec': incap=1
    elif mode==3: incap=ring3_delay(offset)
    elif mode==4 and 1<=offset<=3: incap=4-offset
    else: incap=0
    detn=registers[0x05000040]&1
    pp_offset=(registers[0x052c0340]>>12)&15
    pp_bypass=bool(registers[0x052fff20] & 16)
    pp=ring3_delay(pp_offset) if mode==3 and not pp_bypass else 0
    def fraction(base):
        denominator=registers[base+0x70]&0xfffff
        return ((registers[base+0x8c]>>20)*1000)//denominator if denominator else 0
    read=fraction(0x052ffd00); main=fraction(0x052ffe00)
    buffer_ms=((incap+detn+pp)*1000+input_hz-1)//input_hz
    crtc_ms=(read+main+input_hz-1)//input_hz
    return {'kind':'stock accounting estimate, not measured input-to-photon latency',
            'source':source,'input_hz':input_hz,'nr_mode':mode,'nr_read_offset':offset,
            'pp_read_offset':pp_offset,'pp_bypass':pp_bypass,
            'input_ring_frames':incap,'deinterlace_frames':detn,'pp_ring_frames':pp,
            'read_crtc_frame_fraction_x1000':read,'main_crtc_frame_fraction_x1000':main,
            'buffer_accounting_ms':buffer_ms,'crtc_accounting_ms':crtc_ms,
            'stock_total_ms':buffer_ms+crtc_ms,
            'limits':'excludes source/display calibration; unsupported/inactive ring encodings return zero as stock does'}

def load(path,sample=0):
    text=path.read_text()
    if path.suffix=='.json':
        raw=json.loads(text)
        if 'samples' in raw: raw=raw['samples'][sample]
        return {int(a,16):int(v,16) if isinstance(v,str) else v for a,v in raw.items()}
    result={}
    for line in text.splitlines():
        if not line or line.startswith('#'): continue
        words=line.split()
        result[int(words[0],16)]=int(words[1],16)
    return result

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('snapshot',type=Path)
    p.add_argument('--input-hz',type=int,required=True)
    p.add_argument('--source',choices=['hdmi','vdec'],default='hdmi')
    p.add_argument('--sample',type=int,default=0)
    args=p.parse_args()
    print(json.dumps(account(load(args.snapshot,args.sample),args.input_hz,args.source),indent=2))

if __name__=='__main__': main()
