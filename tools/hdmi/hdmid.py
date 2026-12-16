#!/usr/bin/env python3
"""hy320f-hdmid: the HDMI input as a root service (config/hy320f-hdmi.service).

Brings the receiver up at boot (rxreplay.py clocks/rx/link, the MCU module,
as up.sh), publishes our 1080p 8-bit EDID (protocol.edid_1080p, the panel's
modes only; the stock EDID offers 4K, which the capture can't take) with
HPD low, then sets HPD high, so a source reads ours. Then it polls it every 0.1 s and keeps

  /run/hy320f-hdmi/pid      the daemon's PID (no status without it)
  /run/hy320f-hdmi/status   one line: "signal 1920x1080@60", "unsupported
                            WxH" or "no-signal"

for `hy320f-hdmi status|watch` (the launcher switches to HDMI on "signal").

A viewer (`hy320f-hdmi show`, run by the launcher as user tv) asks for the
picture by writing its PID to /run/hy320f-hdmi/show and removing it when it
ends; a PID that no longer runs counts as removed. While a viewer is there
and a 1920x1080 signal has been stable for STABLE polls, the daemon:

- restarts the capture (black first) and sets its window (watch.py);
- the first time only, routes the capture to the panel (watch.py route:
  capture -> SVP -> AFBD video channels). Routing without a signal left
  the panel black until a reboot (docs/hdmi-input.md, 2026-11-16), so it
  never routes without one;
- fades the desktop's layer out over the picture (VPANEL's OSD alpha).

Without a viewer or without a signal it fades the desktop back in, then
stops the capture and fills it black. The route stays set up under the
desktop, so switching is one blend register, as on stock: the panel
(VPANEL) blends the OSD layer (the desktop) over the video with one alpha
for the whole layer. The route leaves the OSD's format and blend mode alone
(route.OSD); with Android's values the desktop lost red (docs/hdmi-input.md,
2026-11-20). `rxreplay.py restore` once halted the main CRTC.

Register writes go to the undo log $HDMI_UNDO (default
/run/hy320f-hdmi/undo.txt; the boot's bring-up lines first).
"""
import contextlib
import fcntl
import io
import mmap
import os
import shutil
import struct
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
RUN = os.environ.get("HDMI_RUN", "/run/hy320f-hdmi")
MSP_FW = "/lib/firmware/h726/msp-patch.bin"
MSP_CARD = "/proc/asound/H726MSP"
AUDIO_ROUTE = "/usr/local/sbin/hy320f-audio-route"
os.environ.setdefault("HDMI_UNDO", os.path.join(RUN, "undo.txt"))
sys.path.insert(0, HERE)
import rxreplay as rr  # noqa: E402
import watch  # noqa: E402

POLL, STABLE = 0.1, 5
# While the picture shows, how often to look whether its viewer is still
# in front: the launcher draws Home at once, under the picture.
POLL_SHOWN = 0.01
# The desktop's layer over the video (vs-osd drv_panel_set_osd_alpha):
# VPANEL 0x6c bit 27 takes one alpha for the whole layer from 0x70 bits
# 0-7 (0 = only the video, 0xff = only the desktop). Our framebuffer has
# no alpha channel worth using, so per-pixel alpha (bit 27 clear) hid it.
OSD_BLEND, OSD_ALPHA, OSD_GLOBAL = 0x051c006c, 0x051c0070, 1 << 27
# The OSD's pixel format (vs-osd drv_osd_set_pixel_format): 0x0806c601 is
# uncompressed ARGB8888, what our DRM driver scans out. Android's 0x08061b01
# is its AFBD-compressed layout and read our pixels with alpha from red.
OSD_FORMAT, OSD_ARGB = 0x0524c01c, 0x0806c601
# A switch fades over about nine 60 Hz frames.
FADE, FADE_STEPS = 0.15, 9
# Frames the capture needs before the picture is worth fading in.
FIRST_FRAMES = 0.05
STATUS = os.path.join(RUN, "status")
SHOW = os.path.join(RUN, "show")
UI_CTRL, UI_LATCH = 0x05600140, 0x05600144
BLACK = rr.packed10(*rr.BLACK)
# Bits per channel by the receiver's deep-colour code (geometry "dc"): the
# TMDS clock runs that much faster than the pixel clock.
DEEP = {5: 1.25, 6: 1.5, 7: 2.0}


