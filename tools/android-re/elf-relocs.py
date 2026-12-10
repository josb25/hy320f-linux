#!/usr/bin/env python3
"""Bounded ARM32 Android APS2 REL decoder for offline research.

Format reference: AOSP bionic linker/linker_reloc_iterators.h.
No libraries, constructors or devices are executed by this module.
"""
from elftools.elf.relocation import RelocationSection


def decode_aps2(data):
    if not data.startswith(b'APS2') or len(data)>16*1024*1024:
        raise ValueError('unsupported or oversized packed relocations')
    pos=4
    def sleb():
        nonlocal pos
        value=0
        for shift in range(0,35,7):
            if pos>=len(data):raise ValueError('truncated SLEB128')
            byte=data[pos];pos+=1;value|=(byte&127)<<shift
            if not byte&128:
                if byte&64:value-=1<<(shift+7)
                if not -(1<<31)<=value<1<<32:raise ValueError('SLEB128 out of ARM32 range')
                return value
        raise ValueError('SLEB128 overflow')
    count=sleb();offset=sleb();result=[]
    if not 0<=count<=1_000_000 or not 0<=offset<1<<32:raise ValueError('invalid packed relocation header')
    while len(result)<count:
        size=sleb();flags=sleb()
        # ARM32 REL has implicit addends; reject RELA flags and unknown bits.
        if size<=0 or size>count-len(result) or flags&~3:raise ValueError('invalid REL group')
        delta=sleb() if flags&2 else None
        info=sleb() if flags&1 else None
        for _ in range(size):
            offset+=delta if delta is not None else sleb()
            item=info if info is not None else sleb()
            if not 0<=offset<1<<32 or offset&3:raise ValueError('invalid relocation target')
            result.append((offset,item&0xffffffff))
    if pos!=len(data):raise ValueError('trailing packed relocation data')
    if len({a for a,_ in result})!=len(result):raise ValueError('duplicate relocation target')
    return result


def arm32_rel(elf):
    if elf.elfclass!=32 or not elf.little_endian or elf['e_machine']!='EM_ARM':
        raise ValueError('expected little-endian ARM32 ELF')
    for sec in elf.iter_sections():
        if isinstance(sec,RelocationSection):
            if sec.is_RELA():raise ValueError('ARM32 RELA unsupported')
            items=[(r['r_offset'],r['r_info']) for r in sec.iter_relocations()]
        elif sec['sh_type']==0x60000001:
            items=decode_aps2(sec.data())
        else:continue
        symbols=elf.get_section(sec['sh_link'])
        for offset,info in items:
            yield offset,info&255,symbols.get_symbol(info>>8)
