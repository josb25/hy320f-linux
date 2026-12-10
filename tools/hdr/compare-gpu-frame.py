#!/usr/bin/env python3
"""Compare the first displayed HDR fixture frame on both mpv shader paths."""
import argparse
from collections import Counter
import hashlib
import json
import os
from pathlib import Path
import re
import socket
import subprocess
import tempfile
import time

import importlib.util

spec = importlib.util.spec_from_file_location("reference", Path(__file__).with_name("gpu-reference.py"))
reference = importlib.util.module_from_spec(spec)
spec.loader.exec_module(reference)


def command(stream, *words):
    stream.write(json.dumps({"command": words, "request_id": 1}).encode() + b"\n")
    while True:
        line = stream.readline()
        if not line:
            raise RuntimeError("mpv disconnected before replying")
        reply = json.loads(line)
        if reply.get("request_id") == 1:
            if reply["error"] != "success":
                raise RuntimeError(reply)
            return reply.get("data")


def render(player, fixture, options, env, directory, variant, *, hardware=True):
    log_path = directory / (variant + ".log")
    png = directory / (variant + ".png")
    with tempfile.TemporaryDirectory() as scratch, log_path.open("x") as log:
        ipc_path = str(Path(scratch) / "mpv.sock")
        decode_options = [] if hardware else ["--hwdec=no", "--hwdec-software-fallback=yes", "--vd-lavc-threads=1"]
        args = [str(player), *options, *decode_options, "--hdr-bt2390-lut=" + ("yes" if variant == "lut" else "no"),
                "--input-ipc-server=" + ipc_path, "--", str(fixture)]
        child = subprocess.Popen(args, env=env, stdout=log, stderr=subprocess.STDOUT)
        try:
            deadline = time.monotonic() + 30
            while not (Path(ipc_path).exists() and "Dither to 8." in log_path.read_text(errors="replace")):
                if child.poll() is not None or time.monotonic() > deadline:
                    raise RuntimeError(f"no displayed frame, see {log_path}")
                time.sleep(0.1)
            with socket.socket(socket.AF_UNIX) as sock:
                sock.settimeout(12)
                sock.connect(ipc_path)
                with sock.makefile("rwb", buffering=0) as stream:
                    if command(stream, "get_property", "time-pos") != 0:
                        raise RuntimeError("expected paused first frame")
                    command(stream, "screenshot-to-file", str(png), "window")
                    command(stream, "quit")
            if child.wait(timeout=5):
                raise RuntimeError(f"mpv failed, see {log_path}")
        finally:
            if child.poll() is None:
                child.kill()
                child.wait()
    output = log_path.read_text(errors="replace")
    decoded = "Using hardware decoding (v4l2request)." in output if hardware else "yuv420p10 bt.2020-ncl/bt.2020/pq" in output and "Using hardware decoding" not in output
    if ("4096 samples, created=1" in output) != (variant == "lut") or not decoded:
        raise RuntimeError(f"unexpected render or decode path, see {log_path}")
    raw = subprocess.check_output(["ffmpeg", "-v", "error", "-threads", "1", "-i", png,
                                   "-pix_fmt", "rgb24", "-threads", "1", "-f", "rawvideo", "-"], timeout=30)
    size = subprocess.check_output(["ffprobe", "-v", "error", "-select_streams", "v:0",
                                    "-show_entries", "stream=width,height", "-of", "csv=p=0", png], text=True, timeout=10)
    return raw, tuple(map(int, size.strip().split(","))), re.search(r"GL_RENDERER='([^']+)'", output).group(1)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("player", "library-dir", "out"):
        parser.add_argument("--" + arg, type=Path, required=True)
    parser.add_argument("fixture", type=Path)
    args = parser.parse_args()
    fixture = args.fixture.resolve(strict=True)
    if fixture.stat().st_size > 16*1024*1024:
        parser.error("fixture exceeds size bound")
    digest = hashlib.sha256(fixture.read_bytes()).hexdigest()
    patterns = {reference.SHA: "gray", "90fa9d40337567b2cb404dbf0242b90e6312c9e363e4a128f60e6eba2c0676f4": "color"}
    if digest not in patterns:
        parser.error("expected the pinned gray or color fixture")
    player = args.player.resolve(strict=True)
    env = dict(os.environ, LD_LIBRARY_PATH=str(args.library_dir.resolve(strict=True)) + ":/opt/hy320f-ffmpeg/lib")
    listing = subprocess.check_output([player, "--list-options"], env=env, text=True, timeout=10)
    options = reference.compatible_options(reference.OPTIONS, listing)
    options[options.index("--hwdec=no")] = "--hwdec=v4l2request"
    options += ["--hwdec-software-fallback=no", "--hwdec-codecs=hevc", "--pause", "--dither=ordered",
                "--screenshot-format=png", "--input-terminal=no", "--input-vo-keyboard=no"]
    directory = args.out.resolve()
    directory.mkdir()
    a, size, renderer = render(player, fixture, options, env, directory, "analytic")
    b, size_b, renderer_b = render(player, fixture, options, env, directory, "lut")
    width, height = size
    if size != size_b or renderer != renderer_b or len(a) != len(b) or len(a) != width*height*3:
        raise ValueError("readbacks differ in dimensions or renderer")
    def bar_centers(frame):
        offsets = [((height//2)*width + (2*i+1)*width//16)*3 for i in range(8)]
        return [list(frame[offset:offset+3]) for offset in offsets]
    centers = bar_centers(a)
    software_centers = None
    errors = Counter(abs(x-y) for x, y in zip(a,b))
    if patterns[digest] == "gray":
        pattern_ok = all(x[1] < y[1] for x, y in zip(centers, centers[1:]))
    else:
        # Saturated BT.2020 colors are outside BT.709. Check hue ordering,
        # then report the software-decoder reference independently.
        white, yellow, cyan, green, magenta, red, blue, black = centers
        pattern_ok = (min(white) > 240 and max(black) < 16 and
                      min(yellow[:2]) > yellow[2] and min(cyan[1:]) > cyan[0] and
                      green[1] > max(green[0], green[2]) and min(magenta[0::2]) > magenta[1] and
                      red[0] > max(red[1:]) and blue[2] > max(blue[:2]))
        sw, size_sw, renderer_sw = render(player, fixture, options, env, directory, "software", hardware=False)
        if size_sw != size or renderer_sw != renderer:
            raise ValueError("software comparison used a different output")
        software_centers = bar_centers(sw)
    passed = max(errors) <= 1 and pattern_ok
    report = {"pass": passed, "renderer": renderer, "dimensions": size, "decode": "v4l2request",
              "player_sha256": hashlib.sha256(player.read_bytes()).hexdigest(), "fixture_sha256": digest, "pattern": patterns[digest],
              "analytic_bar_centers": centers, "software_analytic_bar_centers": software_centers,
              "pattern_order_pass": pattern_ok, "absolute_channel_difference_counts": dict(sorted(errors.items())),
              "max_8bit_channel_difference": max(errors), "analytic_rgb_sha256": hashlib.sha256(a).hexdigest(),
              "lut_rgb_sha256": hashlib.sha256(b).hexdigest()}
    (directory/"result.json").write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(report))
    return 0 if passed else 1


if __name__ == "__main__":
    raise SystemExit(main())
