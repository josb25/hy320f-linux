#!/usr/bin/env python3
"""Read a narrow H726 HDMI register whitelist through stock tvserver.

Default --list mode needs no device. Capture requires selected HDMI input,
an initialized receiver, explicit ADB serial, and private output directory.
Never writes registers, changes source, publishes EDID or reboots Android.
"""
import argparse
from datetime import datetime, timezone
import importlib.util
import json
from pathlib import Path
import re
import subprocess

ROOT = Path(__file__).resolve().parents[2]
LINK = 0x06840000
PHY_STATUS = 0x068009ab
OFFSETS = sorted({1,0xa1,0x111,0x37a} | set(range(0x28,0x40)) | set(range(0xc9,0xce)))
ADDRESSES = [LINK+x for x in OFFSETS] + [PHY_STATUS]
WORD_REGISTERS = [0x05000040,0x05000440,0x052c0340,0x052fff20,0x052ffd70,0x052ffd8c,0x052ffe70,0x052ffe8c]
REQUESTS = [(a,8) for a in ADDRESSES]+[(a,32) for a in WORD_REGISTERS]
# Confirmed native MaCapW fields. No start/stop or command writes.
CAPTURE_REGISTERS=[0x069408d0,0x069408d8,0x06940924,0x06940928,
                   0x06940964,0x06940968,0x06940a0c]
CAPTURE_REGISTERS += [0x06940000+off+channel for off in
                     [0x8f0,0x8f4,0x8f8,0x8fc,0x900,0x904,0x92c,0x918,0x91c]
                     for channel in [0,0x40]]
BUILD = 'Projector_20260312.160337' 

def commands(requests=REQUESTS):
    return [f'reg r{bits} {address:08x}' for address,bits in requests]

def parse_reply(address, raw, bits=8):
    matches = re.findall(rb'0x([0-9a-f]+)\s*=\s*0x([0-9a-f]+)', raw, re.I)
    values = [int(v,16) for a,v in matches if int(a,16)==address]
    if len(values)!=1 or values[0] >= (1 << bits):
        raise ValueError(f'missing/ambiguous byte read at {address:08x}')
    return values[0]

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--capture',action='store_true')
    p.add_argument('--receiver-active',action='store_true')
    p.add_argument('--hdr-packet',action='store_true',
                   help='also read the existing general-packet-1 selector and 30-byte DRM window')
    p.add_argument('--capture-ring',action='store_true',help='also scout the native HDMI ring; no coherent frame/pin claim')
    p.add_argument('--adb',type=Path)
    p.add_argument('--serial')
    p.add_argument('--state',choices=['hdmi-no-signal','hdmi-1080p60','hdmi-1080p60-game','hdmi-640p60','hdmi-unplugged'])
    p.add_argument('--out',type=Path)
    args=p.parse_args()
    requests=REQUESTS+([(a,32) for a in CAPTURE_REGISTERS] if args.capture_ring else [])
    if args.hdr_packet:
        # General packet 1: selector, three header bytes, checksum, 26 data bytes.
        # Stock can switch the selector here. This observer only reads it.
        requests += [(LINK + offset, 8) for offset in range(0x1c0, 0x1df)]
    if not args.capture:
        print('\n'.join(commands(requests)))
        return
    if not all((args.receiver_active,args.adb,args.serial,args.state,args.out)):
        p.error('capture needs --receiver-active, --adb, --serial, --state and --out')
    out=args.out.resolve()
    if out==ROOT or ROOT in out.parents or any('onedrive' in part.lower() for part in out.parts):
        p.error('raw capture must be outside Git and OneDrive')
    if out.exists():
        p.error('output directory must be new')
    def adb(*words):
        result=subprocess.run([str(args.adb),'-s',args.serial,*words],
                              capture_output=True,text=True,timeout=20,check=True)
        return result.stdout.strip()
    build=adb('shell','getprop','ro.build.display.id')
    if build!=BUILD:
        raise SystemExit(f'unexpected stock build: {build}')
    if not adb('shell','pidof','tvserver'):
        raise SystemExit('tvserver is not running; no reads attempted')
    spec=importlib.util.spec_from_file_location('dptelnet',ROOT/'tools/android-re/dptelnet.py')
    debug=importlib.util.module_from_spec(spec)
    spec.loader.exec_module(debug)
    local_port=adb('forward','tcp:0','tcp:1234')
    if not local_port.isdigit():
        raise SystemExit('ADB did not return the allocated forward port')
    debug.PORT=int(local_port)
    try:
        out.mkdir(parents=True)
        record={'captured_utc':datetime.now(timezone.utc).isoformat(),
                'stock_build':build,'state':args.state,'reads_only':True,'samples':[],
                'capture_ring_included':args.capture_ring,'hardware_coherent':False,
                'limits':['sequential snapshots, no frame completion/fencing proof',
                          'stock buffer addresses are private evidence, never Linux DMA allocations']}
        for i in range(2):
            replies=debug.session(['','']+commands(requests),wait=0.3)[3:]
            (out/f"raw-{i}.txt").write_text("\n".join(
                command+"\n"+raw.decode(errors="replace") for command,raw in replies), encoding="utf-8")
            if len(replies)!=len(requests):
                raise ValueError('incomplete register reply list')
            values={f'{address:08x}':parse_reply(address,raw,bits)
                    for (address,bits),(_,raw) in zip(requests,replies)}
            record['samples'].append(values)
        (out/'receiver.json').write_text(json.dumps(record,indent=2)+'\n', encoding='utf-8')
        (out/'clk_summary.txt').write_text(adb('shell','cat','/sys/kernel/debug/clk/clk_summary')+'\n', encoding='utf-8')
        app=debug.session(['','','app dump'])[3:]
        (out/'app-dump.txt').write_text('\n'.join(raw.decode(errors='replace') for _,raw in app), encoding='utf-8')
        print(f'{len(requests)} read-only receiver/latency registers, twice -> {out}')
    finally:
        adb('forward','--remove',f'tcp:{local_port}')

if __name__=='__main__':
    main()
