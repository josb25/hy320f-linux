#!/usr/bin/env python3
"""Paired 24-frame HDR GPU benchmark; local fixture, no dropped-frame shortcut."""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import resource
import signal
import socket
import subprocess
import tempfile
import time

spec=importlib.util.spec_from_file_location('reference',Path(__file__).with_name('gpu-reference.py'))
reference=importlib.util.module_from_spec(spec)
spec.loader.exec_module(reference)


def run(player,fixture,library,output,mode,variant='reference',frames=24):
    env=os.environ.copy()
    env['LD_LIBRARY_PATH']=str(library)+':/opt/hy320f-ffmpeg/lib'
    options=reference.OPTIONS.copy()
    options[options.index('--hwdec=no')]='--hwdec='+mode
    options[options.index('--frames=100')]='--frames='+str(frames)
    options+=['--hwdec-software-fallback=no','--hwdec-codecs=hevc',
              '--untimed','--framedrop=no','--video-sync=desync','--opengl-swapinterval=0']
    if variant=='simple-sampling':options+=['--cscale=bilinear','--dither-depth=no']
    if variant=='ordered-dither':options+=['--cscale=bilinear','--dither=ordered','--dither-depth=8']
    if variant == 'bt2390-lut':
        options.append('--hdr-bt2390-lut=yes')
    listing=subprocess.check_output([str(player),'--list-options'],env=env,text=True,timeout=10)
    options=reference.compatible_options(options,listing)
    subprocess.run([str(player),*options,'--list-options'],env=env,stdout=subprocess.DEVNULL,check=True,timeout=10)
    samples=[];pending={};buffer=b'';request_id=0;ipc=None;peak_rss=0;peak_swap=0
    with tempfile.TemporaryDirectory(prefix='hdr-gpu-ipc-') as tmp:
        ipc_path=Path(tmp)/'mpv.sock'
        command=[str(player),*options,'--input-ipc-server='+str(ipc_path),'--',str(fixture)]
        with (output/(mode+'.log')).open('x',encoding='utf-8') as log:
            before=resource.getrusage(resource.RUSAGE_CHILDREN);start=time.monotonic()
            child=subprocess.Popen(command,env=env,stdout=log,stderr=subprocess.STDOUT,start_new_session=True)
            timed_out=False
            try:
                while child.poll() is None:
                    try:
                        status=Path('/proc')/str(child.pid)/'status'
                        for line in status.read_text().splitlines():
                            if line.startswith('VmRSS:'):peak_rss=max(peak_rss,int(line.split()[1]))
                            if line.startswith('VmSwap:'):peak_swap=max(peak_swap,int(line.split()[1]))
                    except (FileNotFoundError,ProcessLookupError):pass
                    if time.monotonic()-start>30:
                        timed_out=True;os.killpg(child.pid,signal.SIGTERM)
                        break
                    if ipc is None and ipc_path.exists():
                        ipc=socket.socket(socket.AF_UNIX,socket.SOCK_STREAM)
                        ipc.settimeout(0.1)
                        try:ipc.connect(str(ipc_path))
                        except OSError:ipc.close();ipc=None
                    if ipc:
                        try:
                            for prop in ['playback-time','frame-drop-count','decoder-frame-drop-count','vo-passes']:
                                request_id+=1;pending[request_id]=prop
                                ipc.sendall((json.dumps({'command':['get_property',prop],'request_id':request_id})+'\n').encode())
                            read_until=time.monotonic()+0.15
                            while time.monotonic()<read_until:
                                chunk=ipc.recv(65536)
                                if not chunk:break
                                buffer+=chunk
                                if len(buffer)>2*1024*1024:raise ValueError('IPC response limit')
                                while b'\n' in buffer:
                                    line,buffer=buffer.split(b'\n',1);reply=json.loads(line)
                                    prop=pending.pop(reply.get('request_id'),None)
                                    if prop and reply.get('error')=='success':
                                        samples.append({'wall_seconds':time.monotonic()-start,'property':prop,'data':reply.get('data')})
                        except (OSError,TimeoutError):pass
                    if len(samples)>1000:raise ValueError('IPC sample limit')
                    time.sleep(0.15)
                try:child.wait(timeout=5)
                except subprocess.TimeoutExpired:os.killpg(child.pid,signal.SIGKILL);child.wait()
            finally:
                if ipc:ipc.close()
                if child.poll() is None:os.killpg(child.pid,signal.SIGKILL);child.wait()
            after=resource.getrusage(resource.RUSAGE_CHILDREN)
            wall=time.monotonic()-start
    text=(output/(mode+'.log')).read_text(encoding='utf-8',errors='replace')
    report={'decode':mode,'exit':child.returncode,'timed_out':timed_out,'wall_seconds':wall,
            'cpu_seconds':after.ru_utime+after.ru_stime-before.ru_utime-before.ru_stime,
            'requested_frames':frames,'variant':variant,'bt2390_lut_created':bool(re.search(r'BT\.2390 LUT:[^\n]*created=1',text)),'framedrop_enabled':False,'untimed':True,
            'major_faults':after.ru_majflt-before.ru_majflt,
            'minor_faults':after.ru_minflt-before.ru_minflt,
            'peak_sampled_rss_kib':peak_rss,'peak_sampled_swap_kib':peak_swap,
            'hardware_decoder_confirmed':f'Using hardware decoding ({mode}).' in text,
            'samples':samples}
    (output/(mode+'.json')).write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')
    print(json.dumps({k:v for k,v in report.items() if k!='samples'}),flush=True)
    if child.returncode or timed_out or not report['hardware_decoder_confirmed'] or (variant == 'bt2390-lut' and not report['bt2390_lut_created']):
        raise ValueError('benchmark failed; inspect saved log before another test')


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--player',type=Path,required=True);p.add_argument('--library-dir',type=Path,required=True)
    p.add_argument('--variant',choices=['reference','simple-sampling','ordered-dither','bt2390-lut'],default='reference')
    p.add_argument('--decode',choices=['pair','v4l2request-copy','v4l2request'],default='pair')
    p.add_argument('--frames',type=int,choices=[12,24],default=24)
    p.add_argument('--out',type=Path,required=True);p.add_argument('fixture',type=Path);a=p.parse_args()
    if not os.environ.get('DISPLAY') and not os.environ.get('WAYLAND_DISPLAY'):p.error('existing graphical session required')
    if not a.fixture.is_file() or a.fixture.stat().st_size>16*1024*1024 or hashlib.sha256(a.fixture.read_bytes()).hexdigest()!=reference.SHA:
        p.error('only known local HDR fixture accepted')
    a.out.mkdir() # Existing results are never overwritten.
    modes=['v4l2request-copy','v4l2request'] if a.decode=='pair' else [a.decode]
    for mode in modes:
        run(a.player.resolve(strict=True),a.fixture.resolve(),a.library_dir.resolve(strict=True),a.out,mode,a.variant,a.frames)


if __name__=='__main__':main()
