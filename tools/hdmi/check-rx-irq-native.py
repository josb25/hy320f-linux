#!/usr/bin/env python3
"""Compare IRQ access order and event bits with scripted native ARM reads.

Read scripts deliberately vary successive status reads. This is not a
simulation or proof of the hardware's acknowledgement/IRQ semantics.
"""
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import random
import subprocess
import tempfile

ROOT=Path(__file__).resolve().parents[2]
BASE=0x06840000


def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('library',type=Path);p.add_argument('--out',type=Path,required=True);args=p.parse_args()
    spec=importlib.util.spec_from_file_location('rx_irq_native',ROOT/'tools/hdmi/trace-rx-init.py')
    native=importlib.util.module_from_spec(spec);spec.loader.exec_module(native)
    source=ROOT/'tools/hdmi/test-rx-irq.c'
    header=ROOT/'kernel/drivers/media/platform/sunxi/hdmirx/h726-rx-irq.h'
    rng=random.Random(0x726)
    scenarios=[]
    for summary in range(256):
        for payload in [[0]*11,[255]*11,[rng.randrange(256) for _ in range(11)]]:
            scenarios.append([summary]+payload)
    for field in range(1,12):
        for bit in range(8):
            row=[0]*12;row[0]=0x9d;row[field]=1<<bit
            scenarios.append(row)
    digest=hashlib.sha256()
    with tempfile.TemporaryDirectory(prefix='h726-irq-native-') as tmp:
        executable=Path(tmp)/'irq'
        subprocess.run(['gcc','-O2','-Wall','-Wextra','-Werror','-I'+str(header.parent),str(source),'-o',str(executable)],check=True)
        for index,row in enumerate(scenarios):
            seed=[0,0x55,0xaa,0xff][index%4]
            reads={BASE+offset:row[i] for i,offset in enumerate([5,0x17,7,0xa9,0x19,0xe,0xf,0x11])}
            reads[BASE+0x13]=[row[8],row[9],row[11]];reads[BASE+0x422]=row[10]
            result=native.trace(args.library,'check_irq',[],seed,read_values=reads)
            output=subprocess.check_output([str(executable)]+[str(v) for v in row+[seed]],text=True)
            actual=[];writes=[];events=None
            for line in output.splitlines():
                fields=line.split();values=[int(v,16) for v in fields[1:]]
                if fields[0] in ['R','W','U']:
                    actual.append([fields[0],*values])
                elif fields[0]=='D':writes.append([BASE+values[0],values[1]])
                elif fields[0]=='E':events=values[0]
                else:raise ValueError('unexpected C output')
            expected=[[v[0],{'phy':0,'link':1,'apll':2}[v[1]],*v[2:]] for v in result['semantic_io']]
            if actual!=expected or writes!=result['native_writes'] or events!=result['result']:
                raise ValueError(f'IRQ mismatch: case={index}, row={row}, C={actual}/{writes}/{events}, native={expected}/{result["native_writes"]}/{result["result"]}')
            digest.update(json.dumps([row,seed,actual,writes,events],separators=(',',':')).encode())
    files=[args.library,args.library.with_name('lib_dp_reg.so'),source,header,
           ROOT/'tools/hdmi/trace-rx-init.py',Path(__file__)]
    report={'offline_only':True,'applied_to_hardware':False,'result':'PASS','case_count':len(scenarios),
            'scenario_seed':0x726,'trace_digest_sha256':digest.hexdigest(),
            'sha256':{f.name:hashlib.sha256(f.read_bytes()).hexdigest() for f in files},
            'limits':['scripted status bytes, not hardware W1C/IRQ behavior',
                      'no real IRQ, clock/reset or source ownership validation',
                      'event consumers and state-entry integration remain incomplete']}
    args.out.write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
    print(f'PASS: {len(scenarios)} native/C IRQ comparisons of interleaved accesses, byte writes and event bits; offline only')


if __name__=='__main__':main()
