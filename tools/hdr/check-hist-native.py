#!/usr/bin/env python3
"""Compare decoded histogram fields/bins with saved native ARM code; offline."""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import random
import struct
import subprocess
import tempfile

ROOT=Path(__file__).resolve().parents[2]


def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--out',type=Path,required=True);args=p.parse_args()
    os.environ['DPLIB']=str(ROOT/'work/android-vendor/lib/lib_dp_app.so');os.environ['DP_EMU_STRICT']='1'
    spec=importlib.util.spec_from_file_location('hist_native',ROOT/'tools/android-re/emu.py')
    e=importlib.util.module_from_spec(spec);spec.loader.exec_module(e)
    header=ROOT/'kernel/drivers/gpu/drm/tiny/h726-hdr-hist.h';source=ROOT/'tools/hdr/test-hist.c'
    rng=random.Random(0x726);seeds=[0,1,255,0x55555555,0xaaaaaaaa,0xffffffff]+[rng.randrange(2**32) for _ in range(18)]
    cases=[]
    with tempfile.TemporaryDirectory(prefix='h726-hist-') as tmp:
        executable=Path(tmp)/'hist'
        subprocess.run(['gcc','-O2','-Wall','-Wextra','-Werror','-I'+str(header.parent),str(source),'-o',str(executable)],check=True)
        for seed in seeds:
            state=seed
            def next_value():
                nonlocal state
                state=(state*1664525+1013904223)&0xffffffff
                return state
            control=next_value()&~0x8000;peak=next_value();scene=next_value()
            bins=[next_value() for _ in range(256)]
            e.w32(0x05040014,control);e.w32(0x0504011c,1088<<16);e.w32(0x05040120,1920<<16)
            e.w32(0x05040180,peak);e.w32(0x050401c0,scene)
            for i,value in enumerate(bins):e.w32(0x05080000+4*i,value)
            destination=e.DATA+0xe1000;e.mu.mem_write(destination,bytes(1035))
            e.log.clear();e.unknown.clear();e.call(0x32f70,destination)
            if e.unknown:raise ValueError('unexpected import')
            data=bytes(e.mu.mem_read(destination,1035))
            expected=list(struct.unpack_from('<5HB',data))+list(struct.unpack_from('<256I',data,11))+[e.r32(0x05040014)]
            actual=[int(v) for v in subprocess.check_output([str(executable),str(seed)],text=True).split()]
            if actual!=expected:raise ValueError(f'histogram mismatch for seed {seed}')
            if e.r32(0x05040014)!=control:raise ValueError('native latch did not release')
            cases.append({'seed':seed,'bins_compared':256,'fields_compared':6})
    files=[header,source,ROOT/'tools/android-re/emu.py',ROOT/'work/android-vendor/lib/lib_dp_app.so',Path(__file__)]
    report={'offline_only':True,'applied_to_hardware':False,'result':'PASS','case_count':len(cases),'cases':cases,
            'sha256':{f.name:hashlib.sha256(f.read_bytes()).hexdigest() for f in files},
            'limits':['simulated register RAM; actual latch/count/coherency semantics unvalidated',
                      'no live histogram captured; synthetic bins do not establish HDR correctness']}
    args.out.write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
    print(f'PASS: {len(cases)} native/C histogram comparisons, all 256 bins and fields; offline only')


if __name__=='__main__':main()
