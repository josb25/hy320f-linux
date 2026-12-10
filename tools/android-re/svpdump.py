#!/usr/bin/env python3
"""Dump the SVP/AFBD register pages Android uses while a test clip plays.

usage: svpdump.py <clip on device, e.g. /sdcard/Movies/hdr10-test.mp4> <outdir>
Restarts playback before each block of pages so the 60 s clips suffice.
Needs `adb forward tcp:1234 tcp:1234`; ADB path in $ADB (default: adb).
"""
import os
import subprocess
import sys
import time

import dptelnet

# pages (addr >> 12) seen in main.TSE and in the dp libraries' register accesses
PAGES = [0x05000, 0x05001, 0x05040, 0x050bf, 0x050c0, 0x05100, 0x05140, 0x051c0,
         0x05200, 0x0524c, 0x052c0, 0x052ff, 0x05300, 0x05600, 0x06940]
ADB = os.environ.get("ADB", "adb")
PLAYER = "com.softwinner.TvdVideo/.TvdVideoActivity"


def play(clip):
    subprocess.run([ADB, "shell", "am force-stop com.softwinner.TvdVideo; sleep 1; "
                    "am start -a android.intent.action.VIEW -d file://%s -t video/mp4 -n %s"
                    " >/dev/null; sleep 6" % (clip, PLAYER)], check=True)


def main():
    clip, out = sys.argv[1], sys.argv[2]
    os.makedirs(out, exist_ok=True)
    for i in range(0, len(PAGES), 5):
        play(clip)
        sig = dptelnet.session(["", "app dump"], wait=1.5)[-1][1].decode(errors="replace")
        open(os.path.join(out, "appdump-%d.txt" % i), "w").write(sig)
        for p in PAGES[i:i + 5]:
            t = time.time()
            g = dptelnet.dump(p << 12, (p + 1) << 12, os.path.join(out, "%05x.txt" % p), batch=128)
            print("%05x: %d regs, %.0f s" % (p, len(g), time.time() - t), flush=True)


if __name__ == "__main__":
    main()
