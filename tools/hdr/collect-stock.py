#!/usr/bin/env python3
"""Read-only HDR histogram scouting through stock Android's debug shell.

Requires an already looping HDR10 source. Sequential debug-shell reads are
NOT frame coherent. No latch, register write, playback/source change or reboot.
"""
import argparse
from datetime import datetime,timezone
import importlib.util
import json
import re
from pathlib import Path
import subprocess

ROOT=Path(__file__).resolve().parents[2]
CONTEXT=[0x05001400,0x05001404,0x05001408,0x0500140c,0x05040014,
         0x0504011c,0x05040120,0x05040180,0x050401c0]
REQUESTS=CONTEXT+list(range(0x05080000,0x05080400,4))+CONTEXT


def load(name,path):
    spec=importlib.util.spec_from_file_location(name,path)
    m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m);return m


def commands():return [f'reg r32 {a:08x}' for a in REQUESTS]


def active_hdr10(text):
    # Picture mode can remain HDR on a dummy/SDR source. HDR10+ must not
    # pass a substring match for HDR10 either. Check exact source fields.
    clean=re.sub(r'\x1b\[[0-?]*[ -/]*[@-~]','',text).replace('\r','\n')
    required={'source  id':'kSrcId_VDec','stm status':'kAppStm_SignalStable',
              'hdr_scheme':'kHdrScheme_Hdr10','color space':'kColorSpace_BT2020_NCLYCC'}
    for name,expected in required.items():
        values=re.findall(r'^\|?\s*'+re.escape(name)+r'\s*:\s*([^\r\n]+)',clean,re.M)
        if len(values)!=1 or values[0].strip()!=expected:return False
    return True


def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--capture',action='store_true')
    p.add_argument('--hdr-active','--looping-hdr-active',dest='hdr_active',action='store_true')
    p.add_argument('--fast',action='store_true',help='batch the histogram reads; still unlatched')
    p.add_argument('--samples',type=int,choices=[1,2],default=2)
    p.add_argument('--adb',type=Path)
    p.add_argument('--serial');p.add_argument('--out',type=Path);args=p.parse_args()
    if not args.capture:
        print('\n'.join(commands()));return
    if not all((args.hdr_active,args.adb,args.serial,args.out)):
        p.error('capture needs --hdr-active, --adb, --serial and --out')
    out=args.out.resolve()
    if out==ROOT or ROOT in out.parents or any('onedrive' in v.lower() for v in out.parts) or out.exists():
        p.error('use a new private output directory outside Git and OneDrive')
    def adb(*words):
        return subprocess.check_output([str(args.adb),'-s',args.serial,*words],text=True,timeout=20).strip()
    if adb('shell','getprop','ro.build.display.id')!='Projector_20260312.160337':p.error('unexpected stock build')
    if not adb('shell','pidof','tvserver'):p.error('tvserver not running')
    parser=load('hdr_stock_parser',ROOT/'tools/hdmi/collect-stock.py')
    debug=load('hdr_stock_debug',ROOT/'tools/android-re/dptelnet.py')
    port=adb('forward','tcp:0','tcp:1234')
    if not port.isdigit():p.error('ADB forward returned no port')
    debug.PORT=int(port)
    try:
        out.mkdir(parents=True)
        record={'captured_utc':datetime.now(timezone.utc).isoformat(),'reads_only':True,
                'hardware_coherent':False,'mapping_independently_verified':False,'batched_histogram':args.fast,
                'usable_as_validated_adaptive_profile':False,
                'limits':['unlatched sequential reads; never an atomic histogram',
                          'zero replies do not prove physical mapping or disabled hardware'],
                'samples':[]}
        def save():
            (out/'histogram-scouting.json').write_text(json.dumps(record,indent=2)+'\n',encoding='utf-8')
        def active(label):
            replies=debug.session(['','','app dump'])[3:]
            text='\n'.join(raw.decode(errors='replace') for _,raw in replies)
            (out/f'app-{label}.txt').write_text(text,encoding='utf-8')
            if not active_hdr10(text):
                raise ValueError('HDR source no longer active; stopping reads')
        save()
        for sample in range(args.samples):
            values=[];record['samples'].append(values)
            if args.fast:
                active(f'{sample}-before')
                def context(label):
                    replies=debug.session(['','']+[f'reg r32 {a:08x}' for a in CONTEXT],wait=0.3)[3:]
                    (out/f'raw-{sample}-{label}.txt').write_text('\n'.join(c+'\n'+raw.decode(errors='replace') for c,raw in replies),encoding='utf-8')
                    if len(replies)!=len(CONTEXT):raise ValueError('incomplete context replies')
                    return [{'address':f'{a:08x}','value':parser.parse_reply(a,raw,32)} for a,(_,raw) in zip(CONTEXT,replies)]
                values.extend(context('before'));save()
                active(f'{sample}-hist-before')
                bins=debug.dump(0x05080000,0x05080400,str(out/f'histogram-{sample}.txt'),batch=32)
                if set(bins)!=set(range(0x05080000,0x05080400,4)):
                    raise ValueError('incomplete batched histogram')
                values.extend({'address':f'{a:08x}','value':bins[a]} for a in range(0x05080000,0x05080400,4));save()
                active(f'{sample}-hist-after')
                values.extend(context('after'));save()
                active(f'{sample}-after')
                print(f'Unlatched batched HDR sample {sample+1}: {len(values)} reads',flush=True)
                continue
            for offset in range(0,len(REQUESTS),64):
                active(f'{sample}-{offset}')
                block=REQUESTS[offset:offset+64]
                replies=debug.session(['','']+[f'reg r32 {a:08x}' for a in block],wait=0.3)[3:]
                (out/f'raw-{sample}-{offset}.txt').write_text('\n'.join(c+'\n'+raw.decode(errors='replace') for c,raw in replies),encoding='utf-8')
                if len(replies)!=len(block):raise ValueError('incomplete histogram reply list')
                values.extend({'address':f'{a:08x}','value':parser.parse_reply(a,raw,32)} for a,(_,raw) in zip(block,replies))
                save();print(f'Unlatched HDR scouting sample {sample+1}: {len(values)}/{len(REQUESTS)} reads',flush=True)
            active(f'{sample}-after')
        print(f'Saved scouting only to {out}; coherent owner-side histogram capture still required')
    finally:adb('forward','--remove',f'tcp:{port}')


if __name__=='__main__':main()
