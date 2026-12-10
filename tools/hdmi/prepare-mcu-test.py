#!/usr/bin/env python3
"""Prepare a reviewable, unflashed one-shot MCU query test; files only."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys

ROOT=Path(__file__).resolve().parents[2]

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--images',type=Path,required=True)
    p.add_argument('--misc-backup',type=Path,required=True)
    args=p.parse_args();out=args.images.resolve()
    if out == (ROOT/'out/hdmi-mcu-test').resolve():p.error('preserve the deferred first bundle; use a new directory')
    subprocess.run([sys.executable,str(ROOT/'tools/hdr/check-initramfs.py'),str(out/'Image'),'--out',str(out/'initramfs-validation.json')],check=True)
    config=(out/'config').read_text()
    if 'h726_afbd.hdr_reference=1' in config:p.error('HDR mode must stay disabled')
    if 'CONFIG_VIDEO_H726_HDMI_MCU=m' not in config.splitlines():p.error('MCU module missing')
    for value in ['h726_hdmi_mcu.allow_tx=1','h726_hdmi_mcu.allow_control=0']:
        if value not in config:p.error('missing '+value)
    if 'h726_afbd.video=1' in config:p.error('this test must use the normal RGB display path')
    dts=subprocess.check_output(['dtc','-I','dtb','-O','dts',str(out/'sun50i-h726-hy320f.dtb')],text=True,stderr=subprocess.DEVNULL)
    node=dts.split('hdmi-mcu@3003000 {',1)[1].split('};',1)[0]
    for marker in ['status = "okay";','allwinner,firmware-initialized;','allwinner,exclusive-channel;']:
        if marker not in node:p.error('missing test-DTS marker: '+marker)
    observer=dts.split('hdmi-observer@6840000 {',1)[1].split('};',1)[0]
    if 'status = "disabled";' not in observer:p.error('receiver observer must stay disabled')
    if args.misc_backup.stat().st_size!=4096:p.error('need preserved 4 KiB misc record')
    subprocess.run([sys.executable,str(ROOT/'tools/misc_oneshot.py'),'arm-b',str(args.misc_backup),str(out/'misc-one-shot.bin')],check=True)
    writes={'boot_b':'boot-hy320f-arm64.img','vendor_boot_b':'vendor_boot-hy320f-arm64.img',
            'init_boot_b':'init_boot-hy320f-arm64.img','misc':'misc-one-shot.bin'}
    files=list(writes.values())+['Image','sun50i-h726-hy320f.dtb','config','mcu-stats','mcu-query','mcu-recent','h726-hdmi-mcu.ko','initramfs-validation.json']
    plan={'purpose':'Supervised H726 MCU handoff and one EDID read request; no HDMI video yet',
          'state':'PREPARED ONLY; fresh flash approval and operator needed',
          'writes':writes,'images':{},'prechecks':{'is-userspace':'yes','product':'adt3',
            'current-slot':'a','snapshot-update-status':'none'},
          'fallback':'one boot B; successful stock A remains next-boot fallback',
          'restore_misc':str(args.misc_backup.resolve()),
          'firmware_basis':['same projector stock boot chain starts ARISC before Linux',
                            'stock DTS reserves ARM0/ARISC1 FIFO1 for sunxi,cpus-msgbox',
                            'stock kernel wire header and mailbox layout match BSP',
                            'driver checks bus clock/reset state and refuses an enabled FIFO1 IRQ source'],
          'hardware_effects':['experimental shared mailbox bus gate held on; no reset toggles or firmware load',
                              'adopt/drain only FIFO1, enable its ARM receive IRQ; other FIFOs untouched',
                              'transmit opt-in for one explicit 0x0315 EDID read request on port2',
                              'HPD/EDID writes, CEC, GPIO and power commands blocked'],
          'procedure':['Confirm normal RGB desktop and kernel version',
                       'Inspect probe result and cached stats; stop on unexpected ownership/reset/IRQ state',
                       'Verify TX_ALLOWED and absence of CONTROL_ALLOWED/DEAD/RX_FAULT/TX_POISONED',
                       'Save mcu-recent to a new private file before the request (cached data only)',
                       'Run mcu-query 2 with a new private output filename once; wait at most 3 seconds',
                       'Save mcu-recent again; inspect type/sequence/payload offline, without retrying',
                       'Save records/counters/logs; no retries after partial-send poison or missing reply',
                       'No further commands or firmware changes without reviewing the result'],
          'limits':['transport runtime untested; this test does not provide HDMI video',
                    'outgoing port2 mapping, reply correlation/reassembly and peer firmware readiness are experimental',
                    'no source EDID or HPD change is proposed']}
    for name in files:
        data=(out/name).read_bytes()
        plan['images'][name]={'bytes':len(data),'sha256':hashlib.sha256(data).hexdigest()}
    import re
    versions=re.findall(rb'Linux version [0-9][^\x00\n]{1,300}',(out/'Image').read_bytes())
    versions=[v for v in versions if re.search(rb'#[0-9]+ SMP',v)]
    if len(versions)!=1:p.error('expected one numbered Image kernel version')
    plan['kernel_version']=versions[0].decode('ascii')
    sources=['kernel/build.sh','kernel/drivers/media/platform/sunxi/hdmirx/h726-hdmi-mcu.c','kernel/drivers/media/platform/sunxi/hdmirx/h726-rpm.h','kernel/include/uapi/linux/h726-hdmi-mcu.h','tools/hdmi/mcu-query.c','tools/hdmi/mcu-stats.c','tools/hdmi/mcu-recent.c','kernel/drivers/media/platform/sunxi/hdmirx/h726-mcu-history.h','tools/hdmi/prepare-mcu-test.py','tools/hdr/check-initramfs.py']
    plan['source_sha256']={name:hashlib.sha256((ROOT/name).read_bytes()).hexdigest() for name in sources}
    (out/'test-plan.json').write_text(json.dumps(plan,indent=2)+'\n',encoding='utf-8')
    print(f'Prepared {out}/test-plan.json; no device commands issued')

if __name__=='__main__':main()
