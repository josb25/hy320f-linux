#!/usr/bin/env python3
"""Run the bounded NV12 test on a spare VT, then restore the original VT.

Requires root and /dev/tty0. Uses VT ioctls directly so kbd is not required.
"""
import argparse
import fcntl
import os
from pathlib import Path
import signal
import struct
import subprocess
import sys
import time

VT_GETSTATE, VT_ACTIVATE, VT_WAITACTIVE = 0x5603, 0x5606, 0x5607
base = Path('/root/svp')
child = None

def interrupted(signo, frame):
    del signo, frame
    raise KeyboardInterrupt

def switch(fd, vt):
    fcntl.ioctl(fd, VT_ACTIVATE, vt)
    fcntl.ioctl(fd, VT_WAITACTIVE, vt)

def main():
    global child, base
    parser = argparse.ArgumentParser(description=__doc__)
    source=parser.add_mutually_exclusive_group()
    source.add_argument('--video', type=Path)
    source.add_argument('--capture', type=Path)
    source.add_argument('--hdr-pattern',action='store_true')
    parser.add_argument('--hdr-reference',action='store_true')
    parser.add_argument('--base',type=Path,default=base)
    parser.add_argument('--path', choices=['direct','copy'], default='direct')
    args = parser.parse_args()
    base=args.base
    if args.hdr_reference and not args.video:parser.error('--hdr-reference requires --video')
    command = ([str(base/'svp-video'), '--play', '--'+args.path, str(args.video)]
               if args.video else [str(base/'nv12-plane'), '--run'])
    if args.hdr_pattern:command=[str(base/'nv12-hdr-pattern'),'--run']
    if args.hdr_reference:command+=['--hdr-reference']
    if args.capture:
        command=[str(base/'svp-video'), '--capture', '--play', str(args.capture)]
    log_name = 'drm-nv12-video-run.log' if args.video or args.capture else 'drm-nv12-run.log'
    if args.hdr_pattern:log_name='drm-hdr-pattern-run.log'
    if args.hdr_reference:log_name='drm-hdr-reference-run.log'
    fd = os.open('/dev/tty0', os.O_RDWR)
    state = bytearray(6)
    fcntl.ioctl(fd, VT_GETSTATE, state, True)
    original, _, _ = struct.unpack('HHH', state)
    if original != 1:
        raise SystemExit(f'Expected desktop on VT1, found VT{original}; no changes made')
    for sig in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP):
        signal.signal(sig, interrupted)
    try:
        print(f'Switching VT{original} -> VT2', flush=True)
        switch(fd, 2)
        time.sleep(2)
        subprocess.run([str(base / 'nv12-plane'), '--list'], check=True)
        with (base / log_name).open('w') as log:
            child = subprocess.Popen(command,
                                     stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                     text=True)
            for line in child.stdout:
                log.write(line)
                log.flush()
                print(line, end='', flush=True)
            result = child.wait()
        print(f'TEST_EXIT={result}', flush=True)
        return result
    finally:
        if child is not None and child.poll() is None:
            child.terminate()
            try:
                child.wait(timeout=10)
            except subprocess.TimeoutExpired:
                child.kill()
                child.wait()
        switch(fd, original)
        os.close(fd)
        print(f'Returned to VT{original}', flush=True)

if __name__ == '__main__':
    sys.exit(main())
