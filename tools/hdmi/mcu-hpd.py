#!/usr/bin/env python3
"""Send ONE HPD command (0x0211) to the HDMI MCU through /dev/h726-hdmi-mcu.

usage: mcu-hpd.py PORT high|low

Needs the h726-hdmi-mcu module loaded with allow_tx=1 allow_control=1.
Frame (stock lib_dp_hdmirx 0x10778): u32 length 4, LE16 0x0211, zero-based
MCU port, state; the rest of the 128-byte payload is zero. No retry.
"""
import fcntl
import struct
import sys

SEND = 0xc0845f01           # _IOWR('_', 1, 132-byte frame)
STATS = 0x80385f02          # _IOR('_', 2, 56-byte stats)

port, state = int(sys.argv[1]), {"high": 1, "low": 0}[sys.argv[2]]
assert 0 <= port <= 2
frame = bytearray(132)
struct.pack_into("<IHBB", frame, 0, 4, 0x0211, port, state)
with open("/dev/h726-hdmi-mcu", "r+b", buffering=0) as f:
    st = bytearray(56)
    fcntl.ioctl(f, STATS, st)
    print("before: rx=%d drop=%d bad=%d exp=%d tx=%d txerr=%d flags=%#x" % struct.unpack_from("<6QI", st))
    fcntl.ioctl(f, SEND, frame)
    fcntl.ioctl(f, STATS, st)
    print("after:  rx=%d drop=%d bad=%d exp=%d tx=%d txerr=%d flags=%#x" % struct.unpack_from("<6QI", st))
