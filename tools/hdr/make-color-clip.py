#!/usr/bin/env python3
"""Encode the existing 1080p PQ color pattern into a 12-frame HEVC test clip."""
import argparse
from array import array
import hashlib
from pathlib import Path
import subprocess
import sys


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pattern", type=Path, help="pq-colors.nv12 from pq-pattern.py")
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    raw = args.pattern.read_bytes()
    if hashlib.sha256(raw).hexdigest() != "740ad73c633fb7e0db949affcb9edaaf94f2ee8e5d2cc6be6388bb49ce8647ec":
        parser.error("expected the project's PQ color bars")
    n = 1920 * 1080
    planes = array("H", (v << 2 for v in raw[:n] + raw[n::2] + raw[n+1::2]))
    if sys.byteorder != "little":
        planes.byteswap()
    planar = planes.tobytes()
    color = ["-color_range", "tv", "-colorspace", "bt2020nc", "-color_trc", "smpte2084",
             "-color_primaries", "bt2020"]
    x265 = ("pools=2:frame-threads=1:log-level=error:lossless=1:hdr10=1:repeat-headers=1:"
            "colorprim=bt2020:transfer=smpte2084:colormatrix=bt2020nc:"
            "master-display=G(13250,34500)B(7500,3000)R(34000,16000)WP(15635,16450)L(10000000,1):"
            "max-cll=1000,400")
    cmd = ["ffmpeg", "-n", "-v", "error", "-f", "rawvideo", "-pixel_format", "yuv420p10le",
           "-video_size", "1920x1080", "-framerate", "24", *color, "-i", "pipe:0",
           "-frames:v", "12", "-c:v", "libx265", "-preset", "ultrafast", "-pix_fmt",
           "yuv420p10le", *color, "-x265-params", x265, "-tag:v", "hvc1", args.output]
    with subprocess.Popen(cmd, stdin=subprocess.PIPE) as encoder:
        for _ in range(12):
            encoder.stdin.write(planar)
        encoder.stdin.close()
        if encoder.wait():
            raise RuntimeError("fixture encode failed")
    decoded = subprocess.check_output(["ffmpeg", "-v", "error", "-i", args.output,
                                       "-frames:v", "1", "-pix_fmt", "yuv420p10le",
                                       "-f", "rawvideo", "-"])
    if decoded != planar:
        raise ValueError("decoded color planes differ from the source")
    print(hashlib.sha256(args.output.read_bytes()).hexdigest())


if __name__ == "__main__":
    main()
