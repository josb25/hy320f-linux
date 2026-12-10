#!/usr/bin/env python3
"""Compare an unconnected capture IRQ handshake with saved ARM code in RAM."""
import argparse
import hashlib
import json
from pathlib import Path
import random
import struct
import subprocess
import tempfile
from elftools.elf.elffile import ELFFile
from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE, UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE
from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC

ROOT=Path(__file__).resolve().parents[2]
SHA='895a8fad24bb71735b87d6dca5dba1b1ce46168e620e4183b99b3920594c03da'
BASE=0x1000000
GLOBAL=0x2000000
STACK=0x3000000
OUTPUT=0x4000000
MMIO=0x6140000
STOP=BASE+0xf000


def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--out',type=Path,required=True);args=p.parse_args()
    module=ROOT/'work/android-vendor/vs-display.ko'
    if hashlib.sha256(module.read_bytes()).hexdigest()!=SHA:p.error('unsupported saved module')
    with module.open('rb') as f:
        elf=ELFFile(f);text=bytearray(elf.get_section_by_name('.text').data())
        data=elf.get_section_by_name('.data').data()
        if struct.unpack_from('<4I',data,0x454)!=(0x3550,0x36a4,0x37a8,0x38b0):
            raise ValueError('capture operation table changed')
    # Only these two relocations are used by this one function. No constructor
    # or general kernel routine runs; profiling is skipped with its special ABI.
    for off,imm in [(0x38c4,GLOBAL&65535),(0x38cc,GLOBAL>>16)]:
        word=struct.unpack_from('<I',text,off)[0]
        word=(word&~0x000f0fff)|((imm>>12)<<16)|(imm&4095)
        struct.pack_into('<I',text,off,word)
    mu=Uc(UC_ARCH_ARM,UC_MODE_ARM)
    for addr,size in [(BASE,0x10000),(GLOBAL,0x1000),(STACK,0x10000),(OUTPUT,0x1000),(MMIO,0x1000)]:mu.mem_map(addr,size)
    mu.mem_write(BASE,bytes(text))
    mu.mem_write(GLOBAL+0x1c,struct.pack('<II',0x06800000,0x06000000))
    state={}
    def code(uc,address,size,unused):
        if address==STOP:uc.emu_stop();state['returned']=True
        elif address==BASE+0x38c0:
            uc.reg_write(UC_ARM_REG_SP,uc.reg_read(UC_ARM_REG_SP)+4)
            uc.reg_write(UC_ARM_REG_PC,address+4)
        elif not BASE+0x38b0<=address<BASE+0x39b4:
            raise ValueError(f'unexpected native code {address:x}')
    def read(uc,access,address,size,value,unused):
        if size!=4 or address not in (MMIO+0x100,MMIO+0xc):raise ValueError('unexpected register read')
        index=state['reads'];expected=MMIO+0x100 if index==0 else MMIO+0xc
        if address!=expected or index>=8:raise ValueError('unexpected register read order')
        value=state['values'][index];state['reads']+=1
        uc.mem_write(address,struct.pack('<I',value))
        state['log'].append(['R',0x06940000+address-MMIO,value])
    def write(uc,access,address,size,value,unused):
        if address!=MMIO+0xc or size!=4:raise ValueError('unexpected register write')
        state['log'].append(['W',0x0694000c,value])
    mu.hook_add(UC_HOOK_CODE,code)
    mu.hook_add(UC_HOOK_MEM_READ,read,begin=MMIO,end=MMIO+0xfff)
    mu.hook_add(UC_HOOK_MEM_WRITE,write,begin=MMIO,end=MMIO+0xfff)
    rng=random.Random(726);cases=[]
    for status in range(256):cases.append([status]+[0xa5ffff00]*7)
    for _ in range(128):cases.append([rng.getrandbits(32) for _ in range(8)])
    digest=hashlib.sha256()
    source=ROOT/'tools/hdmi/test-cap-irq.c';header=ROOT/'kernel/drivers/media/platform/sunxi/hdmirx/h726-cap-irq.h'
    with tempfile.TemporaryDirectory(prefix='cap-irq-') as tmp:
        exe=Path(tmp)/'check'
        subprocess.run(['gcc','-O2','-Wall','-Wextra','-Werror','-I'+str(header.parent),str(source),'-o',str(exe)],check=True)
        subprocess.run([str(exe)],check=True)
        for values in cases:
            state.update(values=values,reads=0,log=[],returned=False)
            mu.mem_write(OUTPUT,bytes(32));mu.reg_write(UC_ARM_REG_R0,OUTPUT)
            mu.reg_write(UC_ARM_REG_SP,STACK+0xff00);mu.reg_write(UC_ARM_REG_LR,STOP)
            mu.emu_start(BASE+0x38b0,STOP+4,count=1000)
            if not state['returned'] or state['reads']!=8:raise ValueError('native call did not return correctly')
            count=mu.reg_read(UC_ARM_REG_R0)
            if count>5:raise ValueError('invalid native event count')
            ids=list(struct.unpack('<'+'I'*count,bytes(mu.mem_read(OUTPUT,4*count)))) if count else []
            lines=subprocess.check_output([str(exe),*[str(v) for v in values]],text=True).splitlines()
            actual=[[x[0],int(x[1]),int(x[2])] for x in (line.split() for line in lines[:-1])]
            actual_ids=[int(v) for v in lines[-1].split()[1:]]
            if actual!=state['log'] or actual_ids!=ids:raise ValueError(f'native/C mismatch: {values}')
            digest.update(json.dumps([values,actual,ids]).encode())
    report={'result':'PASS','offline_only':True,'applied_to_hardware':False,'cases':len(cases),
            'io_failure_positions':11,'case_results_sha256':digest.hexdigest(),
            'source_sha256':{str(f.relative_to(ROOT)):hashlib.sha256(f.read_bytes()).hexdigest() for f in [module,source,header,Path(__file__)]},
            'limits':['Native IDs 0..4 have no validated frame-completion meaning.',
                      'IRQ acknowledgement requires powered exclusive capture ownership.',
                      'No DMA setup, Linux buffer completion, source-loss recovery or display retirement.']}
    args.out.write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
    print(f'PASS: {len(cases)} native/C capture IRQ cases, all ordered reads/writes and IDs')


if __name__=='__main__':main()
