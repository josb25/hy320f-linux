#!/usr/bin/env python3
"""Talk to the dp telnet debug shell of stock Android's tvserver (TCP 1234).

Android has no network on the HY320F; forward it first:
    adb forward tcp:1234 tcp:1234
usage: dptelnet.py "cmd1" "cmd2" ...   (prints the raw replies)
"""
import socket
import sys
import time

HOST, PORT = "127.0.0.1", 1234


def recv_all(s, wait=0.8):
    s.settimeout(wait)
    out = b""
    while True:
        try:
            d = s.recv(65536)
        except socket.timeout:
            break
        if not d:
            break
        out += d
    return out


def session(cmds, wait=0.8):
    s = socket.create_connection((HOST, PORT), timeout=5)
    out = [("<connect>", recv_all(s, 1.5))]
    for c in cmds:
        s.sendall(c.encode() + b"\r\n")
        out.append((c, recv_all(s, wait)))
    s.close()
    return out


def dump(start, end, out, batch=32, bits=32):
    """Read registers [start, end) with `reg r32|r8 <hex without 0x>`
    (a 0x prefix is mis-parsed by the shell); writes 'addr value' lines.
    bits=8 reads bytes, as stock does for the HDMI receiver."""
    import re
    rx = re.compile(rb"0x([0-9a-f]+)\s*=\s*0x([0-9a-f]+)", re.I)
    s = socket.create_connection((HOST, PORT), timeout=5)
    recv_all(s, 1.5)
    s.sendall(b"\r\n")
    recv_all(s, 0.5)
    got = {}
    step = bits // 8
    addrs = list(range(start, end, step))
    for i in range(0, len(addrs), batch):
        chunk = addrs[i:i + batch]
        s.sendall(b"".join(b"reg r%d %08x\r\n" % (bits, a) for a in chunk))
        buf, t0 = b"", time.time()
        s.settimeout(0.5)
        while len(rx.findall(buf)) < len(chunk) and time.time() - t0 < 20:
            try:
                d = s.recv(65536)
            except socket.timeout:
                continue
            if not d:
                break
            buf += d
        for a, v in rx.findall(buf):
            got[int(a, 16)] = int(v, 16)
    s.close()
    with open(out, "w") as o:
        for a in addrs:
            o.write("%08x %s\n" % (a, ("%0*x" % (step * 2, got[a])) if a in got else "-" * (step * 2)))
    return got


if __name__ == "__main__":
    if sys.argv[1:2] == ["dump"]:
        g = dump(int(sys.argv[2], 16), int(sys.argv[3], 16), sys.argv[4])
        print("%d registers -> %s" % (len(g), sys.argv[4]))
        sys.exit()
    for c, r in session(sys.argv[1:]):
        print("=== %s\n%s" % (c, r.decode(errors="replace")))
