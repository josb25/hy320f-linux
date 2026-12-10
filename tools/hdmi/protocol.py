#!/usr/bin/env python3
"""Offline H726 HDMI preparation: conservative EDID and offline MCU frames.

Creates files only. Does not access hardware, send ioctls, or publish EDID.
"""
import argparse
import json
import struct
from pathlib import Path

MCU_COMM_SEND_FRAME = 0xC0845F01

def hpd_frame(port, high):
    """132-byte stock ioctl payload; port is physical index 0..2.

    lib_dp_hdmirx.so 0x10778: length=4, command=LE16(0x0211),
    MCU port=HDMIRx enum minus one, then one byte HPD state.
    """
    validate_port(port)
    if not isinstance(high, bool):
        raise ValueError('high must be a boolean')
    return mcu_frame(struct.pack('<HBB', 0x0211, port, int(high)))

def validate_port(port):
    if not isinstance(port, int) or isinstance(port, bool) or port not in range(3):
        raise ValueError('port must be 0, 1 or 2; outgoing port mapping is not exercised')

def mcu_frame(payload):
    """Length-prefixed 128-byte buffer, matching the stock HDMI send callback."""
    if not isinstance(payload, bytes) or not 1<=len(payload)<=128:
        raise ValueError('payload must be 1..128 bytes')
    return struct.pack('<I',len(payload))+payload.ljust(128,b'\0')

def edid_update_frames(data,port):
    """Offline libhalhdmi UpdateEDID layout, vaddr 0x27c4.

    Four 132-byte callback frames: length=67, LE16 command 0x0111,
    chunk selector=(port<<2)|chunk, then 64 EDID bytes. No sends/ACKs.
    Only the conservative development EDID policy is accepted here.
    """
    validate_port(port)
    validate_edid(data)
    return [mcu_frame(struct.pack('<HB',0x0111,(port<<2)|i)+data[64*i:64*(i+1)])
            for i in range(4)]

def edid_request_frame(port):
    """Offline RequestEDID layout at 0x2dc8: length=3, command 0x0315."""
    validate_port(port)
    return mcu_frame(struct.pack('<HB',0x0315,port))

def checksum(block):
    if len(block) != 128:
        raise ValueError('EDID blocks are 128 bytes')
    block[127] = (-sum(block[:127])) & 255

def descriptor(tag, text):
    raw = text.encode('ascii')
    if len(raw) > 12:
        raise ValueError('descriptor text too long')
    return bytes([0, 0, 0, tag, 0]) + (raw + b'\n').ljust(13, b' ')

def timing_1080p60():
    # CTA VIC 16: 148.5 MHz, 2200 x 1125 total, positive H/V sync.
    ha,hb,va,vb,hfp,hsw,vfp,vsw = 1920,280,1080,45,88,44,4,5
    return struct.pack('<H', 14850) + bytes([
        ha & 255, hb & 255, ((ha >> 8) << 4) | (hb >> 8),
        va & 255, vb & 255, ((va >> 8) << 4) | (vb >> 8),
        hfp & 255, hsw & 255, (vfp << 4) | vsw, 0,
        0,0,0,0,0,0x1e,
    ])

VICS = bytes([16, 31, 32, 33, 34, 1])   # 1080p 60, 50, 24, 25, 30; VGA
VSDB = bytes([0x67, 0x03, 0x0c, 0x00, 0, 0, 0, 30])      # HDMI, 8 bpc only, 150 MHz TMDS
VSDB_DEEP = bytes([0x67, 0x03, 0x0c, 0x00, 0, 0, 0x30, 45])   # DC 36/30 bit, 225 MHz
VCDB = bytes([0xe2, 0x00, 0x4a])   # selectable RGB range (QS); always underscanned
ADB = bytes([0x23, 0x09, 0x04, 0x01])   # LPCM 2 ch, 48 kHz, 16 bit (stock HAL capture format)
SADB = bytes([0x83, 0x01, 0x00, 0x00])  # speakers FL/FR


