#!/usr/bin/env python3
"""Compare unconnected entry plans with stock native call/order decisions."""
import argparse
import hashlib
import importlib.util
import itertools
import json
from pathlib import Path
import struct
import subprocess
import tempfile

from unicorn import Uc,UC_ARCH_ARM,UC_MODE_ARM,UC_HOOK_CODE,UC_HOOK_MEM_WRITE
from unicorn.arm_const import UC_ARM_REG_R0,UC_ARM_REG_R1,UC_ARM_REG_R2,UC_ARM_REG_SP,UC_ARM_REG_LR,UC_ARM_REG_PC

ROOT=Path(__file__).resolve().parents[2]
spec=importlib.util.spec_from_file_location('entry_image',ROOT/'tools/hdmi/trace-rx-state.py')
native=importlib.util.module_from_spec(spec);spec.loader.exec_module(native)
STACK,OBJECT,CALLBACK,RETURN=native.STACK,native.OBJECT,native.CALLBACK,native.RETURN
METHODS={1:(0x9c8c,0x9d4a),2:(0x9d6c,0x9e04),3:(0x9e24,0x9eaa),
         4:(0x9ecc,0x9f66),5:(0x9f88,0xa048)}
# Called helper implementations are deliberately NOT executed by this check.
HELPERS={0x10d70:1,0xedec:2,0x10934:3,0xe7b4:4,0xcd90:5,
         0xee54:8,0xef38:9,0xdefc:10,0xefa0:11,0xf008:12,
         0x10dc0:14,0xec30:15,0xea34:16}
ARGUMENTS={1,3,4,15,16}


def trace(image,case):
    current,next_state,selected,callback,pending,colour,depth=case
    _,elf,_,plt=image
    mu=Uc(UC_ARCH_ARM,UC_MODE_ARM)
    loads=[s for s in elf.iter_segments() if s['p_type']=='PT_LOAD']
    top=max(s['p_vaddr']+s['p_memsz'] for s in loads)
    mu.mem_map(0,(top+4095)&~4095)
    for s in loads:mu.mem_write(s['p_vaddr'],s.data())
    mu.mem_map(STACK,0x10000);mu.mem_map(CALLBACK,0x20000)
    def put(off,v):mu.mem_write(OBJECT+off,struct.pack('<I',v))
    put(0,2);put(4,selected);put(8,current);put(0x28,2)
    put(0x34,colour);put(0x3c,depth);put(0xd8,pending)
    put(0xe4,CALLBACK|1 if callback else 0)
    mu.reg_write(UC_ARM_REG_SP,STACK+0xfff0);mu.reg_write(UC_ARM_REG_LR,RETURN|1)
    mu.reg_write(UC_ARM_REG_R0,OBJECT)
    events=[];callback_count=0
    def finish():
        mu.reg_write(UC_ARM_REG_R0,0);mu.reg_write(UC_ARM_REG_PC,mu.reg_read(UC_ARM_REG_LR))
    def hook(mu,a,size,user):
        nonlocal callback_count
        if a in HELPERS:
            op=HELPERS[a];arg=mu.reg_read(UC_ARM_REG_R0) if op in ARGUMENTS else 0
            events.append([op,arg]);finish()
        elif a==CALLBACK:
            callback_count+=1
            if mu.reg_read(UC_ARM_REG_R0)!=OBJECT+0x24 or mu.reg_read(UC_ARM_REG_R1)!=2:
                raise ValueError('unexpected callback ABI')
            if next_state==5:events.append([17,0])
            finish()
        elif a in plt:
            if plt[a] not in ('__strrchr_chk','dp_log_info'):raise ValueError('unexpected import '+plt[a])
            finish()
        elif not METHODS[next_state][0]<=a<METHODS[next_state][1]:
            raise ValueError(f'unexpected execution at {a:x}')
    def write(mu,access,a,size,value,user):
        if a==OBJECT+8:
            events.append([7,value])
        elif a==OBJECT+0x28:
            if value!=0:raise ValueError('unexpected signal status')
            events.append([6,callback])
        elif a==OBJECT+0xd8:
            if value!=0 or size!=1:raise ValueError('unexpected pending flag')
            events.append([13,0])
        elif OBJECT<=a<OBJECT+0x1000:raise ValueError(f'unexpected object write at {a:x}')
    mu.hook_add(UC_HOOK_CODE,hook);mu.hook_add(UC_HOOK_MEM_WRITE,write)
    mu.emu_start(METHODS[next_state][0]|1,RETURN,count=10000,timeout=1000000)
    if mu.reg_read(UC_ARM_REG_PC)&~1!=RETURN:raise ValueError('entry did not return')
    expected_callback=int(callback and current!=next_state and
                          (next_state==5 or next_state==1 and selected and current>=2))
    if callback_count!=expected_callback:raise ValueError('notification count mismatch')
    return events


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('library',type=Path);p.add_argument('--out',type=Path,required=True);args=p.parse_args()
    image=native.image(args.library);count=0;digest=hashlib.sha256()
    header=ROOT/'kernel/drivers/media/platform/sunxi/hdmirx/h726-rx-entry.h'
    source=ROOT/'tools/hdmi/test-rx-entry.c'
    with tempfile.TemporaryDirectory(prefix='h726-entry-') as tmp:
        exe=Path(tmp)/'entry'
        subprocess.run(['gcc','-O2','-Wall','-Wextra','-Werror','-I'+str(header.parent),str(source),'-o',str(exe)],check=True)
        subprocess.run([str(exe)],check=True)
        for case in itertools.product(range(6),range(1,6),range(2),range(2),range(2),[8,9,10,11,12],[4,5,6]):
            expected=trace(image,case)
            raw=subprocess.check_output([str(exe),*[str(v) for v in case]],text=True)
            actual=[[int(v) for v in l.split()] for l in raw.splitlines()]
            if actual!=expected:raise ValueError(f'case {case}: C {actual}, native {expected}')
            digest.update(json.dumps([case,actual]).encode());count+=1
    files=[header,source,Path(__file__),ROOT/'tools/hdmi/trace-rx-state.py',args.library]
    result={'result':'PASS','offline_only':True,'applied_to_hardware':False,'cases':count,
            'case_results_sha256':digest.hexdigest(),
            'sha256':{f.name:hashlib.sha256(f.read_bytes()).hexdigest() for f in files},
            'limits':['helper calls replaced, not receiver register execution',
                      'no clocks/reset/APLL/DDC/HDCP ownership or settling proof',
                      'no hardware executor or receiver enable supplied']}
    args.out.write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8')
    print(f'PASS: {count} native/C entry plans; exact helper, flag, state and callback order')


if __name__=='__main__':main()
