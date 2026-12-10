#!/usr/bin/env python3
"""Read the counter strip in latency-pattern.html from a two-display recording.

ROIs must cover exactly the 25 bars, left to right. Reports relative displayed
frame age, not calibrated HDMI input-to-photon latency. OpenCV is needed only
for video processing, not the pure decoder or its tests.
"""
import argparse
import csv
import json
import statistics
from pathlib import Path

def encode_counter(value):
    if not 0<=value<65536:
        raise ValueError('16-bit counter required')
    gray=value^(value>>1)
    data=[(gray>>i)&1 for i in range(15,-1,-1)]
    return [1,0,1,0,0,1,0,1]+data+[sum(data)&1]

def decode_counter(bits):
    if len(bits)!=25 or any(v not in (0,1) for v in bits):
        return None
    if list(bits[:8])!=[1,0,1,0,0,1,0,1] or (sum(bits[8:24])&1)!=bits[24]:
        return None
    gray=0
    for bit in bits[8:24]: gray=(gray<<1)|bit
    value=gray
    while gray:
        gray>>=1; value^=gray
    return value

def lag_frames(reference,projected):
    delta=(reference-projected)&65535
    return delta if delta<512 else None

def parse_roi(text):
    try: roi=tuple(map(int,text.split(',')))
    except ValueError as e: raise argparse.ArgumentTypeError('use x,y,width,height') from e
    if len(roi)!=4 or min(roi[:2])<0 or min(roi[2:])<=0:
        raise argparse.ArgumentTypeError('use nonnegative x,y and positive width,height')
    return roi

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('video',type=Path)
    p.add_argument('--source-roi',type=parse_roi,required=True)
    p.add_argument('--projector-roi',type=parse_roi,required=True)
    p.add_argument('--source-hz',type=float,default=60)
    p.add_argument('--csv',type=Path,required=True)
    args=p.parse_args()
    if not 1<=args.source_hz<=240: p.error('source refresh must be 1..240 Hz')
    try: import cv2
    except ImportError: raise SystemExit('video analysis needs Python OpenCV (cv2)')
    cap=cv2.VideoCapture(str(args.video))
    if not cap.isOpened(): raise SystemExit('cannot open video')
    def counter(frame,roi):
        x,y,w,h=roi
        if x+w>frame.shape[1] or y+h>frame.shape[0]:
            raise ValueError('ROI exceeds video dimensions')
        gray=cv2.cvtColor(frame[y:y+h,x:x+w],cv2.COLOR_BGR2GRAY)
        samples=[]
        for i in range(25):
            a=int((i+.3)*w/25); b=max(a+1,int((i+.7)*w/25))
            samples.append(float(gray[h//3:max(h//3+1,2*h//3),a:b].mean()))
        if max(samples)-min(samples)<40: return None
        mid=(max(samples)+min(samples))/2
        return decode_counter([int(v>mid) for v in samples])
    results=[]; index=0
    try:
        with args.csv.open('w',newline='') as out:
            writer=csv.writer(out); writer.writerow(['camera_frame','source_counter','projector_counter','lag_source_frames'])
            while True:
                ok,frame=cap.read()
                if not ok: break
                source=counter(frame,args.source_roi); projected=counter(frame,args.projector_roi)
                if source is not None and projected is not None:
                    lag=lag_frames(source,projected)
                    if lag is not None:
                        results.append(lag); writer.writerow([index,source,projected,lag])
                index+=1
        fps=cap.get(cv2.CAP_PROP_FPS)
    finally: cap.release()
    if not results: raise SystemExit('no valid paired strips; check ROIs, orientation and exposure')
    print(json.dumps({'measurement':'relative displayed-frame age; not calibrated input-to-photon latency',
                      'valid_pairs':len(results),'camera_frames':index,'camera_fps':fps,
                      'source_hz_assumed':args.source_hz,'median_lag_frames':statistics.median(results),
                      'median_lag_ms':1000*statistics.median(results)/args.source_hz,
                      'max_lag_frames':max(results),'min_lag_frames':min(results)},indent=2))

if __name__=='__main__': main()
