#!/usr/bin/env python3
"""hdmid.py's decisions, with a fake register file (no /dev/mem)."""
import os
import signal
import subprocess
import tempfile
import time
import unittest

RUN = tempfile.mkdtemp(prefix="hdmid-test-")
os.environ["HDMI_RUN"] = RUN
os.environ.setdefault("HDMI_UNDO", os.path.join(RUN, "undo.txt"))
import hdmid  # noqa: E402

SIGNAL = (1920, 1080, 2200, 1125, 44, 5, 0)
OTHER = (1920, 1080, 2640, 1125, 44, 5, 0)


class Regs:
    """Registers as a dict; `w` as rxreplay.Mem's (old= for a blind write)."""

    def __init__(self):
        # As after boot: the desktop's layer on, Android's OSD values from an
        # earlier route, full alpha.
        self.regs = {hdmid.UI_CTRL: 0x11, hdmid.OSD_FORMAT: 0x08061b01,
                     hdmid.OSD_BLEND: 0x21000000, hdmid.OSD_ALPHA: 0xff}
        self.latches = 0

    def r(self, a, w=4):
        return self.regs.get(a, 0)

    def w(self, a, v, w=4, old=None):
        if a == hdmid.UI_LATCH:
            self.latches += 1
        self.regs[a] = v
        return True


class DaemonTests(unittest.TestCase):
    def setUp(self):
        self.calls = []
        self.statuses = []
        self.routed = os.path.join(RUN, "routed")
        if os.path.exists(self.routed):
            os.remove(self.routed)
        hdmid.watch.ROUTED = self.routed
        note = lambda name: lambda *a: self.calls.append(name)
        hdmid.rr.capstop = note("capstop")
        hdmid.rr.cap = note("cap")
        hdmid.rr.capwin = note("capwin")
        hdmid.rr.capfill = note("black")

        def route(m):
            self.calls.append("route")
            open(self.routed, "w").close()

        hdmid.watch.route = route
        hdmid.FADE = hdmid.FIRST_FRAMES = 0
        hdmid.describe = lambda m, key: "no-signal" if key is None else "signal 1920x1080@60"
        hdmid.write_status = self.statuses.append
        hdmid.log = lambda msg: None
        self.m = Regs()
        self.alphas = []

        def raw_write(a, v):
            if a == hdmid.OSD_ALPHA:
                self.alphas.append(v & 0xff)
            self.m.regs[a] = v

        hdmid.raw_write = raw_write
        self.d = hdmid.Daemon(self.m)

    def ticks(self, n, key, show):
        for _ in range(n):
            self.d.tick(key, show)

    def ui_on(self):
        return bool(self.m.regs[hdmid.UI_CTRL] & 1)

    def desktop(self):
        """How much of the desktop shows over the video, 0-255."""
        return self.m.regs[hdmid.OSD_ALPHA] & 0xff

    def test_status_follows_a_stable_signal(self):
        self.ticks(3, SIGNAL, False)
        self.assertEqual(self.statuses, [])
        self.ticks(5, SIGNAL, False)
        self.assertEqual(self.statuses, ["signal 1920x1080@60"])
        self.ticks(10, None, False)
        self.assertEqual(self.statuses, ["signal 1920x1080@60", "no-signal"])
        self.assertEqual(self.calls, [], "nothing shown without a viewer")
        self.assertEqual(self.desktop(), 0xff)

    def test_a_viewer_routes_once_and_fades_the_desktop_out(self):
        self.ticks(10, SIGNAL, True)
        self.assertEqual(self.calls, ["capstop", "cap", "capwin", "route"])
        self.assertEqual(self.desktop(), 0)
        self.assertEqual(self.alphas, sorted(self.alphas, reverse=True), "a fade, down")
        self.assertGreater(len(self.alphas), 2)
        # The desktop's layer stays on, in our format, with one alpha.
        self.assertTrue(self.ui_on())
        self.assertEqual(self.m.regs[hdmid.OSD_FORMAT], hdmid.OSD_ARGB)
        self.assertTrue(self.m.regs[hdmid.OSD_BLEND] & hdmid.OSD_GLOBAL)
        # The viewer ends: the desktop fades in first, then black.
        self.calls.clear()
        self.alphas.clear()
        self.ticks(1, SIGNAL, False)
        self.assertEqual(self.calls, ["capstop", "black"])
        self.assertEqual(self.alphas, sorted(self.alphas))
        self.assertEqual(self.desktop(), 0xff)
        # A new viewer: capture again (the fake keeps the route mark).
        self.calls.clear()
        self.ticks(1, SIGNAL, True)
        self.assertEqual(self.calls, ["capstop", "cap", "capwin"])
        self.assertEqual(self.desktop(), 0)

    def test_never_routes_without_a_signal(self):
        self.ticks(20, None, True)
        self.ticks(20, ("unsupported", 1280, 720, 1650, 750), True)
        self.assertEqual(self.calls, [])
        self.assertEqual(self.desktop(), 0xff)

    def test_a_lost_signal_shows_the_desktop_and_a_new_mode_resets_the_window(self):
        self.ticks(10, SIGNAL, True)
        self.calls.clear()
        self.ticks(1, None, True)
        self.assertEqual(self.calls, ["capstop", "black"])
        self.assertEqual(self.desktop(), 0xff)
        self.calls.clear()
        self.ticks(10, SIGNAL, True)
        self.alphas.clear()
        self.ticks(10, OTHER, True)
        self.assertEqual(self.calls, ["capstop", "cap", "capwin", "capwin"])
        self.assertEqual(self.alphas, [], "a new mode under the picture: no fade")
        self.assertEqual(self.desktop(), 0)

    def test_wanted_needs_a_running_viewer(self):
        show = hdmid.SHOW
        if os.path.exists(show):
            os.remove(show)
        self.assertFalse(hdmid.wanted())
        with open(show, "w") as f:
            f.write("%d\n" % os.getpid())
        self.assertTrue(hdmid.wanted())
        with open(show, "w") as f:
            f.write("999999999\n")
        self.assertFalse(hdmid.wanted())
        # A frozen viewer (SIGSTOP) is not on screen.
        child = subprocess.Popen(["sleep", "30"])
        try:
            with open(show, "w") as f:
                f.write("%d\n" % child.pid)
            self.assertTrue(hdmid.wanted())
            child.send_signal(signal.SIGSTOP)
            time.sleep(0.2)
            self.assertFalse(hdmid.wanted())
        finally:
            child.kill()
            child.wait()
        os.remove(show)


if __name__ == "__main__":
    unittest.main()
