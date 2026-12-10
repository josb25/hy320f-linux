#!/usr/bin/env python3
"""Prepare a reviewable slot-B manifest and one-shot record; files only."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
WRITES = {'boot_b':'boot-hy320f-arm64.img',
          'vendor_boot_b':'vendor_boot-hy320f-arm64.img',
          'init_boot_b':'init_boot-hy320f-arm64.img','misc':'misc-one-shot.bin'}

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--images',type=Path,default=ROOT/'out/svp-next')
    p.add_argument('--misc-backup',type=Path,required=True)
    p.add_argument('--kernel-tree',type=Path,default=Path('/build/linux-6.18.62'))
    args=p.parse_args()
    folder=args.images.resolve()
    if args.misc_backup.stat().st_size != 4096:
        p.error('use the preserved 4 KiB misc record, not a whole partition')
    config=(folder/'config').read_text()
    for setting in ('CONFIG_VIDEO_H726_HDMIRX_OBSERVER=m',
                    'CONFIG_VIDEO_V4L2_SUBDEV_API=y','CONFIG_MEDIA_CONTROLLER=y'):
        if setting not in config.splitlines(): p.error('missing '+setting)
    if "sunxi_cedrus.contiguous_capture=1" not in config:
        p.error("experimental bundle must opt into contiguous capture explicitly")
    # Check the compiled DTB, not only the source tree.
    dts=subprocess.check_output(['dtc','-I','dtb','-O','dts',str(folder/'sun50i-h726-hy320f.dtb')],
                                text=True,stderr=subprocess.DEVNULL)
    node=dts.split('hdmi-observer@6840000 {',1)[1].split('};',1)[0]
    if 'status = "disabled";' not in node or 'receiver-initialized' in node:
        p.error('HDMI observer must remain disabled without a handoff owner')
    subprocess.run([sys.executable,str(ROOT/'tools/misc_oneshot.py'),'arm-b',
                    str(args.misc_backup),str(folder/'misc-one-shot.bin')],check=True)
    files=list(WRITES.values())+['Image','sun50i-h726-hy320f.dtb','config',
                                 'nv12-plane','svp-video','drm-decode-probe','run-kms.py']
    plan={'purpose':'Prepared decoded-NV12 test; HDMI observer remains disabled',
          'state':'PREPARED ONLY; fresh approval and operator required before device mutations',
          'writes':WRITES,'prechecks':{'is-userspace':'yes','product':'adt3',
             'current-slot':'a','snapshot-update-status':'none'},
          'kernel_version':(args.kernel_tree/'include/generated/utsversion.h').read_text().strip(),
          'restore_misc':str(args.misc_backup.resolve()),
          'fallback':'one boot of B; successful stock A remains next-boot fallback',
          'images':{},
          'tests':['Default 40 ms hold: original pattern, atomic rejection checks, UI restoration',
                   'Offscreen direct DMA-BUF import before any decoded-video scanout',
                   'Supervised 100-frame explicit BT.709-limited SDR playback, copy then direct if accepted',
                   'HDMI observer remains disabled; stock HDMI observations are a separate attended step'],
          'limits':['Contiguous Cedrus allocation is opt-in, costs CMA and is not hardware-tested',
                    'No verified HDMI bring-up or capture backend',
                    'Shorter video hold and actual IRQ retirement remain unvalidated']}
    for name in files:
        data=(folder/name).read_bytes()
        plan['images'][name]={'bytes':len(data),'sha256':hashlib.sha256(data).hexdigest()}
    (folder/'test-plan.json').write_text(json.dumps(plan,indent=2)+'\n')
    print(f'Prepared {folder}/test-plan.json; no device commands issued')

if __name__=='__main__': main()
