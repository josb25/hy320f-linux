#!/usr/bin/env python3
"""Non-consuming stock MCU/mailbox state. Default lists six reads only.

FIFO_DATA (0x74) is deliberately excluded: reading it would steal firmware
messages. No IRQ acknowledgements, enable writes, resets, or commands.
"""
import argparse
from datetime import datetime,timezone
import importlib.util
import json
from pathlib import Path
import subprocess
import re

ROOT=Path(__file__).resolve().parents[2]
# Allwinner sunxi_amp.c, compared with H726 stock kernel sunxi_msgbox_irq.
REGISTERS=[base+offset for base in (0x03003000,0x03003400)
           for offset in (0x20,0x24,0x64)]

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--capture',action='store_true')
    p.add_argument('--stock-owner-active',action='store_true')
    p.add_argument('--adb',type=Path)
    p.add_argument('--serial')
    p.add_argument('--out',type=Path)
    p.add_argument('--regions',type=Path,help='successful vs-regions metadata output')
    args=p.parse_args()
    commands=[f'reg r32 {a:08x}' for a in REGISTERS]
    if not args.capture:
        print('\n'.join(commands));return
    if not all((args.stock_owner_active,args.adb,args.serial,args.out)):
        p.error('capture needs --stock-owner-active, --adb, --serial and --out')
    if not args.regions:
        p.error('capture requires verified display-region metadata; unmapped reads can return fake zeros')
    regions=[(int(a,16),int(n,16)) for a,n in re.findall(
        r'region=\d+ physical=([0-9a-f]+) size=([0-9a-f]+)',
        args.regions.read_text(encoding='utf-8'),re.I)]
    if not all(any(start<=address and address+4<=start+size for start,size in regions)
               for address in REGISTERS):
        p.error('mailbox outside verified diagnostic mappings; no reads attempted')
    out=args.out.resolve()
    if out==ROOT or ROOT in out.parents or any('onedrive' in s.lower() for s in out.parts):
        p.error('use a new private directory outside Git/OneDrive')
    if out.exists():p.error('output directory must be new')
    def adb(*words):
        return subprocess.check_output([str(args.adb),'-s',args.serial,*words],
                                       text=True,timeout=20).strip()
    if adb('shell','getprop','ro.build.display.id')!='Projector_20260312.160337':
        raise SystemExit('stock firmware identity mismatch')
    if not adb('shell','pidof','tvserver'):
        raise SystemExit('stock tvserver owner is not running')
    def module(name,path):
        spec=importlib.util.spec_from_file_location(name,path)
        result=importlib.util.module_from_spec(spec);spec.loader.exec_module(result)
        return result
    debug=module('debug',ROOT/'tools/android-re/dptelnet.py')
    receiver=module('receiver',ROOT/'tools/hdmi/collect-stock.py')
    port=adb('forward','tcp:0','tcp:1234')
    if not port.isdigit():raise SystemExit('invalid allocated forward')
    debug.PORT=int(port)
    try:
        out.mkdir(parents=True)
        replies=debug.session(['','']+commands,wait=0.3)[3:]
        (out/'raw.txt').write_text('\n'.join(cmd+'\n'+raw.decode(errors='replace')
                                           for cmd,raw in replies),encoding='utf-8')
        if len(replies)!=len(REGISTERS):raise ValueError('incomplete reply count')
        values={f'{a:08x}':receiver.parse_reply(a,raw,32)
                for a,(_,raw) in zip(REGISTERS,replies)}
        record={'captured_utc':datetime.now(timezone.utc).isoformat(),
                'reads_only':True,'mapping_verified':True,'fifo_data_read':False,'registers':values}
        (out/'state.json').write_text(json.dumps(record,indent=2)+'\n',encoding='utf-8')
        print(json.dumps(record,indent=2))
    finally:adb('forward','--remove','tcp:'+port)

if __name__=='__main__':main()
