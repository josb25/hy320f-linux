#!/usr/bin/env python3
"""Offline native-code trace against simulated registers; no device access.

Only explicitly listed receiver setup/control functions are accepted. Unknown imports and direct
physical accesses fail; output is evidence, not a hardware-ready recipe.
"""
import argparse
import hashlib
from functools import lru_cache
import io
import json
import lzma
from pathlib import Path
import struct
import sys

from elftools.elf.elffile import ELFFile
from unicorn import Uc,UC_ARCH_ARM,UC_MODE_ARM,UC_HOOK_CODE,UC_HOOK_MEM_READ,UC_HOOK_MEM_WRITE,UC_MEM_WRITE
from unicorn.arm_const import UC_ARM_REG_R0,UC_ARM_REG_R1,UC_ARM_REG_R2,UC_ARM_REG_R3,UC_ARM_REG_SP,UC_ARM_REG_LR,UC_ARM_REG_PC

ROOT=Path(__file__).resolve().parents[2]
FUNCTIONS={'mac':'hdmirx_drv_mac_init','phy':'hdmirx_drv_phy_init','phase':'hdmirx_drv_phy_set_phase','eq':'hdmirx_drv_eq_init'}
CONTROL_FUNCTIONS={
    'port_select':'hdmirx_drv_port_select',
    'phy_reset':'hdmirx_drv_phy_reset',
    'aec':'hdmirx_drv_aec_enable',
    'irq':'hdmirx_drv_irq_enable',
    'tmds_reset':'hdmirx_drv_reset_tmds',
    'tmds_release':'hdmirx_drv_release_tmds',
    'idclk_toggle':'hdmirx_drv_toggle_pd_idclk',
    'sync_output':'hdmirx_drv_sync_enable_output',
    'video_output':'hdmirx_drv_video_enable_output',
    'icg':'hdmirx_drv_icg_enable',
    'output_channel':'hdmirx_drv_phy_set_output_channel',
    'scdc_reset':'hdmirx_drv_scdc_reset',
}
FUNCTIONS.update(CONTROL_FUNCTIONS)
FUNCTIONS['check_irq']='hdmirx_check_irq'
RANGES=[('phy',0x06800000,0x2000),('link',0x06840000,0x2000),('apll',0x06880000,0x100)]
HELPER=0x01000000
STACK,RETURN=0x20000000,0x0fff0000

@lru_cache(maxsize=4)
def load_library(path):
    raw=path.read_bytes();elf=ELFFile(io.BytesIO(raw))
    debug=elf.get_section_by_name('.gnu_debugdata')
    local={}
    if debug:
        decoder=lzma.LZMADecompressor()
        data=decoder.decompress(debug.data(),max_length=16*1024*1024)
        if not decoder.eof:raise ValueError('debug data exceeds limit')
        symbols=ELFFile(io.BytesIO(data)).get_section_by_name('.symtab')
        local={s.name:s['st_value'] for s in symbols.iter_symbols() if s['st_value']}
    # Decode only PLT metadata; never execute a vendor constructor.
    old=sys.argv;sys.argv=['xref.py',str(path)]
    g={'__name__':'xref_head'}
    try:
        code=(ROOT/'tools/android-re/xref.py').read_text(encoding='utf-8').split('text = elf.get_section_by_name')[0]
        exec(compile(code,'xref-prefix','exec'),g)
    finally:sys.argv=old
    g['elf'].stream.close()
    return raw,elf,local,g['plt']