def log(msg):
    print(msg, flush=True)


def quiet(fn, *a):
    with contextlib.redirect_stdout(io.StringIO()) as out:
        fn(*a)
    return out.getvalue()


def run(*args):
    """A bring-up step; its output goes to the journal."""
    subprocess.run(args, cwd=HERE, check=True, stdout=sys.stdout, stderr=subprocess.STDOUT)


def _audio_route(*args):
    if not os.path.exists(AUDIO_ROUTE):
        return
    try:
        subprocess.run(
            [AUDIO_ROUTE, *args],
            check=False,
            stdout=sys.stdout,
            stderr=subprocess.STDOUT,
        )
    except OSError as exc:
        log("audio-route %s failed: %s" % (" ".join(args), exc))


def bring_up():
    _audio_route("stop")
    steps = ("rx", "link") if os.path.exists(watch.ROUTED) else ("clocks", "rx", "link")
    for step in steps:
        run(sys.executable, "rxreplay.py", step)
    subprocess.run(["rmmod", "h726_hdmi_mcu"], stderr=subprocess.DEVNULL)
    run("modprobe", "h726_hdmi_mcu", "allow_tx=1", "allow_control=1")
    time.sleep(1)
    run(sys.executable, "mcu-hpd.py", "1", "low")
    has_audio = os.path.exists(MSP_FW)
    if has_audio:
        subprocess.run(["modprobe", "sun50i-h726-msp"], stderr=subprocess.DEVNULL)
        msp_reset = "/sys/bus/platform/devices/6400000.audio-dsp/reset"
        if os.path.exists(msp_reset):
            try:
                with open(msp_reset, "w") as f:
                    f.write("1\n")
                time.sleep(0.15)
                _audio_route()
            except OSError as exc:
                log("MSP DSP reset failed: %s" % (exc,))
    import protocol
    edid = os.path.join(RUN, "edid.bin")
    with open(edid, "wb") as f:
        f.write(protocol.edid_1080p(audio=has_audio))
    try:
        run(sys.executable, "mcu-edid.py", "write", "0", edid)
    except subprocess.CalledProcessError:
        # The source then sees the MCU's EDID (stock: up to 4K); only
        # 1920x1080 shows.
        log("EDID not published")
    time.sleep(0.5)
    run(sys.executable, "mcu-hpd.py", "1", "high")


def write_status(line):
    tmp = STATUS + ".new"
    with open(tmp, "w") as f:
        f.write(line + "\n")
    os.replace(tmp, STATUS)


def describe(m, key):
    if key is None:
        return "no-signal"
    if key[0] == "unsupported":
        return "unsupported %dx%d" % key[1:3]
    w, h, ht, vt = key[:4]
    rate = rr.tmds_mhz(m) * 1e6 / DEEP.get(rr.geometry(m)["dc"], 1.0) / (ht * vt)
    return "signal %dx%d@%d" % (w, h, round(rate)) if rate else "signal %dx%d" % (w, h)


def wanted():
    """Whether a viewer runs: its PID is in SHOW, and it isn't stopped (the
    launcher freezes apps in the background with SIGSTOP; a frozen viewer
    is not on screen)."""
    try:
        with open(SHOW) as f:
            pid = int(f.read().split()[0])
        with open("/proc/%d/stat" % pid) as f:
            state = f.read().rsplit(")", 1)[1].split()[0]
    except (OSError, ValueError, IndexError):
        return False
    return state not in ("T", "t", "Z", "X")


def ui(m, on):
    v = m.r(UI_CTRL)
    if bool(v & 1) == on:
        return False
    quiet(m.w, UI_CTRL, v | 1 if on else v & ~1)
    # The latch may read back 1: written blind, or m.w skips it.
    quiet(m.w, UI_LATCH, 1, 4, 0)
    return True



_pages = {}


