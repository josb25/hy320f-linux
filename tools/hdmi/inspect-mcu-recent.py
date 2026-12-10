#!/usr/bin/env python3
"""Inspect cached MCU wire records offline; no device or network access."""
import argparse
import hashlib
import json
from pathlib import Path
import struct


def inspect(data):
    if len(data) != 2120:
        raise ValueError('expected fixed 2120-byte recent-record ABI')
    count, overwritten = struct.unpack_from('<II', data)
    if count > 16:
        raise ValueError('invalid cached record count')
    records = []
    for i in range(16):
        raw = data[8 + 132*i:8 + 132*(i+1)]
        if i >= count:
            if any(raw):
                raise ValueError('nonzero unused cached record')
            continue
        sequence, kind, length, reserved = raw[:4]
        if length > 128 or reserved or any(raw[4+length:]):
            raise ValueError('invalid length/reserved/padding')
        payload = raw[4:4+length]
        records.append({'sequence': sequence, 'type': kind, 'length': length,
                        'command_le16': f'0x{int.from_bytes(payload[:2], "little"):04x}' if length >= 2 else None,
                        'payload_sha256': hashlib.sha256(payload).hexdigest()})
    return {'count': count, 'overwritten': overwritten, 'records': records,
            'readback_verified': False,
            'limits': ['Wire type/sequence are retained without assuming reply correlation.',
                       'Command prefixes alone do not establish EDID readback.',
                       'Payload bytes omitted from this report.']}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('record_file', type=Path)
    p.add_argument('--out', type=Path)
    args = p.parse_args()
    try:
        report = inspect(args.record_file.read_bytes())
    except ValueError as error:
        p.error(str(error))
    text = json.dumps(report, indent=2) + '\n'
    if args.out:
        args.out.write_text(text, encoding='utf-8')
    else:
        print(text, end='')


if __name__ == '__main__':
    main()
