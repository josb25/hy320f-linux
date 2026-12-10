#!/usr/bin/env python3
"""Numerically qualify float16/sqrt-grid lookup against independent PQ math."""
import argparse
import ctypes
import hashlib
import json
import math
from pathlib import Path
import struct
import subprocess
import tempfile

ROOT=Path(__file__).resolve().parents[2]


def encode(n):
    z=(n/10000)**(2610/16384)
    return ((3424/4096+(2413/128)*z)/(1+(2392/128)*z))**(2523/32)


def decode(q):
    z=q**(32/2523)
    return 10000*(max(z-3424/4096,0)/(2413/128-(2392/128)*z))**(16384/2610)


def curve(n,source,target):
    peak=encode(source);maximum=encode(target)/peak;knee=1.5*maximum-0.5
    v=encode(n)/peak
    if v>=knee:
        t=(v-knee)/(1-knee)
        # Hermite basis evaluated independently from the C polynomial.
        v=knee*(1+2*t)*(1-t)**2+(1-knee)*t*(1-t)**2+maximum*t*t*(3-2*t)
    return decode(v*peak)/target


def gamma_code(v):return 255*max(v,0)**(1/2.2)


def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--out',type=Path,required=True);a=p.parse_args()
    header=Path(__file__).with_name('bt2390-lut.h')
    reports=[]
    with tempfile.TemporaryDirectory(prefix='bt2390-lut-') as tmp:
        t=Path(tmp);source=t/'check.c';lib=t/'check.so'
        source.write_text('#include "bt2390-lut.h"\nint generate(float *p, size_t n, double s, double d) { return h726_bt2390_lut(p,n,s,d); }\n')
        subprocess.run(['gcc','-O2','-Wall','-Wextra','-Werror','-shared','-fPIC','-I'+str(header.parent),str(source),'-lm','-o',str(lib)],check=True)
        dll=ctypes.CDLL(str(lib));f=dll.generate;f.argtypes=[ctypes.POINTER(ctypes.c_float),ctypes.c_size_t,ctypes.c_double,ctypes.c_double];f.restype=ctypes.c_int
        table=(ctypes.c_float*4096)()
        for s,d in [(100,48),(203,80),(400,100),(600,100),(1000,48),(1000,80),(1000,100),(1000,203),(4000,100),(4000,203),(10000,48),(10000,100),(10000,1000)]:
            assert f(table,4096,s,d)==0
            half=[struct.unpack('e',struct.pack('e',v))[0] for v in table]
            assert all(math.isfinite(v) and -1e-6<=v<=1.001 for v in half)
            assert all(half[i]<=half[i+1] for i in range(4095))
            inputs={s*(i/40000)**2 for i in range(40001)}
            inputs.update(min(decode(i/1023),s) for i in range(1024))
            maximum=0;worst=None
            for n in inputs:
                x=math.sqrt(n/s)*4095;j=min(int(x),4094);w=x-j
                got=(1-w)*half[j]+w*half[j+1];expected=curve(n,s,d)
                error=abs(gamma_code(got)-gamma_code(expected))
                if error>maximum:maximum=error;worst=n
            reports.append({'source_nits':s,'target_nits':d,'input_cases':len(inputs),'max_gamma22_8bit_code_error':maximum,'worst_input_nits':worst})
        for s,d,n in [(99,48,4096),(10001,100,4096),(1000,1,4096),(1000,1000,4096),(1000,100,4095),(float('nan'),100,4096)]:
            before=bytes(table);assert f(table,n,s,d)==-1 and bytes(table)==before
    result={'result':'PASS' if max(r['max_gamma22_8bit_code_error'] for r in reports)<1 else 'FAIL',
            'table_samples':4096,'texture':'float16 with linear filtering','domain':'sqrt(linear/source_peak)',
            'profiles':reports,'header_sha256':hashlib.sha256(header.read_bytes()).hexdigest(),
            'limits':['Numerical component-curve qualification only; GPU shader pixels/timing still need validation.',
                      'Does not cover dynamic peak detection, calibration, gamut conversion or ten-bit display output.']}
    a.out.write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8');print(json.dumps(result,indent=2))
    if result['result']!='PASS':raise SystemExit(1)


if __name__=='__main__':main()
