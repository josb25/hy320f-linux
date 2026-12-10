#!/usr/bin/env python3
"""Compare capture ring field programming with original ARM code in RAM."""
import argparse
import hashlib
import importlib.util
import itertools
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile

ROOT=Path(__file__).resolve().parents[2]
SHA='834e1faeb79a6da0fc7afabcaaad86ae11b1e5d9737f7ffacce35b2385cea679'


def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--out',type=Path,required=True);args=p.parse_args()
    library=ROOT/'work/android-vendor/lib/lib_dp_ma.so'
    if hashlib.sha256(library.read_bytes()).hexdigest()!=SHA:p.error('unsupported fixed-address stock library')
    os.environ['DPLIB']=str(library);os.environ['DP_EMU_STRICT']='1'
    spec=importlib.util.spec_from_file_location('cap_native',ROOT/'tools/android-re/emu.py')
    e=importlib.util.module_from_spec(spec);spec.loader.exec_module(e)
    if e.r32(0xf0ec)!=0x4ab1:raise ValueError('packed GetFb vtable relocation not applied')
    source=ROOT/'tools/hdmi/test-cap-plan.c';header=ROOT/'kernel/drivers/media/platform/sunxi/hdmirx/h726-cap-plan.h'
    count=0;digest=hashlib.sha256()
    with tempfile.TemporaryDirectory(prefix='h726-cap-') as tmp:
        exe=Path(tmp)/'cap'
        subprocess.run(['gcc','-O2','-Wall','-Wextra','-Werror','-I'+str(header.parent),str(source),'-o',str(exe)],check=True)
        subprocess.run([str(exe)],check=True)
        def check(arguments,function,packet,seed):
            nonlocal count
            raw=subprocess.check_output([str(exe),*[str(x) for x in arguments]],text=True)
            plan=[[int(x) for x in l.split()] for l in raw.splitlines()]
            expected=[];state={}
            for address,mask,value in plan:
                if address not in state:
                    initial=(seed*0x9e3779b9+address)&0xffffffff
                    e.w32(address,initial);state[address]=initial
                if value&~mask:raise ValueError('invalid masked update')
                state[address]=(state[address]&~mask)|value
                expected.append([address,state[address]])
            obj=e.DATA+0xd0000;data=e.DATA+0xd1000
            e.mu.mem_write(obj,bytes(0x100));e.mu.mem_write(data,packet)
            e.log.clear();e.unknown.clear();e.call(function,obj,data)
            actual=[[a,v] for kind,a,v in e.log]
            if actual!=expected or e.unknown:raise ValueError(f'native mismatch {arguments}: {actual} != {expected}')
            digest.update(json.dumps([arguments,expected]).encode());count+=1
        for seed,n in itertools.product([0,1,255,0x55555555,0xaaaaaaaa,0xffffffff],range(1,10)):
            rng=seed;ys=[];uvs=[]
            for _ in range(9):
                rng=(rng*1664525+1013904223)&0xffffffff;ys.append((rng&~15)>>4)
                rng=(rng*1664525+1013904223)&0xffffffff;uvs.append((rng&~15)>>4)
            check([seed,n],0x5818,struct.pack('<19I',n,*ys,*uvs),seed)
        address_count=count
        for mode,depth,index,seed in itertools.product(range(4),[0,1,3,9,15],[0,1,8,15],[0,255]):
            check([mode,depth,index],0x5b98,struct.pack('<4I',mode,depth,0,index),seed)
        # Stock ReturnFb is a constant-success routine, not a pin-release protocol.
        e.log.clear()
        if e.call(0x4f0c,e.DATA+0xd0000,3,e.DATA+0xd1000)!=1 or e.log:
            raise ValueError('stock ReturnFb contract changed')
    files=[source,header,Path(__file__),ROOT/'tools/android-re/emu.py',ROOT/'tools/android-re/elf-relocs.py',library]
    report={'result':'PASS','offline_only':True,'applied_to_hardware':False,
            'address_cases':address_count,'command_cases':count-address_count,
            'case_results_sha256':digest.hexdigest(),
            'sha256':{f.name:hashlib.sha256(f.read_bytes()).hexdigest() for f in files},
            'api_evidence':{'get_fb_vtable':{'slot':'0xf0ec','function':'0x4ab1','kind':'memory-agent index'},
                            'agent_3_constructor':'0x56a0 MaCapW stored at MaMgr+0xddc',
                            'return_fb':'0x4f0c returns constant success; no pin/refcount/frame retirement'},
            'limits':['masked field/order agreement only, no DMA start or hardware I/O',
                      'pitch, format, size, IOMMU and completion contracts remain unverified',
                      'native circular ring is not a V4L2 ownership/fencing protocol']}
    args.out.write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
    print(f'PASS: {address_count} capture-address and {count-address_count} command native/C cases; stock ReturnFb has no pinning')


if __name__=='__main__':main()
