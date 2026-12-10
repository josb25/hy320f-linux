#!/usr/bin/env python3
"""Validate the observed four-chunk MCU EDID reply offline; never sends data."""
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location('recent', Path(__file__).with_name('inspect-mcu-recent.py'))
recent = importlib.util.module_from_spec(spec)
spec.loader.exec_module(recent)


def cta_hdr(extension):
    """Decode the CTA HDR Static Metadata block after EDID checksum validation."""
    if extension[0] != 2 or extension[1] < 3:
        return {"status": "unsupported extension"}
    end = extension[2]
    if end == 0:
        if any(extension[4:127]):
            return {"status": "ambiguous CTA collection offset"}
        return {"status": "absent"}
    if not 4 <= end <= 127:
        raise ValueError("invalid CTA data block collection offset")

    result = {"status": "absent"}
    pos = 4
    while pos < end:
        header = extension[pos]
        size = header & 31
        pos += 1
        if pos + size > end:
            raise ValueError("CTA data block exceeds collection")
        data = extension[pos:pos + size]
        pos += size
        if header >> 5 != 7:
            continue
        if not data:
            raise ValueError("missing CTA extended tag")
        if data[0] != 6:
            continue
        if len(data) < 3 or result["status"] == "present":
            raise ValueError("short or duplicate HDR Static Metadata block")
        eotf = data[1]
        # Preserve optional CTA code values. Missing and zero both carry
        # no usable calibration, but are different on the wire.
        result = {"status": "present", "eotf_mask": eotf,
                  "traditional_sdr": bool(eotf & 1), "traditional_hdr": bool(eotf & 2),
                  "pq": bool(eotf & 4), "hlg": bool(eotf & 8),
                  "static_metadata_type_1": bool(data[2] & 1),
                  "desired_content_luminance_codes": {
                      name: data[i] if i < len(data) else None
                      for i, name in enumerate(("max", "max_frame_average", "min"), 3)}}
    return result


def assemble(data):
    wire = recent.inspect(data)
    if wire['count'] != 4 or wire['overwritten']:
        raise ValueError('need exactly four complete, non-overwritten wire records')
    chunks = {}
    for i, record in enumerate(wire['records']):
        raw = data[8+132*i:8+132*(i+1)]
        payload = raw[4:4+record['length']]
        # libvideo CHdmiEdidCec::cecmsgprocess at 0xc490 forwards byte 2
        # as HDMI message type, byte 3 as length, and data from byte 4.
        # thal_hdmi_receive at 0xca10 recognizes message type 2 as EDID.
        if record['type'] != 1 or len(payload) != 72 or payload[:4] != b'\xff\xf8\x02\x41':
            raise ValueError('unexpected observed EDID reply envelope')
        if payload[69] != 0 or payload[71] != 0xfe:
            raise ValueError('unexpected observed packet trailer')
        selector = payload[4]
        if selector not in range(4) or selector in chunks:
            raise ValueError('missing/duplicate/invalid EDID chunk selector')
        chunks[selector] = payload[5:69]
    if set(chunks) != set(range(4)):
        raise ValueError('incomplete EDID chunks')
    edid = b''.join(chunks[i] for i in range(4))
    if edid[:8] != bytes.fromhex('00 ff ff ff ff ff ff 00') or edid[126] != 1:
        raise ValueError('invalid EDID header or extension count')
    if any(sum(edid[i:i+128]) & 255 for i in (0, 128)):
        raise ValueError('invalid EDID block checksum')
    report = {'edid_data_valid': True, 'bytes': 256,
              'sha256': hashlib.sha256(edid).hexdigest(),
              'block_checksums_valid': [True, True], 'extension_count': 1,
              'cta_hdr_static_metadata': cta_hdr(edid[128:]),
              'selectors': sorted(chunks), 'wire_types': [r['type'] for r in wire['records']],
              'wire_sequences': [r['sequence'] for r in wire['records']],
              'packet_trailer_checksum_verified': False,
              'physical_port_mapping_verified': False,
              'limits': ['Byte 70 of the envelope trailer is retained but its algorithm is unresolved.',
                         'Selectors identify chunks; they do not establish the physical HDMI port.',
                         'No EDID publication, HPD change, receiver setup or video DMA occurs.']}
    return edid, report


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('record_file', type=Path)
    p.add_argument('--out', type=Path)
    p.add_argument('--private-edid', type=Path)
    args = p.parse_args()
    try:
        edid, report = assemble(args.record_file.read_bytes())
        if args.private_edid:
            target = args.private_edid.resolve()
            if target.is_relative_to(ROOT) or 'onedrive' in [v.lower() for v in target.parts]:
                raise ValueError('keep raw EDID in private storage outside Git/OneDrive')
            with target.open('xb') as f:
                f.write(edid)
    except (ValueError, FileExistsError) as error:
        p.error(str(error))
    text = json.dumps(report, indent=2) + '\n'
    if args.out:
        args.out.write_text(text, encoding='utf-8')
    else:
        print(text, end='')


if __name__ == '__main__':
    main()
