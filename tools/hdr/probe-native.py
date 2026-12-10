#!/usr/bin/env python3
"""Explore saved HDR programming against live-reference files; offline only.

This is a research tool, not a register replay program. Vendor math executes
in simulated RAM; numeric matches do not establish safe hardware sequencing.
"""
import argparse
import importlib.util
import json
import os
import math
from pathlib import Path
import struct

ROOT=Path(__file__).resolve().parents[2]
ST=0x51428


def page(path,mode):
    values={}
    for line in path.read_text(encoding='utf-8').splitlines():
        w=line.split()
        if not w:continue
        values[int(w[0],16)]=int(w[w.index(mode)+1],16)
    return values


def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--out',type=Path,required=True)
    p.add_argument('--adaptive',action='store_true');p.add_argument('--context',choices=['none','panel','virtual','histogram'],default='none')
    p.add_argument('--synthetic-histogram',choices=['black','gray-bars','highlight'])
    args=p.parse_args()
    if args.adaptive and not args.synthetic_histogram:
        p.error('adaptive research requires an explicit synthetic histogram; saved captures have no 0x05080000 bins')
    if args.synthetic_histogram and (not args.adaptive or args.context!='histogram'):
        p.error('synthetic histogram needs --adaptive --context histogram')
    os.environ['DP_EMU_STRICT']='1'
    os.environ['DPLIB']=str(ROOT/'work/android-vendor/lib/lib_dp_app.so')
    spec=importlib.util.spec_from_file_location('hdr_native',ROOT/'tools/android-re/emu.py')
    e=importlib.util.module_from_spec(spec);spec.loader.exec_module(e)
    initial=bytes(e.mu.mem_read(0,(e.top+4095)&~4095))
    ref=ROOT/'docs/logs/2026-11-11-android-svp-regs/05140.txt'
    sdr=page(ref,'sdr');hdr=page(ref,'hdr10')
    virtual=page(ref.with_name('05001.txt'),'hdr10')
    output=[]
    for seed_sdr in [False,True]:
        for matrix in [0,1]:
            for peak in [1000,2000,4000,10000]:
                e.mu.mem_write(0,initial)
                e.mu.mem_write(0x05140000,bytes(0x1000))
                if seed_sdr:
                    for a,value in sdr.items():e.w32(a,value)
                e.log.clear();e.calls.clear();e.unknown.clear()
                e.call(0x3788c)
                packet=e.DATA+0xe0000
                e.mu.mem_write(packet,bytes(32))
                e.w32(packet+0x10,1000*10000);e.w16(packet+0x18,peak)
                e.call(0x354b4,0,packet)
                e.w16(ST+6,peak);e.w16(ST+8,1000);e.w8(ST+2,matrix)
                if args.context!='none':
                    e.call(0x34d60)
                    for a in [0x05001400,0x05001408,0x0500140c]:e.w32(a,virtual[a])
                    if args.context in ('virtual','histogram'):e.call(0x3309c,ST)
                    if args.context=='histogram':
                        for a,value in hdr.items():e.w32(a,value)
                if args.synthetic_histogram:
                    # Deliberate simulation: not a recovered live histogram or calibration.
                    pqspec=importlib.util.spec_from_file_location('probe_pq',ROOT/'tools/hdr/pq-pattern.py')
                    pq=importlib.util.module_from_spec(pqspec);pqspec.loader.exec_module(pq)
                    bins=[0]*256
                    if args.synthetic_histogram=='black':bins[0]=1920*1088
                    elif args.synthetic_histogram=='highlight':
                        bins[0]=1920*1088-1920;bins[int(pq.encode(1000)*1023)//4]=1920
                    else:
                        for n in [0,.1,1,10,100,203,400,1000]:bins[int(pq.encode(n)*1023)//4]+=240*1080
                        bins[0]+=1920*8
                    assert sum(bins)==1920*1088
                    e.w32(0x05040014,0);e.w32(0x0504011c,1088<<16);e.w32(0x05040120,1920<<16)
                    e.w32(0x05040180,int(pq.encode(1000)*1023)<<16);e.w32(0x050401c0,1<<13)
                    for i,n in enumerate(bins):e.w32(0x05080000+4*i,n)
                state_before=bytes(e.mu.mem_read(ST,0x132)).hex()
                e.log.clear();e.calls.clear()
                e.call(0x3704c if args.adaptive else 0x3683c,1)
                if e.unknown:raise ValueError('unmodelled imports: '+str(e.unknown))
                result=e.regs_final(e.log)
                comparable={a:v for a,v in result.items() if a in hdr}
                differences={f'{a:08x}':{'native':v,'live':hdr[a]} for a,v in comparable.items() if v!=hdr[a]}
                case={'adaptive':args.adaptive,'context':args.context,'seed_sdr':seed_sdr,'matrix':matrix,'maxcll':peak,
                      'synthetic_histogram':args.synthetic_histogram,'live_context_complete':False,
                      'matches':len(comparable)-len(differences),'compared':len(comparable),
                      'state_before':state_before,'state_after':bytes(e.mu.mem_read(ST,0x132)).hex(),
                      'differences':differences,
                      'registers':{f'{a:08x}':v for a,v in result.items()}}
                output.append(case)
                print(f'seed_sdr={seed_sdr} matrix={matrix} maxcll={peak}: {case["matches"]}/{case["compared"]}',flush=True)
    args.out.write_text(json.dumps({'offline_only':True,'applied_to_hardware':False,'validated_hdr_profile':False,
                                     'warning':'No coherent live histogram was captured; comparison counts are research only',
                                     'cases':output},indent=2)+'\n',encoding='utf-8')


if __name__=='__main__':main()
