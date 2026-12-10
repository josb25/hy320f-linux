#!/usr/bin/env python3
"""Snapshot stock Android's HDMI input path for a later Debian replay.

usage: hdmidump.py STATE OUTDIR      (STATE e.g. hdmi-locked, hdmi-nosignal)

Read only, through tvserver's dp shell (adb forward tcp:1234 tcp:1234).
Receiver regions are read as bytes, like stock (_dp_reg_r8): PHY
0x06800000 (2 pages), LINK 0x06840000 (2 pages), audio PLL 0x06880000.
TSE/capture pages 0x068c0, 0x06940, 0x06980 and the SVP pages are read as
32-bit words. Also saves `app dump`, `ma cap dump` and the clock summary.
Reading status registers can clear sticky bits in the stock driver.
Page 0x05100 is left out: reading past 0x05100400 with HDMI selected hung
the SoC (watchdog reboot, 2026-11-13); it read fine during video playback.
"""
import os
import subprocess
import sys
import time

import dptelnet

BYTE_PAGES = [0x06800, 0x06801, 0x06840, 0x06841, 0x06880]
WORD_PAGES = [0x068c0, 0x06940, 0x06980,
              0x05000, 0x05001, 0x05040, 0x050c0, 0x05140, 0x051c0,
              0x05200, 0x0524c, 0x052c0, 0x052ff, 0x05300, 0x05600]
ADB = os.environ.get("ADB", "adb")


def main():
    state, out = sys.argv[1], sys.argv[2]
    d = os.path.join(out, state)
    os.makedirs(d, exist_ok=True)
    for name, cmds in (("appdump", ["", "app dump"]), ("macap", ["", "ma cap dump", "ma dma cap"])):
        txt = "".join("=== %s\n%s\n" % (c, r.decode(errors="replace"))
                      for c, r in dptelnet.session(cmds, wait=1.5))
        open(os.path.join(d, name + ".txt"), "w", encoding="utf-8").write(txt)
    clk = subprocess.run([ADB, "shell", "cat /sys/kernel/debug/clk/clk_summary"],
                         capture_output=True, text=True).stdout
    open(os.path.join(d, "clk_summary.txt"), "w", encoding="utf-8").write(clk)
    for pages, bits in ((BYTE_PAGES, 8), (WORD_PAGES, 32)):
        for p in pages:
            t = time.time()
            g = dptelnet.dump(p << 12, (p + 1) << 12, os.path.join(d, "%05x.txt" % p),
                              batch=128, bits=bits)
            print("%s %05x: %d regs, %.0f s" % (state, p, len(g), time.time() - t), flush=True)


if __name__ == "__main__":
    main()
