#!/usr/bin/env python3
"""HDMI input signal watcher, run after up.sh (which starts it).

Polls the receiver every 0.1 s:
- signal lost (LINK[1].5 or PHY[9ab].2 clear) or a timing other than
  1920x1080: stop the capture DMA and fill the capture buffer with black,
  so the panel shows black instead of stale or half-written frames;
- a 1920x1080 timing stable for STABLE polls: refill black, restart the
  capture from the stock config and set window/range (rxreplay.capwin);
  the first time after up.sh (no /run/hdmi-routed) also route the capture
  to the panel (`watch.py route` does only that).
  Restarting on every relock also resynchronises the capture after a
  source-side hot plug;
- timing or AVI quantization change while live: reapply capwin.

Register writes go to the rxreplay undo log (/root/hdmi-undo.txt).
"""
import contextlib
import io
import os
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rxreplay as rr  # noqa: E402

POLL, STABLE = 0.1, 5
BLACK = rr.packed10(*rr.BLACK)


def signal(m):
    """None without a usable signal, else a key that changes with the mode."""
    lk, pl, _ = rr.lockstate(m)
    if not (lk and pl):
        return None
    g = rr.geometry(m)
    if (g["w"], g["h"]) != (1920, 1080) or not g["hs"] or not g["vs"]:
        return ("unsupported", g["w"], g["h"], g["ht"], g["vt"])
    q = m.r(rr.LINK + 0x119, 1) >> 2 & 3
    return (g["w"], g["h"], g["ht"], g["vt"], g["hs"], g["vs"], q)


ROUTED = "/run/hdmi-routed"
HERE = os.path.dirname(os.path.abspath(__file__))
_ROUTE_PLAN = None


def prepare():
    """Pre-parse route.py's static register tables into memory at daemon boot."""
    global _ROUTE_PLAN
    import route as route_mod
    _ROUTE_PLAN = route_mod.prepare()


def route(m):
    """Capture ring -> SVP -> panel (route.py), under the desktop's layer
    (hdmid.py fades that out). Done once per bring-up, with the capture
    already running: routing without input left the panel black until a
    reboot (2026-11-16)."""
    import route as route_mod
    route_mod.apply_all(m, _ROUTE_PLAN)
    open(ROUTED, "w").close()


def quiet(fn, *a):
    with contextlib.redirect_stdout(io.StringIO()) as out:
        fn(*a)
    return out.getvalue()


def log(msg):
    print(time.strftime("%H:%M:%S"), msg, flush=True)


def main():
    m = rr.Mem()
    if not rr.tv_clocked(m):
        sys.exit("TV block not clocked: run up.sh first")
    if sys.argv[1:] == ["route"]:
        route(m)
        return
    live, last, same = None, None, 0
    while True:
        key = signal(m)
        same = same + 1 if key == last else 0
        last = key
        usable = key is not None and key[0] != "unsupported"
        if live is not None and (not usable or (same >= STABLE and key != live)):
            if not usable:
                quiet(rr.capstop, m)
                rr.capfill(BLACK)
                log("signal lost: black" if key is None else "unsupported %s: black" % (key,))
                live = None
            else:
                out = quiet(rr.capwin, m)
                log("mode change: " + out.strip())
                live = key
        elif live is None and usable and same >= STABLE:
            quiet(rr.capstop, m)
            quiet(rr.cap, m, BLACK)
            log("signal: " + quiet(rr.capwin, m).strip())
            if not os.path.exists(ROUTED):
                route(m)
                log("routed to the panel")
            live = key
        time.sleep(POLL)


if __name__ == "__main__":
    main()
