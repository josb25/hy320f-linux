#!/usr/bin/env python3
"""Inspect saved stock capture metadata; output excludes FDs and IOVAs."""
import argparse
import json
from pathlib import Path
import re

SLOTS=[0x8f0,0x8f4,0x8f8,0x8fc,0x900,0x904,0x92c,0x918,0x91c]


def inspect(directory):
    record=json.loads((directory/'receiver.json').read_text(encoding='utf-8'))
    text=(directory/'ma-config.txt').read_text(encoding='utf-8')
    text=re.sub(r'\x1b\[[0-?]*[ -/]*[@-~]','',text).replace('\r','\n')
    def field(pattern):
        values=re.findall(pattern,text,re.M)
        if len(values)!=1:raise ValueError('missing/ambiguous capture field: '+pattern)
        return values[0]
    fb=text.split('---- fb_cfg_t: MaCapW ----',1)[1].split('---- vsma_cfg_t',1)[0]
    def fb_field(pattern):
        matches=re.findall(pattern,fb,re.M)
        if len(matches)!=1:raise ValueError('missing/ambiguous framebuffer field')
        return matches[0]
    fmt=fb_field(r'^color_fmt\s*:\s*(\S+)')
    width,height=map(int,fb_field(r'^max_res_h/max_res_v\s*:\s*(\d+)\s*x\s*(\d+)'))
    y_stride,y_lines=map(int,fb_field(r'^size\.y_ls/y_ln\s*:\s*(\d+)\s*x\s*(\d+)'))
    c_stride,c_lines=map(int,fb_field(r'^size\.c_ls/c_ln\s*:\s*(\d+)\s*x\s*(\d+)'))
    compressed=fb_field(r'^comp\.b_en\s*:\s*(\S+)')
    if compressed not in ['enable','disable']:raise ValueError('unknown compression state')
    sizes=[int(v) for v in re.findall(r'^\.size:\s*(\d+)',text,re.M)]
    cache=[(int(i),int(y,16),int(c,16)) for i,y,c in re.findall(r'^(\d+)> y: 0x([0-9a-f]+), c: 0x([0-9a-f]+)',text,re.M)]
    active=[(i,y,c) for i,y,c in cache if y or c]
    if not 1<=len(active)<=9 or [i for i,_,_ in active]!=list(range(len(active))) or len(active)!=len(sizes):
        raise ValueError('inconsistent cached ring/allocation count')
    expected_size=y_stride*y_lines+c_stride*c_lines
    samples=[]
    for sample in record['samples']:
        def word(off):return int(sample[f'{0x06940000+off:08x}'])
        reg_slots=[(word(off)&0x0fffffff,word(off+0x40)&0x0fffffff) for off in SLOTS]
        expected=[(active[min(i,len(active)-1)][1],active[min(i,len(active)-1)][2]) for i in range(9)]
        if reg_slots!=expected:raise ValueError('live register slots disagree with native cached ring')
        for (i,y,c),size in zip(active,sizes):
            if (c-y)*16!=y_stride*y_lines or size!=expected_size:
                raise ValueError('plane offset/extent disagrees with allocation')
        if (word(0x924)&65535)*16!=y_stride or (word(0x964)&65535)*16!=c_stride:
            raise ValueError('stride field unit does not correlate')
        samples.append({'mode_field':word(0x8d0)&3,'depth_field':(word(0x8d0)>>8)&15,
                        'write_pointer_low3':word(0xa0c)&7,
                        'y_enable_bit':bool(word(0x928)&0x80000000),
                        'c_enable_bit':bool(word(0x968)&0x80000000),
                        'register_cache_and_extents_match':True})
    return {'captured_utc':record['captured_utc'],'format':fmt,'width':width,'height':height,
            'compression':compressed,'buffers':len(active),'allocation_bytes_each':expected_size,
            'y':{'stride_bytes':y_stride,'lines':y_lines},'c':{'stride_bytes':c_stride,'lines':c_lines},
            'stride_register_unit_bytes_correlated':16,'hardware_slots':9,
            'last_hardware_slot_repeats_last_buffer':len(active)<9,'samples':samples,
            'write_pointer_changed':len({s['write_pointer_low3'] for s in samples})>1,
            'existing_nv12_consumer_compatible':False if fmt!='kColorFmt_YUV420_888' or c_lines*2!=y_lines else None,
            'limits':['field/extent correlation only; 10-bit packing not independently decoded',
                      'no DMA completion, buffer pinning or display retirement contract',
                      'ring allocation count does not establish frame latency',
                      'addresses and file descriptors omitted; never reuse stock IOVAs as Linux buffers']}


def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('directory',type=Path);p.add_argument('--out',type=Path);args=p.parse_args()
    text=json.dumps(inspect(args.directory),indent=2)+'\n'
    if args.out:args.out.write_text(text,encoding='utf-8')
    else:print(text,end='')


if __name__=='__main__':main()