def raw_write(a, v):
    """A 32-bit register write through a cached /dev/mem page."""
    page = a & ~0xfff
    if page not in _pages:
        fd = os.open("/dev/mem", os.O_RDWR | os.O_SYNC)
        try:
            _pages[page] = mmap.mmap(fd, 0x1000, mmap.MAP_SHARED,
                                     mmap.PROT_READ | mmap.PROT_WRITE, offset=page)
        finally:
            os.close(fd)
    struct.pack_into("<I", _pages[page], a - page, v)


def osd_setup(m):
    """The desktop's layer as the switch needs it: ARGB, one alpha, on."""
    if m.r(OSD_FORMAT) != OSD_ARGB:
        raw_write(OSD_FORMAT, OSD_ARGB)
    v = m.r(OSD_BLEND)
    if not v & OSD_GLOBAL:
        raw_write(OSD_BLEND, v | OSD_GLOBAL)
    ui(m, True)


def fade(m, to):
    """Blends the desktop's layer to alpha `to` over FADE seconds."""
    v = m.r(OSD_ALPHA)
    start = v & 0xff
    for i in range(1, FADE_STEPS + 1):
        a = start + (to - start) * i // FADE_STEPS
        raw_write(OSD_ALPHA, (v & ~0xff) | a)
        if i < FADE_STEPS:
            time.sleep(FADE / FADE_STEPS)


def set_dac_source(use_i2s):
    """Switch H726 internal codec DAC Source between APB (0) and I2S (1)."""
    if not os.path.exists(MSP_FW):
        return
    val = "I2S" if use_i2s else "APB"
    if shutil.which("amixer"):
        subprocess.run(
            ["amixer", "-q", "-c", "0", "sset", "DAC Source", val],
            stderr=subprocess.DEVNULL,
        )
        return
    # Pure-Python ALSA control ioctl fallback (aarch64 struct layouts):
    # SNDRV_CTL_IOCTL_ELEM_WRITE = _IOWR('U', 0x13, struct snd_ctl_elem_value)
    # sizeof(snd_ctl_elem_value) = 1224 bytes on 64-bit Linux (64-byte id + 4 + 4 + 1024 + 128).
    try:
        fd = os.open("/dev/snd/controlC0", os.O_RDWR)
    except OSError:
        return
    try:
        buf = bytearray(1224)
        # struct snd_ctl_elem_id: numid=0, iface=MIXER(2), device=0, subdevice=0, name="DAC Source"
        struct.pack_into("<IIII", buf, 0, 0, 2, 0, 0)
        name = b"DAC Source"
        buf[16:16 + len(name)] = name
        # value.enumerated.item[0] sits at offset 72 on 64-bit Linux
        struct.pack_into("<I", buf, 72, 1 if use_i2s else 0)
        SNDRV_CTL_IOCTL_ELEM_WRITE = 0xC4C85513
        fcntl.ioctl(fd, SNDRV_CTL_IOCTL_ELEM_WRITE, buf)
    except OSError as exc:
        log("DAC Source -> %s failed: %s" % (val, exc))
    finally:
        os.close(fd)


def audio_enable(on):
    """Enable/disable HDMI-in audio routing (rxaud-on + codec DAC Source).

    With the MSP playback PCM all sound goes through the DSP and the DAC
    stays on I2S (hy320f-audio-route sets it at boot); only the receiver
    side follows the input then.
    """
    if not os.path.exists(MSP_FW):
        return
    try:
        msp_card = os.path.basename(os.readlink(MSP_CARD)).removeprefix("card")
        bridge = os.path.exists("/dev/snd/pcmC%sD0p" % msp_card)
    except OSError:
        bridge = False
    if on:
        try:
            subprocess.run(
                [sys.executable, os.path.join(HERE, "rxaud-on.py")],
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
                check=False,
            )
        except OSError as exc:
            log("rxaud-on failed: %s" % (exc,))
        set_dac_source(True)
    elif not bridge:
        set_dac_source(False)


