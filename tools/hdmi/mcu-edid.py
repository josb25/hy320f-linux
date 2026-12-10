#!/usr/bin/env python3
"""Read or write an EDID slot of the HDMI MCU through /dev/h726-hdmi-mcu.

  mcu-edid.py read SLOT [OUT]     0x0315 request, prints SHA-256 (+ saves)
  mcu-edid.py write 0 FILE        FILE to slot 0 then slot 1, then reads back

Stock libhalhdmi: RequestEDID (0x2dc8) sends 0x0315 + one byte; UpdateEDID
(0x27c4) sends 0x0111, selector (arg << 2) | chunk, 64 bytes. tvserver
passes an _tagEDID_Version as that arg (/Reserve0/HDMI_EDID_14.bin = 0,
HDMI_EDID_20.bin = 1). Measured 2026-11-15: the served EDID (returned for
every 0x0315 request) changes about 0.5 s after a slot 1 write that follows
a slot 0 write; slot 1 or slot 2 writes on their own, or in another order,
change nothing. write therefore sends slot 0 then slot 1 (like stock's 1.4
and 2.0 pair) and polls the readback. The MCU fills in the HDMI VSDB physical address (1.0.0.0) and
fixes the checksum, so the readback check ignores those bytes.

The reply is four type-1 records: ff f8 02 41, selector, 64 bytes, trailer.
write accepts only a generated protocol.edid_1080p() variant or a file whose
SHA-256 is the saved stock EDID (for restoring). Needs the module loaded
with allow_tx=1 allow_control=1 for write; read needs allow_tx=1.
"""
import fcntl
import hashlib
import os
import struct
import sys
import time

SEND, RECENT = 0xc0845f01, 0x88485f03
STOCK = "e979dd072a81025e1e7320509898fae1241a3dc0b529b5e70a77d920b2a741a0"
DEV = "/dev/h726-hdmi-mcu"


def send(f, payload):
    frame = struct.pack("<I", len(payload)) + payload.ljust(128, b"\0")
    fcntl.ioctl(f, SEND, bytearray(frame))


def recent(f):
    buf = bytearray(8 + 16 * 132)
    fcntl.ioctl(f, RECENT, buf)
    count, _ = struct.unpack_from("<II", buf)
    recs = []
    for i in range(min(count, 16)):
        seq, typ, ln = buf[8 + i * 132], buf[9 + i * 132], buf[10 + i * 132]
        recs.append((seq, typ, bytes(buf[12 + i * 132:12 + i * 132 + ln])))
    return count, recs


def read(f, slot):
    before, _ = recent(f)
    send(f, struct.pack("<HB", 0x0315, slot))
    t0 = time.time()
    while time.time() - t0 < 3:
        count, recs = recent(f)
        new = recs[-(count - before):] if count - before <= 16 else recs
        chunks = {r[2][4]: r[2][5:69] for r in new
                  if r[1] == 1 and r[2][:4] == b"\xff\xf8\x02\x41" and len(r[2]) >= 69}
        if all(i in chunks for i in range(4)):
            edid = b"".join(chunks[i] for i in range(4))
            ok = edid[:8] == bytes.fromhex("00ffffffffffff00") and not any(
                sum(edid[i:i + 128]) & 255 for i in (0, 128))
            return edid, ok
        time.sleep(0.1)
    return None, False


def main():
    cmd, slot = sys.argv[1], int(sys.argv[2])
    assert 0 <= slot <= 2
    with open(DEV, "r+b", buffering=0) as f:
        if cmd == "write":
            data = open(sys.argv[3], "rb").read()
            sha = hashlib.sha256(data).hexdigest()
            sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
            try:
                import protocol
                ours = tuple(protocol.edid_1080p(d, a) for d in (False, True) for a in (False, True))
            except ImportError:
                ours = ()
            if data not in ours and sha != STOCK:
                sys.exit("refusing: not the generated EDID or the stock EDID (%s)" % sha)
            for s in (0, 1):
                for i in range(4):
                    send(f, struct.pack("<HB", 0x0111, s << 2 | i) + data[64 * i:64 * i + 64])
                    time.sleep(0.05)
            time.sleep(0.3)
        for _ in range(20 if cmd == "write" else 1):
            edid, ok = read(f, slot)
            if cmd != "write" or (edid and not differs(edid, data)):
                break
            time.sleep(0.5)
        if edid is None:
            sys.exit("slot %d: no complete EDID reply" % slot)
        sha = hashlib.sha256(edid).hexdigest()
        tag = " (stock)" if sha == STOCK else ""
        print("slot %d: %s valid=%s%s" % (slot, sha, ok, tag))
        if cmd == "read" and len(sys.argv) > 3:
            open(sys.argv[3], "wb").write(edid)
        if cmd == "write":
            diff = differs(edid, data)
            if diff:
                sys.exit("readback differs at %s" % diff[:16])
            i = vsdb(data)
            print("readback matches (physical address %d.%d.%d.%d set by the MCU)"
                  % (edid[i + 3] >> 4, edid[i + 3] & 15, edid[i + 4] >> 4, edid[i + 4] & 15))


def vsdb(data):
    return data.find(bytes([3, 0x0c, 0]), 128)           # HDMI VSDB OUI


def differs(edid, data):
    """Byte offsets that differ, ignoring the VSDB physical address that the
    MCU fills in and the extension checksum."""
    i = vsdb(data)
    skip = {255} | ({i + 3, i + 4} if i > 0 else set())
    return [k for k in range(256) if k not in skip and edid[k] != data[k]]


if __name__ == "__main__":
    main()
