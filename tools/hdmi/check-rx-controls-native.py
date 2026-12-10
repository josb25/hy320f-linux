#!/usr/bin/env python3
"""Compare generated control tables to independently executed native code."""
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import subprocess
import tempfile

ROOT=Path(__file__).resolve().parents[2]


def load(name, file):
    spec=importlib.util.spec_from_file_location(name,ROOT/'tools/hdmi'/file)
    module=importlib.util.module_from_spec(spec);spec.loader.exec_module(module)
    return module


def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('library',type=Path);p.add_argument('--out',type=Path,required=True);args=p.parse_args()
    native=load('rx_trace','trace-rx-init.py')
    compare=load('rx_compare','check-rx-native.py').compare
    spec=load('rx_controls','gen-rx-controls.py').SPEC
    with_arg=load('rx_collect','collect-rx-controls.py').WITH_ARG
    source=ROOT/'tools/hdmi/test-rx-controls.c'
    include=ROOT/'kernel/drivers/media/platform/sunxi/hdmirx'
    cases=[]
    with tempfile.TemporaryDirectory(prefix='h726-controls-') as tmp:
        executable=Path(tmp)/'controls'
        subprocess.run(['gcc','-O2','-Wall','-Wextra','-Werror','-I'+str(include),str(source),'-o',str(executable)],check=True)
        for command,(name,maximum) in enumerate(spec):
            for argument in range(maximum+1):
                for seed in [0,0x55,0xaa,0xff]:
                    r=native.trace(args.library,name,[argument] if name in with_arg else [],seed)
                    if r['reads'] or not r['native_register_helpers']:
                        raise ValueError('unexpected native reads or register-helper substitution')
                    operations=[({'phy':0,'link':1,'apll':2}[o['bank']],o['offset'],o['mask'],o['value']) for o in r['operations']]
                    compare(executable,[str(command),str(argument),str(seed)],operations,[tuple(w) for w in r['native_writes']],r['final_bytes'])
                    cases.append({'control':name,'argument':argument,'seed':seed,'operations':len(operations)})
    files=[args.library,args.library.with_name('lib_dp_reg.so'),include/'h726-rx-controls.h',include/'h726-rx-controls-data.h',source,
           ROOT/'tools/hdmi/trace-rx-init.py',ROOT/'tools/hdmi/gen-rx-controls.py',ROOT/'tools/hdmi/fixtures/rx-controls.json',Path(__file__)]
    report={'offline_only':True,'applied_to_hardware':False,'result':'PASS','case_count':len(cases),'cases':cases,
            'sha256':{f.name:hashlib.sha256(f.read_bytes()).hexdigest() for f in files},
            'limits':['no clock/reset/IRQ/firmware ownership or hardware settle-time validation',
                      'no complete state executor, capture path or HDMI activation']}
    args.out.write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
    print(f'PASS: {len(cases)} control native/C comparisons of operation order, every byte write and final bytes; offline only')


if __name__=='__main__':main()
