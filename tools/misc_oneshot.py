#!/usr/bin/env python3
"""Show or patch the AOSP bootloader_control in an HY320F `misc` dump.

The struct lives at misc offset 2048 (magic "BCAB", CRC32 over the first 28
bytes). This tool only reads and writes *files*; it never touches a device.

  misc_oneshot.py show  misc.img
  misc_oneshot.py arm-b misc.img out.img   # slot b: prio 15, tries 1, not successful
                                           # slot a: prio 14 (tries/successful kept)

After an armed boot U-Boot decrements slot b tries 1 -> 0, so the next power
cycle falls back to slot a (stock Android). Stock state on this unit
(2026-11-06 dump): a = prio 15 tries 1 successful, b = prio 15 tries 7 not successful.
"""
import struct
import sys
import zlib

OFF = 2048


def decode(b):
    magic, = struct.unpack_from('<I', b, 4)
    if magic != 0x42414342:
        raise SystemExit(f"bad magic {magic:#x}")
    crc, = struct.unpack_from('<I', b, 28)
    if crc != zlib.crc32(b[:28]):
        raise SystemExit("bad CRC")
    slots = []
    for i in range(b[9] & 7):
        v, = struct.unpack_from('<H', b, 12 + 2 * i)
        slots.append(dict(prio=v & 15, tries=(v >> 4) & 7, ok=(v >> 7) & 1,
                          verity=(v >> 8) & 1, raw=v))
    return slots


def encode_slot(raw, prio=None, tries=None, ok=None):
    if prio is not None:
        raw = (raw & ~0xf) | prio
    if tries is not None:
        raw = (raw & ~(7 << 4)) | (tries << 4)
    if ok is not None:
        raw = (raw & ~(1 << 7)) | (ok << 7)
    return raw


def show(b):
    for name, s in zip('ab', decode(b)):
        print(f"slot {name}: priority {s['prio']} tries {s['tries']} "
              f"successful {s['ok']} verity_corrupted {s['verity']}")


def main():
    if len(sys.argv) < 3:
        raise SystemExit(__doc__)
    cmd, src = sys.argv[1], sys.argv[2]
    data = bytearray(open(src, 'rb').read())
    bc = data[OFF:OFF + 32]
    show(bc)
    if cmd == 'show':
        return
    if cmd != 'arm-b' or len(sys.argv) != 4:
        raise SystemExit(__doc__)
    a, b = decode(bc)
    if not a['ok']:
        raise SystemExit("slot a is not marked successful: refusing (no safe fallback)")
    struct.pack_into('<H', bc, 12, encode_slot(a['raw'], prio=14))
    struct.pack_into('<H', bc, 14, encode_slot(b['raw'], prio=15, tries=1, ok=0))
    struct.pack_into('<I', bc, 28, zlib.crc32(bytes(bc[:28])))
    data[OFF:OFF + 32] = bc
    print("-> armed:")
    show(bc)
    print("bytes @2048:", bc.hex(' '))
    open(sys.argv[3], 'wb').write(data)


if __name__ == '__main__':
    main()
