#!/usr/bin/env python3
"""Bounded local GPU tone-mapping comparison for the known HDR fixture.

Software decode is the default; V4L2-request requires an explicit option. This is an independent comparison,
not a replacement for the Cedrus/SVP path or a real-time performance claim.
No kernel registers, device reboot, server transcoding or network input.
"""
import argparse
import hashlib
import json
import os
import re
from pathlib import Path
import shutil
import signal
import subprocess
import sys
import time

SHA='ca87b2bd88e8748098e6d04d97b7de2d68466abc2b6cb8ab2183a7bbfe905a0f'
OPTIONS=['--no-config','--load-scripts=no','--ytdl=no','--audio=no','--sub=no',
         '--vo=gpu','--gpu-api=opengl','--hwdec=no',
         '--target-prim=bt.709','--target-trc=gamma2.2','--target-peak=100',
         '--tone-mapping=bt.2390','--hdr-compute-peak=no','--dither-depth=8',
         '--frames=100','--length=8','--keep-open=no','--loop-file=no',
         '--fullscreen=no','--osd-level=0','--msg-level=vo/gpu=v,vd=v']



def compatible_options(options, listing):
    # Scripting-disabled builds omit these CLI options altogether. All other
    # options still go through the player's normal fail-closed validation.
    names=set(re.findall(r'^\s*--([\w-]+)',listing,re.M))
    optional={'--load-scripts=no','--ytdl=no'}
    return [o for o in options if o not in optional or o[2:].split('=')[0] in names]


def main():
    p=argparse.ArgumentParser(description=__doc__)
    mode=p.add_mutually_exclusive_group();mode.add_argument('--plan',action='store_true');mode.add_argument('--run',action='store_true')
    p.add_argument('--mpv',type=Path,help='explicit separate player executable')
    p.add_argument('--library-dir',type=Path,help='private prototype runtime libraries')
    p.add_argument('--decode',choices=['software','v4l2request-copy','v4l2request'],default='software')
    p.add_argument('--ffmpeg-prefix',type=Path,default=Path('/opt/hy320f-ffmpeg'))
    p.add_argument('fixture',type=Path);p.add_argument('--log',type=Path,default=Path('hdr-gpu-reference.log'));args=p.parse_args()
    fixture=args.fixture.resolve(strict=True)
    if not fixture.is_file() or fixture.stat().st_size>16*1024*1024 or hashlib.sha256(fixture.read_bytes()).hexdigest()!=SHA:
        p.error('only the validated local HDR reference fixture is accepted')
    executable=str(args.mpv.resolve(strict=True)) if args.mpv else shutil.which('mpv')
    options=OPTIONS.copy();child_env=os.environ.copy()
    if args.decode!='software':
        options[options.index('--hwdec=no')]='--hwdec='+args.decode
        options+=['--hwdec-software-fallback=no','--hwdec-codecs=hevc']
        child_env['LD_LIBRARY_PATH']=str(args.ffmpeg_prefix.resolve()/'lib')
    if args.library_dir:
        private=str(args.library_dir.resolve(strict=True))
        child_env['LD_LIBRARY_PATH']=private+(':'+child_env['LD_LIBRARY_PATH'] if child_env.get('LD_LIBRARY_PATH') else '')
    command=[executable or 'mpv',*options,'--',str(fixture)]
    if args.plan or not args.run:
        print(json.dumps({'command':command,'mpv_available':bool(executable),
              'decode':args.decode+' HEVC Main10; GPU shader tone mapping',
              'child_LD_LIBRARY_PATH':child_env.get('LD_LIBRARY_PATH'),
              'target':'nominal BT.709/gamma2.2 SDR 100 nits, not measured projection luminance',
              'runtime_validated':False,'hardware_decode_integration':False},indent=2));return 0
    if os.name!='posix' or not executable:p.error('requires Linux with mpv installed')
    if not (os.environ.get('DISPLAY') or os.environ.get('WAYLAND_DISPLAY')):
        p.error('run from the existing graphical desktop session')
    if args.decode!='software' and not (args.ffmpeg_prefix/'lib/libavcodec.so.63').is_file():
        p.error('custom FFmpeg prefix unavailable; no playback started')
    listing=subprocess.check_output([executable,'--list-options'],env=child_env,text=True,timeout=10)
    options=compatible_options(options,listing)
    command=[executable,*options,'--',str(fixture)]
    # Validate this mpv build accepts all options without creating a window.
    subprocess.run([executable,*options,'--list-options'],env=child_env,stdout=subprocess.DEVNULL,check=True,timeout=10)
    print('Opening at most 100 frames / 8 seconds; decode='+args.decode+'; press q to close',flush=True)
    import resource
    with args.log.open('x',encoding='utf-8') as log:
        before=resource.getrusage(resource.RUSAGE_CHILDREN);start=time.monotonic()
        child=subprocess.Popen(command,env=child_env,stdout=log,stderr=subprocess.STDOUT,start_new_session=True)
        try:
            result=child.wait(timeout=30)
        except (subprocess.TimeoutExpired,KeyboardInterrupt):
            os.killpg(child.pid,signal.SIGTERM)
            try:child.wait(timeout=5)
            except subprocess.TimeoutExpired:
                os.killpg(child.pid,signal.SIGKILL);child.wait()
            result=1
        after=resource.getrusage(resource.RUSAGE_CHILDREN)
        print(json.dumps({'exit':result,'decode':args.decode,'wall_seconds':time.monotonic()-start,
              'cpu_seconds':after.ru_utime+after.ru_stime-before.ru_utime-before.ru_stime}),flush=True)
        return result


if __name__=='__main__':sys.exit(main())
