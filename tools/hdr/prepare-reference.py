#!/usr/bin/env python3
"""Prepare a separately gated HDR reference test bundle. Files only."""
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys

ROOT=Path(__file__).resolve().parents[2]
WRITES={'boot_b':'boot-hy320f-arm64.img','vendor_boot_b':'vendor_boot-hy320f-arm64.img',
        'init_boot_b':'init_boot-hy320f-arm64.img','misc':'misc-one-shot.bin'}


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--images',type=Path,default=ROOT/'out/hdr-reference')
    p.add_argument('--histogram',action='store_true',help='require the explicit owned-latch diagnostic opt-in')
    p.add_argument('--misc-backup',type=Path,required=True)
    p.add_argument('--fixture',type=Path,required=True)
    args=p.parse_args();folder=args.images.resolve()
    if folder in [(ROOT/'out/svp').resolve(),(ROOT/'out/svp-next').resolve(),(ROOT/'out/hdmi-mcu-test').resolve()]:
        p.error('use a separate HDR output directory')
    spec=importlib.util.spec_from_file_location('boot_check',ROOT/'tools/hdr/check-initramfs.py')
    boot_check=importlib.util.module_from_spec(spec);spec.loader.exec_module(boot_check)
    try:boot_validation=boot_check.check_image(folder/'Image')
    except ValueError as error:p.error(str(error))
    (folder/'initramfs-validation.json').write_text(json.dumps(boot_validation,indent=2)+'\n',encoding='utf-8')
    config=(folder/'config').read_text(encoding='utf-8')
    for token in ['h726_afbd.video=1','h726_afbd.hdr_reference=1','sunxi_cedrus.contiguous_capture=1']:
        if token not in config:p.error('missing explicit opt-in '+token)
    if args.histogram and 'h726_afbd.hdr_histogram=1' not in config:p.error('missing owned histogram opt-in')
    if not args.histogram and 'h726_afbd.hdr_histogram=1' in config:p.error('diagnostic bundle needs explicit --histogram')
    if args.misc_backup.stat().st_size!=4096:p.error('expected preserved 4 KiB misc record')
    dts=subprocess.check_output(['dtc','-I','dtb','-O','dts',str(folder/'sun50i-h726-hy320f.dtb')],text=True,stderr=subprocess.DEVNULL)
    for node in ['hdmi-observer@6840000','hdmi-mcu@3003000']:
        match=re.search(re.escape(node)+r'\s*\{(.*?)\n\s*\};',dts,re.S)
        if not match or 'status = "disabled";' not in match[1]:p.error(node+' must remain disabled')
    validation=json.loads((args.fixture/'clip-validation.json').read_text(encoding='utf-8'))
    if validation['result']!='PASS' or not validation['software_decode_bit_exact']:p.error('fixture not validated')
    clip=args.fixture/'hevc-hdr10-reference.mp4'
    if hashlib.sha256(clip.read_bytes()).hexdigest()!=validation['sha256'][clip.name]:p.error('fixture changed')
    shutil.copyfile(clip,folder/clip.name)
    shutil.copyfile(args.fixture/'clip-validation.json',folder/'clip-validation.json')
    subprocess.run([sys.executable,str(ROOT/'tools/misc_oneshot.py'),'arm-b',str(args.misc_backup),str(folder/'misc-one-shot.bin')],check=True)
    shutil.copyfile(ROOT/'tools/hdr/gpu-reference.py',folder/'gpu-reference.py')
    files=list(WRITES.values())+['Image','sun50i-h726-hy320f.dtb','config','nv12-plane',
          'nv12-hdr-pattern','svp-video','drm-decode-probe','run-kms.py',clip.name,'clip-validation.json','gpu-reference.py','initramfs-validation.json']
    image=(folder/'Image').read_bytes()
    versions=re.findall(rb'Linux version [^\x00\n]{1,300}',image)
    versions=[v for v in versions if re.search(rb'#[0-9]+ SMP PREEMPT ',v)]
    if len(versions)!=1:p.error('exact numbered kernel version not found in Image')
    version=versions[0]
    plan={'purpose':'Experimental fixed HDR10 reference, local Main10 decode and bounded scanout',
          'state':'DEFERRED BY USER; files prepared only; no flashing approval',
          'owned_histogram_diagnostic':args.histogram,
          'writes':WRITES,'prechecks':{'is-userspace':'yes','product':'adt3','current-slot':'a','snapshot-update-status':'none'},
          'kernel_version':version.decode('ascii'),
          'restore_misc':str(args.misc_backup.resolve()),
          'fallback':'one boot of B; successful stock A remains next-boot fallback',
          'images':{},
          'tests':['After a separately approved boot, install tools in /root/hdr-test and verify hashes',
                   'Offscreen Main10 metadata/decode/format check with --prepare --copy and --hdr-reference',
                   'Supervised PQ grayscale/colour pattern; confirm highlights, colour and UI/VT restoration',
                   'Only after preparation passes: local HDR fixture --play --copy, bounded 100 frames',
                   'Direct path only for validated linear NV12; P010 requires explicit copy reduction',
                   'Save logs and return to stock A before normal use'],
          'limits':['Not yet tested on the projector; no calibration or correctness claim',
                    'Captured scene curve for nominal 1000-nit HDR10 only; no adaptive metadata mapping',
                    'P010 staging discards two bits; does not establish 10-bit display support',
                    'SDR video disabled in this experimental boot; normal RGB UI is restored between tests',
                    'Existing 40 ms hold remains; no actual frame completion or low-latency claim',
                    'HDMI observer and MCU nodes disabled; this bundle does not initialize HDMI',
                    'No Kodi/Jellyfin integration, no HDR10+/HLG/Dolby Vision support']}
    if args.histogram:
        plan['tests'].insert(3,'During a held HDR pattern only: one root read of h726_hdr_histogram_latched, then verify meter release and UI restoration')
        plan['limits'].append('Diagnostic read explicitly latches/releases meter bit15 under the SVP mutex; native protocol is not hardware-validated in this driver')
    for name in files:
        data=(folder/name).read_bytes();plan['images'][name]={'bytes':len(data),'sha256':hashlib.sha256(data).hexdigest()}
    sources=['kernel/drivers/gpu/drm/tiny/h726-svp-hdr-reference.h','kernel/drivers/gpu/drm/tiny/h726-hdr-hist.h',
             'tools/hdr/gen-reference.py','tools/hdr/hdr-reference.h','tools/hdr/p010-stage.h',
             'kernel/drivers/gpu/drm/tiny/h726-afbd.c','kernel/drivers/gpu/drm/tiny/h726-svp-sdr.h',
             'kernel/drivers/gpu/drm/tiny/h726-svp.h','tools/svp/stat-regs.txt']
    plan['source_sha256']={s:hashlib.sha256((ROOT/s).read_bytes()).hexdigest() for s in sources}
    (folder/'test-plan.json').write_text(json.dumps(plan,indent=2)+'\n',encoding='utf-8')
    print('Prepared '+str(folder/'test-plan.json')+'; no device commands issued')


if __name__=='__main__':main()
