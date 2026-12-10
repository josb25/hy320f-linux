#!/usr/bin/env python3
"""Read-only probe of stock Android's HDMI display path for one source mode.

Run on the PC with `adb forward tcp:1234 tcp:1234` and HDMI input shown in
stock Android. Uses the dp telnet shell (tools/android-re/dptelnet.py); it
only issues `reg r8/r32` reads.

  modeprobe.py LABEL [--dump]

Prints and saves (to work/hdmi-modes/LABEL/, git-ignored):
- panel CRTC frame period (0x052ffd64, 200 MHz timestamp) -> panel Hz
- main CRTC period (0x052ffe68) -> Hz (stock locks it to the input)
- receiver geometry (LINK 0x28-0x3f bytes) and deep-colour code (0x111)
- with --dump: full pages of the CRTC, panel, VPANEL, scaler/FRC, NR,
  VPROC and AFBD blocks for later diffing between modes.
"""
import json
import os
import re
import socket
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "android-re"))
import dptelnet  # noqa: E402

LINK = 0x06840000
TICK = 200e6
PAGES = [0x052ff000, 0x05300000, 0x051c0000, 0x052c0000, 0x05200000,
         0x05000000, 0x05140000, 0x05600000, 0x06940000, 0x050c0000]
RX = re.compile(rb"0x([0-9a-f]+)\s*=\s*0x([0-9a-f]+)", re.I)


class Shell:
    def __init__(self):
        self.s = socket.create_connection(("127.0.0.1", 1234), timeout=5)
        dptelnet.recv_all(self.s, 1.5)
        self.s.sendall(b"\r\n")              # the first command after connect is lost
        dptelnet.recv_all(self.s, 0.5)

    def seq(self, addr, n):
        """n back-to-back reads of one register, values in reply order."""
        self.s.sendall(b"reg r32 %08x\r\n" % addr * n)
        buf, t0 = b"", time.time()
        self.s.settimeout(0.3)
        while len(RX.findall(buf)) < n and time.time() - t0 < 30:
            try:
                buf += self.s.recv(65536)
            except socket.timeout:
                pass
        return [int(v, 16) for a, v in RX.findall(buf) if int(a, 16) == addr]

    def read(self, addrs, bits=32):
        self.s.sendall(b"".join(b"reg r%d %08x\r\n" % (bits, a) for a in addrs))
        buf, got, t0 = b"", {}, time.time()
        self.s.settimeout(0.3)
        while len(got) < len(addrs) and time.time() - t0 < 10:
            try:
                d = self.s.recv(65536)
            except socket.timeout:
                continue
            buf += d
            got = {int(a, 16): int(v, 16) for a, v in RX.findall(buf)}
        return got


def period(sh, addr, n=2000):
    """Frame period in 200 MHz ticks from a last-vsync timestamp register.
    Reads are slower than frames, so deltas are whole multiples of the
    period: take the largest period (20-90 Hz) that fits every delta."""
    vals = sh.seq(addr, n)
    seq = [v for i, v in enumerate(vals) if i == 0 or v != vals[i - 1]]
    d = sorted((b - a) & 0xffffffff for a, b in zip(seq, seq[1:]))
    if len(d) < 3:
        return None, len(d)
    for k in range(1, 12):
        p = d[0] / k
        if not TICK / 90 <= p <= TICK / 20:
            continue
        if max(abs(x / p - round(x / p)) for x in d) < 0.02:
            frames = sum(round(x / p) for x in d)
            return sum(d) / frames, len(d)
    return None, len(d)


def main():
    label = sys.argv[1]
    out = ROOT / "work" / "hdmi-modes" / label
    out.mkdir(parents=True, exist_ok=True)
    sh = Shell()
    res = {"label": label, "time": time.strftime("%Y-%m-%d %H:%M:%S")}
    for name, a in (("panel", 0x052ffd64), ("main", 0x052ffe68), ("ts_d68", 0x052ffd68), ("ts_e64", 0x052ffe64)):
        p, n = period(sh, a)
        res[name] = {"ticks": p, "hz": TICK / p if p else None, "samples": n}
    for lk in (LINK, LINK + 0x1000):
        g = sh.read([lk + o for o in list(range(0x28, 0x40)) + [0x111, 0x37a, 0x01]], 8)
        w = lambda o: g.get(lk + o, 0) << 8 | g.get(lk + o + 1, 0)   # big-endian pairs
        res["rx%05x" % (lk >> 12)] = {"htotal": w(0x28), "hactive": w(0x2a), "vtotal": w(0x34),
                     "vactive": w(0x36), "deep": g.get(lk + 0x111, 0) >> 4,
                     "presence": g.get(lk + 0x37a, 0) & 15, "lock": g.get(lk + 1, 0) >> 5 & 1}
    regs = sh.read([0x052ffd00 + o for o in range(0, 0x90, 4)] + [0x052ffe00 + o for o in range(0, 0x90, 4)]
                   + [0x05300000 + o for o in range(0, 0x60, 4)] + [0x052fff20, 0x052c0340, 0x05000440])
    res["regs"] = {"%08x" % a: "%08x" % v for a, v in sorted(regs.items())}
    print(json.dumps({k: v for k, v in res.items() if k != "regs"}, indent=1))
    (out / "probe.json").write_text(json.dumps(res, indent=1))
    if "--dump" in sys.argv:
        sh.s.close()
        for p in PAGES:
            n = len(dptelnet.dump(p, p + 0x1000, str(out / ("%05x.txt" % (p >> 12)))))
            print("page %08x: %d registers" % (p, n))


if __name__ == "__main__":
    main()