class Daemon:
    """The state between polls: the signal seen, how many polls it has
    been the same, the status line, and the signal the capture runs for
    while shown (None while the desktop shows)."""

    def __init__(self, m):
        self.m = m
        self.key, self.same, self.status, self.live = None, 0, None, None
        self.garbled, self.last_recover = 0, 0.0

    def tick(self, key, show):
        m = self.m
        # Detect wedged HDMI RX timing detector (PHY+TMDS locked, yet h==0 or
        # tiny fluctuating ht/vt totals) and recover automatically via rx+link.
        garbled = (
            self.live is None
            and key is not None
            and key[0] == "unsupported"
            and (key[1] == 0 or key[2] == 0 or key[3] < 200 or key[4] < 200)
        )
        if garbled:
            self.garbled += 1
            now = time.monotonic()
            if self.garbled >= 15 and now - self.last_recover >= 10.0:
                log("receiver wedged (%s); resetting rx+link" % (key,))
                self.garbled = 0
                self.last_recover = now
                try:
                    run(sys.executable, "rxreplay.py", "rx")
                    run(sys.executable, "rxreplay.py", "link")
                except Exception as exc:
                    log("rx+link recovery failed: %s" % (exc,))
                self.key, self.same = None, 0
                return
        else:
            self.garbled = 0
        self.same = self.same + 1 if key == self.key else 0
        self.key = key
        settled = self.same >= STABLE
        if self.same == STABLE:
            line = describe(m, key)
            if line != self.status:
                self.status = line
                write_status(line)
                log(line)
        usable = key is not None and key[0] != "unsupported"
        if self.live is not None and (not show or not usable):
            audio_enable(False)
            fade(m, 0xff)
            quiet(rr.capstop, m)
            rr.capfill(BLACK)
            log("hidden" if not show else "signal lost: desktop")
            self.live = None
        elif show and usable and settled and key != self.live:
            if self.live is None:
                batch = getattr(m, "batch_undo", None)
                if batch is not None:
                    with batch(quiet=True):
                        rr.capstop(m)
                        rr.cap(m, BLACK)
                else:
                    quiet(rr.capstop, m)
                    quiet(rr.cap, m, BLACK)
            log("capture: " + quiet(rr.capwin, m).strip())
            if not os.path.exists(watch.ROUTED):
                watch.route(m)
                log("routed to the panel")
            osd_setup(m)
            if self.live is None:
                time.sleep(FIRST_FRAMES)
                fade(m, 0)
            audio_enable(True)
            self.live = key


def main():
    os.makedirs(RUN, exist_ok=True)
    # tv (the launcher's user) may create and remove the request file.
    os.chmod(RUN, 0o1777)
    # The undo log stays across restarts (its first values are the boot
    # values); /run empties at boot. Keep watch.ROUTED across restarts so
    # restarting the service never re-runs clocks/route while SVP is routed.
    with contextlib.suppress(FileNotFoundError):
        os.remove(STATUS)
    with open(os.path.join(RUN, "pid"), "w") as f:
        f.write("%d\n" % os.getpid())
    bring_up()
    m = rr.Mem()
    if not rr.tv_clocked(m):
        sys.exit("TV block not clocked after bring-up")
    # Pre-parse static capture + SVP/AFBD snapshot files into memory once at
    # boot so the first HDMI open routes in milliseconds.
    try:
        rr.load_ref(os.path.join(rr.REF, "hdmi-locked", "06940.txt"))
        watch.prepare()
    except OSError as exc:
        log("pre-cache skipped: %s" % (exc,))
    # The desktop shows until a viewer asks for the picture (a daemon
    # stopped while showing it left the alpha at 0).
    osd_setup(m)
    fade(m, 0xff)
    # No status until the first stable reading: "absent" until then, so a
    # picture already there at boot (or a restart) doesn't count as newly
    # arriving and switch the launcher to it.
    log("receiver up")
    daemon = Daemon(m)
    while True:
        daemon.tick(watch.signal(m), wanted())
        # While shown, look for the viewer leaving every POLL_SHOWN.
        end = time.monotonic() + POLL
        while daemon.live is not None and time.monotonic() < end and wanted():
            time.sleep(POLL_SHOWN)
        time.sleep(max(0.0, end - time.monotonic()))

if __name__ == "__main__":
    main()
