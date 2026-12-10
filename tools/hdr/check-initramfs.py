#!/usr/bin/env python3
"""Verify the actual gzip/newc initramfs embedded in an ARM64 Image."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import zlib

LIMIT=32*1024*1024


def newc(data):
    pos=0;files={}
    for _ in range(10000):
        if data[pos:pos+6] not in (b'070701',b'070702') or pos+110>len(data):
            raise ValueError('invalid newc header')
        try:fields=[int(data[pos+6+i*8:pos+14+i*8],16) for i in range(13)]
        except ValueError:raise ValueError('invalid newc fields') from None
        size,n=fields[6],fields[11]
        if not 1<=n<=4096 or pos+110+n>len(data):raise ValueError('invalid newc name')
        name=data[pos+110:pos+110+n]
        if not name.endswith(b'\0'):raise ValueError('unterminated newc name')
        name=name[:-1].decode('ascii')
        while name.startswith('./'):name=name[2:]
        name=name.lstrip('/')
        start=(pos+110+n+3)&~3;end=start+size
        if end>len(data):raise ValueError('truncated newc entry')
        if name=='TRAILER!!!':return files
        if name in files:raise ValueError('duplicate newc entry')
        files[name]=data[start:end];pos=(end+3)&~3
    raise ValueError('newc entry limit exceeded')


def check_image(path):
    image=path.read_bytes();found=[]
    matches=list(re.finditer(b'\x1f\x8b\x08',image))
    if len(matches)>4096:raise ValueError('too many compressed members')
    for match in matches:
        decoder=zlib.decompressobj(31)
        try:raw=decoder.decompress(image[match.start():],LIMIT+1)
        except zlib.error:continue
        if not decoder.eof or len(raw)>LIMIT or not raw.startswith((b'070701',b'070702')):continue
        files=newc(raw)
        if 'init' in files and 'bin/busybox' in files:
            found.append((match.start(),len(raw),files))
    if len(found)!=1:raise ValueError('expected one complete embedded root initramfs')
    offset,size,files=found[0]
    script=files['init']
    if files.get('etc/usbcon',b'').strip()!=b'usbcon':
        raise ValueError('Image lacks etc/usbcon: SD/hub root startup would be skipped')
    for token in [b'find_root()',b'hy320f/rootfs.img',b'exec switch_root',b'usbhost']:
        if token not in script:raise ValueError('embedded init lacks expected SD/hub startup')
    return {'result':'PASS','image_sha256':hashlib.sha256(image).hexdigest(),
            'gzip_offset':offset,'uncompressed_cpio_bytes':size,'entries':len(files),
            'usbcon_marker_present':True,'sd_hub_root_startup_present':True,
            'checked_actual_embedded_image':True}


def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('image',type=Path);p.add_argument('--out',type=Path);args=p.parse_args()
    try:report=check_image(args.image)
    except ValueError as error:p.error(str(error))
    text=json.dumps(report,indent=2)+'\n'
    if args.out:args.out.write_text(text,encoding='utf-8')
    print(text,end='')


if __name__=='__main__':main()
