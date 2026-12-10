#!/usr/bin/env python3
"""Compare hdmidump.py snapshots: locked / locked2 / nosignal, plus the SVP
pages against Android's decoded-video SDR capture.

usage: snapdiff.py SNAPDIR [--show PAGE]
Per page: non-zero registers, volatile (locked != locked2), signal-dependent
(locked == locked2 != nosignal) and, for SVP pages, differences from the
decoded-video SDR state (docs/logs/2026-11-11-android-svp-regs).
"""
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
REF = os.path.join(ROOT, "docs/logs/2026-11-11-android-svp-regs")


def load(d, page):
    f = os.path.join(d, "%05x.txt" % page)
    if not os.path.exists(f):
        return None
    out = {}
    for l in open(f):
        a, v = l.split()
        out[int(a, 16)] = None if v.startswith("-") else int(v, 16)
    return out


def video_sdr(page):
    f = os.path.join(REF, "%05x.txt" % page)
    if not os.path.exists(f):
        return None
    vals = {}
    for l in open(f):
        w = l.split()
        vals[int(w[0], 16)] = (int(w[4], 16), "volatile" in w)
    return vals


def main():
    d = sys.argv[1]
    show = int(sys.argv[3], 16) if len(sys.argv) > 3 and sys.argv[2] == "--show" else None
    pages = sorted(int(f[:5], 16) for f in os.listdir(os.path.join(d, "hdmi-locked")) if f[0] == "0" and f.endswith(".txt") and len(f) == 9)
    print("page   regs  nonzero volatile signal  vs-video")
    for p in pages:
        L, L2, N = (load(os.path.join(d, s), p) for s in ("hdmi-locked", "hdmi-locked2", "hdmi-nosignal"))
        vid = video_sdr(p)
        nz = sum(1 for v in L.values() if v)
        vol = [a for a in L if L[a] != L2.get(a)]
        sig = [a for a in L if L[a] == L2.get(a) and N and L[a] != N.get(a)]
        vv = []
        if vid is not None:
            vv = [a for a in L if a not in vol and not vid.get(a, (0, False))[1]
                  and L[a] != vid.get(a, (0, False))[0]]
        print("%05x %5d %7d %8d %6d %9s" % (p, len(L), nz, len(vol), len(sig), len(vv) if vid is not None else "-"))
        if show == p:
            for a in sorted(L):
                tags = []
                if a in vol: tags.append("vol")
                if a in sig: tags.append("sig")
                if a in vv: tags.append("video=%08x" % vid.get(a, (0, 0))[0])
                if L[a] or tags:
                    w = 2 if p in (0x06800, 0x06801, 0x06840, 0x06841, 0x06880) else 8
                    fmt = lambda x: "%0*x" % (w, x) if x is not None else "-" * w
                    print("  %08x %s %s nosig %s %s" % (a, fmt(L[a]), fmt(L2.get(a)), fmt(N.get(a) if N else None), " ".join(tags)))


if __name__ == "__main__":
    main()