def edid_1080p(deep=False, audio=False):
    """256-byte RGB 8-bpc SDR sink EDID for the native 1920x1080 panel.

    Modes: preferred DTD 1080p60, then CTA VICs 16 (native), 31, 32, 33, 34
    = 1080p at 60/59.94, 50, 24/23.976, 25, 30/29.97 (each VIC covers both
    the integer and the 1000/1001 rate), plus the mandatory 640x480p60.
    All were measured on the panel (docs/hdmi-input.md). Range limits
    23-61 Hz, 26-68 kHz, 150 MHz.

    8 bpc like the panel; deep=True adds DC 30/36 bit RGB at 225 MHz TMDS
    (stock advertises deep colour, and the PC then sends 12 bit). No audio (Debian does not
    play HDMI audio yet), YCbCr, 4K, HDR, VRR or ALLM. QS is set: sources may send full or limited RGB
    and signal it in the AVI InfoFrame, which rxreplay.py capwin reads.

    audio=True adds basic audio + LPCM 2.0 at 48 kHz / 16 bit only (no AC3
    or E-AC3, so sources decode Dolby themselves); for HDMI-in audio tests
    (docs/hdmi-audio.md) until capture plays on the speaker.
    """
    b = bytearray(128)
    b[:8] = bytes.fromhex('00 ff ff ff ff ff ff 00')
    manufacturer = (8 << 10) | (25 << 5) | 6  # HYF, development identifier
    b[8:10] = struct.pack('>H', manufacturer)
    b[10:12] = struct.pack('<H', 0x320f)
    b[16:25] = bytes([0, 36, 1, 3, 0x80, 0, 0, 120, 0x0e])  # RGB colour display
    xy = [655,338,307,614,154,61,320,337]  # sRGB/BT.709 D65, 10-bit xy
    b[25] = sum((xy[i] & 3) << (6 - 2*i) for i in range(4))
    b[26] = sum((xy[i+4] & 3) << (6 - 2*i) for i in range(4))
    b[27:35] = bytes(v >> 2 for v in xy)
    b[35] = 0x20  # HDMI-mandatory 640x480p60 fallback
    b[38:54] = bytes([1,1]) * 8
    b[54:72] = timing_1080p60()
    b[72:90] = descriptor(0xfc, 'HY320F')
    b[90:108] = bytes([0,0,0,0xfd,0,23,61,26,68,15,0,0x0a]) + bytes([32])*6
    b[108:126] = descriptor(0xfe, 'SDR 1080p')
    b[126] = 1
    checksum(b)
    c = bytearray(128)
    blocks = cta_blocks(deep, audio)
    c[:4] = bytes([2, 3, 4 + len(blocks), 0xc1 if audio else 0x81])   # underscan, basic audio; 1 native DTD
    c[4:4+len(blocks)] = blocks
    checksum(c)
    result = bytes(b+c)
    validate_edid(result)
    return result

def cta_blocks(deep, audio):
    blocks = bytes([0x40 | len(VICS)]) + VICS + (VSDB_DEEP if deep else VSDB) + VCDB
    return blocks + ADB + SADB if audio else blocks

def validate_edid(data):
    if len(data) != 256 or data[:8] != bytes.fromhex('00 ff ff ff ff ff ff 00'):
        raise ValueError('invalid EDID size/header')
    if data[126] != 1 or any(sum(data[i:i+128]) & 255 for i in (0,128)):
        raise ValueError('invalid extension count/checksum')
    deep = bool(data[128 + 4 + 1 + len(VICS) + 6])
    audio = bool(data[131] & 0x40)
    blocks = cta_blocks(deep, audio)
    if data[128:132] != bytes([2, 3, 4 + len(blocks), 0xc1 if audio else 0x81]):
        raise ValueError('unexpected CTA header')
    if data[132:132+len(blocks)] != blocks:
        raise ValueError('unexpected CTA data blocks')

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--edid', type=Path)
    parser.add_argument('--deep', action='store_true', help='advertise 30/36-bit deep colour')
    parser.add_argument('--audio', action='store_true', help='advertise LPCM 2.0 audio')
    parser.add_argument('--hpd-port', type=int, choices=range(3))
    parser.add_argument('--hpd-state', choices=['low','high'], default='low')
    parser.add_argument('--hpd-output', type=Path)
    args = parser.parse_args()
    if args.edid:
        args.edid.write_bytes(edid_1080p(args.deep, args.audio))
        print(f'wrote {args.edid}: EDID written to file; not published')
    if args.hpd_port is not None:
        if not args.hpd_output:
            parser.error('--hpd-port requires --hpd-output')
        frame = hpd_frame(args.hpd_port, args.hpd_state == 'high')
        args.hpd_output.write_bytes(frame)
        print(json.dumps({'ioctl':hex(MCU_COMM_SEND_FRAME), 'bytes':len(frame),
                          'command':'0x0211', 'port':args.hpd_port,
                          'state':args.hpd_state, 'sent':False}))
    if not args.edid and args.hpd_port is None:
        parser.error('choose an offline output')

if __name__ == '__main__':
    main()