def trace(path,function,arguments,seed,initial_memory=None,eq_coefficients=None,read_values=None):
    if function in CONTROL_FUNCTIONS:
        maximum=2 if function=='port_select' else 1
        if function in ('phy_reset','tmds_reset','tmds_release','idclk_toggle','scdc_reset'):
            if arguments:raise ValueError('no arguments accepted')
        elif len(arguments)!=1 or not 0<=arguments[0]<=maximum:
            raise ValueError('control argument outside supported domain')
    raw,elf,symbols,main_plt=load_library(path)
    if FUNCTIONS[function] not in symbols:raise ValueError('local function symbol required')
    address=symbols[FUNCTIONS[function]]&~1
    plt=dict(main_plt)
    helper_path=path.with_name('lib_dp_reg.so')
    helper_raw,helper,_,helper_plt=load_library(helper_path)
    uc=Uc(UC_ARCH_ARM,UC_MODE_ARM)
    loads=[s for s in elf.iter_segments() if s['p_type']=='PT_LOAD']
    top=max(s['p_vaddr']+s['p_memsz'] for s in loads)
    if top>0x1000000:raise ValueError('library mapping exceeds limit')
    uc.mem_map(0,(top+4095)&~4095)
    for s in loads:uc.mem_write(s['p_vaddr'],s.data())
    uc.mem_map(STACK,0x10000);uc.mem_map(RETURN,0x1000)
    helper_loads=[s for s in helper.iter_segments() if s['p_type']=='PT_LOAD']
    helper_top=max(s['p_vaddr']+s['p_memsz'] for s in helper_loads)
    if helper_top>0x100000:raise ValueError('helper mapping exceeds limit')
    uc.mem_map(HELPER,(helper_top+4095)&~4095)
    for section in helper_loads:uc.mem_write(HELPER+section['p_vaddr'],section.data())
    helper_symbols=helper.get_section_by_name('.dynsym')
    for a,name in plt.items():
        if name in ('_dp_reg_w8','_dp_reg_wm8','_dp_reg_r8'):
            target=helper_symbols.get_symbol_by_name(name)[0]['st_value']
            # ARM ldr ip,[pc]; bx ip; literal. The real Thumb helper runs.
            uc.mem_write(a,struct.pack('<III',0xe59fc000,0xe12fff1c,HELPER+target))
        else:uc.mem_write(a,b'\x1e\xff\x2f\xe1')
    for a,name in helper_plt.items():
        uc.mem_write(HELPER+a,b'\x1e\xff\x2f\xe1')
    plt.update({HELPER+a:name for a,name in helper_plt.items()})
    uc.mem_map(0x06800000,0x90000)
    uc.mem_write(0x06800000,bytes([seed])*0x90000)
    for key,value in (initial_memory or {}).items():
        a=int(key,16)
        if not any(base<=a<base+size for _,base,size in RANGES) or not 0<=value<=255:
            raise ValueError('initial memory outside simulated register banks')
        uc.mem_write(a,bytes([value]))
    if function=='eq':
        if eq_coefficients is None or len(eq_coefficients)!=4 or any(not 0<=c<=1023 for c in eq_coefficients):
            raise ValueError('four 10-bit coefficients required')
        if len(arguments)!=1 or arguments[0] not in (0,1):raise ValueError('auto-EQ must be zero or one')
        uc.mem_write(STACK+0x100,struct.pack('<4I',*eq_coefficients))
        arguments=[STACK+0x100,arguments[0]]
    uc.reg_write(UC_ARM_REG_SP,STACK+0xfff0)
    uc.reg_write(UC_ARM_REG_LR,RETURN|1)
    for register,value in zip([UC_ARM_REG_R0,UC_ARM_REG_R1,UC_ARM_REG_R2,UC_ARM_REG_R3],arguments):
        uc.reg_write(register,value)
    operations=[];reads=[];imports_seen=[];io_reads=[];io_writes=[]
    semantic_io=[];read_indices={}
    touched={int(a,16) for a in (initial_memory or {})}
    def bank_offset(a):
        for bank,base,size in RANGES:
            if base<=a<base+size:return bank,a-base
        raise ValueError(f'outside receiver ranges: {a:#x}')
    def cstring(a):
        data=bytes(uc.mem_read(a,300))
        n=data.find(b'\0')
        if n<0:raise ValueError('unterminated string')
        return data[:n]
    def hook(mu,a,size,user):
        name=plt.get(a)
        if name is None:return
        imports_seen.append(name)
        r0,r1,r2=[mu.reg_read(r) for r in (UC_ARM_REG_R0,UC_ARM_REG_R1,UC_ARM_REG_R2)]
        if name in ('_dp_reg_w8','_dp_reg_wm8'):
            bank,offset=bank_offset(r0)
            mask=255 if name=='_dp_reg_w8' else r1&255
            value=(r1 if name=='_dp_reg_w8' else r2)&mask
            operations.append({'bank':bank,'offset':offset,'mask':mask,'value':value})
            semantic_io.append(['W' if name=='_dp_reg_w8' else 'U',bank,offset,mask,value])
        elif name=='_dp_reg_r8':
            bank,offset=bank_offset(r0);reads.append(r0)
            if read_values is not None:
                if r0 not in read_values:raise ValueError(f'unscripted read {r0:#x}')
                supplied=read_values[r0]
                if isinstance(supplied,list):
                    index=read_indices.get(r0,0)
                    if index>=len(supplied):raise ValueError('read script exhausted')
                    supplied=supplied[index];read_indices[r0]=index+1
                if not 0<=supplied<=255:raise ValueError('invalid scripted byte')
                mu.mem_write(r0,bytes([supplied]))
            semantic_io.append(['R',bank,offset,bytes(mu.mem_read(r0,1))[0]])
            # The real helper performs the byte load, including scripted input.
        elif name=='dp_reg_p2v':
            bank_offset(r0) # identity points only to mapped simulated I/O
        elif name=='__strrchr_chk':
            i=cstring(r0).rfind(bytes([r1&255]))
            mu.reg_write(UC_ARM_REG_R0,r0+i if i>=0 else 0)
        elif name.startswith('dp_log_'):
            mu.reg_write(UC_ARM_REG_R0,0)
        else:raise ValueError('unstubbed import: '+name)
    def access(mu,kind,a,size,value,user):
        if not 0x06800000<=a<0x06890000:return
        bank_offset(a)
        if size!=1 or not HELPER<=mu.reg_read(UC_ARM_REG_PC)<HELPER+helper_top:
            raise ValueError('I/O bypasses the verified byte-register helper')
        if kind==UC_MEM_WRITE:
            touched.add(a);io_writes.append([a,value])
        else:io_reads.append(a)
    uc.hook_add(UC_HOOK_CODE,hook)
    uc.hook_add(UC_HOOK_MEM_READ|UC_HOOK_MEM_WRITE,access)
    uc.emu_start(address|1,RETURN,timeout=1000000,count=100000)
    if uc.reg_read(UC_ARM_REG_PC)&~1!=RETURN:raise ValueError('trace did not return within budget')
    return {'function':FUNCTIONS[function],'address':address,'arguments':arguments,
            'seed':seed,'operations':operations,'reads':reads,
            'eq_coefficients':eq_coefficients,'native_register_helpers':True,'native_io_reads':len(io_reads),
            'native_writes':io_writes,'semantic_io':semantic_io,'result':uc.reg_read(UC_ARM_REG_R0),
            'final_bytes':{f'{a:08x}':bytes(uc.mem_read(a,1))[0] for a in sorted(touched)}}

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('library',type=Path)
    p.add_argument('--function',choices=FUNCTIONS,required=True)
    p.add_argument('--mode',type=int,choices=range(4),default=2)
    p.add_argument('--average',type=int,choices=range(64),default=50)
    p.add_argument('--coefficients',type=int,nargs=4,default=[0,876,36,42])
    p.add_argument('--auto-eq',type=int,choices=[0,1],default=1)
    p.add_argument('--argument',type=int,default=0)
    p.add_argument('--out',type=Path,required=True)
    args=p.parse_args()
    arguments=[args.mode,args.average] if args.function=='phase' else []
    if args.function=='eq':arguments=[args.auto_eq]
    if args.function in CONTROL_FUNCTIONS:arguments=[args.argument] if args.function in ('port_select','aec','irq','sync_output','video_output','icg','output_channel') else []
    results=[trace(args.library,args.function,arguments,seed,eq_coefficients=args.coefficients if args.function=='eq' else None) for seed in (0,255)]
    if any(r['reads'] for r in results):raise ValueError('read-dependent setup needs separate analysis')
    if results[0]['operations']!=results[1]['operations']:raise ValueError('seed-dependent operation sequence')
    report={'offline_only':True,'applied_to_hardware':False,
            'library_sha256':hashlib.sha256(args.library.read_bytes()).hexdigest(),
            'register_helper_sha256':hashlib.sha256(args.library.with_name('lib_dp_reg.so').read_bytes()).hexdigest(),
            'traces':results,
            'limits':['clocks/reset/EQ/state machine/output ordering not supplied',
                      'native branch order under simulated I/O is not a validated hardware bring-up sequence']}
    args.out.write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
    print(f'{args.function}: {len(results[0]["operations"])} operations; no standalone read calls; native helpers executed; seeds agree')

if __name__=='__main__':main()
