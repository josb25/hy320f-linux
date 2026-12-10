#!/usr/bin/env python3
"""Check the offline emulator's soft-float import ABI and IEEE edge cases."""
import argparse
import hashlib
import importlib.util
import json
import math
import os
from pathlib import Path
import struct

ROOT=Path(__file__).resolve().parents[2]


def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--out',type=Path,required=True);args=p.parse_args()
    os.environ['DP_EMU_STRICT']='1';os.environ['DPLIB']=str(ROOT/'work/android-vendor/lib/lib_dp_app.so')
    spec=importlib.util.spec_from_file_location('math_native',ROOT/'tools/android-re/emu.py')
    e=importlib.util.module_from_spec(spec);spec.loader.exec_module(e)
    stub=e.STUB+0xfe000;e.mu.mem_write(stub,b'\x70\x47') # Thumb bx lr
    def fbits(x):return struct.unpack('<I',struct.pack('<f',x))[0]
    def fvalue(x):return struct.unpack('<f',struct.pack('<I',x))[0]
    cases=[('roundf',[.5],1),('roundf',[-.5],-1),('floorf',[float('inf')],float('inf')),
           ('floorf',[-float('inf')],-float('inf')),('ceilf',[float('nan')],float('nan')),
           ('powf',[0,-1],float('inf')),('powf',[2,10],1024),
           ('logf',[0],-float('inf')),('logf',[-1],float('nan')),('exp2f',[10],1024)]
    for name,values,expected in cases:
        e.stubs[stub]=name
        actual=fvalue(e.call(stub,*[fbits(v) for v in values]))
        if math.isnan(expected):assert math.isnan(actual)
        else:assert actual==expected,(name,actual,expected)
    e.stubs[stub]='pow'
    words=struct.unpack('<4I',struct.pack('<2d',2,10))
    low=e.call(stub,*words)
    actual=struct.unpack('<d',struct.pack('<II',low,e.rd(e.UC_ARM_REG_R1)))[0]
    assert actual==1024
    e.stubs[stub]='intentionally_unmodelled_import'
    try:e.call(stub)
    except RuntimeError as error:assert 'unmodelled' in str(error)
    else:raise AssertionError('strict unknown import accepted')
    e.stubs[stub]='dp_reg_p2v'
    try:e.call(stub,0x03003000)
    except ValueError as error:assert 'outside' in str(error)
    else:raise AssertionError('register aperture guard bypassed')
    files=[ROOT/'tools/android-re/emu.py',ROOT/'tools/android-re/elf-relocs.py',Path(__file__)]
    report={'result':'PASS','offline_only':True,'float_abi_cases':len(cases),'double_pow_abi':True,
            'strict_unknown_import_rejected':True,'outside_register_aperture_rejected':True,
            'sha256':{f.name:hashlib.sha256(f.read_bytes()).hexdigest() for f in files},
            'limits':['host glibc libm substitutes imports; no bit-identical Android Bionic libm claim',
                      'does not validate a tone curve or projector output']}
    args.out.write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
    print('PASS: float/double soft-float import ABI, IEEE NaN/infinity and strict import/aperture guards')


if __name__=='__main__':main()
