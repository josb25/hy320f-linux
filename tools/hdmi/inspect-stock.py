#!/usr/bin/env python3
"""Inspect saved H726 receiver snapshots; no device access or register writes.

RGB pixel-clock conversion is allowed only with matching stock app metadata.
The passive kernel observer still rejects deep colour and does not use this
offline conversion as evidence of a supported mainline display format.
"""
import argparse
import json
from pathlib import Path
import re
import struct

LINK = 0x06840000
PHY_STATUS = 0x068009ab

def app_fields(text):
    text=re.sub(r'\x1b\[[0-?]*[ -/]*[@-~]', '', text)
    def field(name):
        values=re.findall(r'^\|?\s*'+re.escape(name)+r'\s*:\s*([^\r\n]+)',text,re.M)
        return values[0].strip() if len(values)==1 else None
    def number(name):
        value=field(name)
        return int(value) if value is not None and value.isdigit() else None
    return {'source':field('source  id'), 'state':field('stm status'),
            'format':field('color formate'), 'color_space':field('color space'),
            'hdr':field('hdr_scheme'), 'frame_rate_millihz':number('frame rate'),
            'full_range':number('hdmi.b_full_range'),
            'geometry':{key:number('hdmi.timing.'+name) for key,name in
                        [('htotal','h_total'),('vtotal','v_total'),('width','h_active'),
                         ('height','v_active'),('hde_start','hde_start'),('vde_start','vde_start')]}}

def inspect_sample(raw,app):
    regs={int(k,16):int(v,16) if isinstance(v,str) else v for k,v in raw.items()}
    def byte(offset):
        value=regs[LINK+offset]
        if not isinstance(value,int) or not 0<=value<=255: raise ValueError('not a byte')
        return value
    def be16(offset): return (byte(offset)<<8)|byte(offset+1)
    phy=regs[PHY_STATUS]
    mask=byte(0x37a)&15
    locked=bool(byte(1)&32) and bool(phy&4)
    result={'present_mask':mask,'ports_present':[i for i in range(3) if mask&(1<<i)],
            'link_lock':bool(byte(1)&32),'phy_lock':bool(phy&4),
            'timing_valid':False,'timing':None}
    # Geometry/clock registers are garbage or stale when unlocked. Never turn
    # the last app metadata or the free-running counter into a valid mode.
    if not mask or not locked: return result
    counter=sum(byte(0xca+i)<<(8*i) for i in range(4))
    exponent=byte(0xc9)&31
    if not counter or exponent>24: raise ValueError('invalid measurement counter')
    tmds=((200<<exponent)*1000000)//counter
    geometry={'htotal':be16(0x28),'width':be16(0x2a),
              'vtotal':be16(0x34),'height':be16(0x36),
              'hsync':be16(0x30),'vsync':be16(0x3c),
              'hde_start':be16(0x2c)-be16(0x2e),
              'vde_start':be16(0x3e)+be16(0x3c)}
    geometry.update(hback=geometry['hde_start']-geometry['hsync'],
                    hfront=geometry['htotal']-geometry['hde_start']-geometry['width'],
                    vback=geometry['vde_start']-geometry['vsync'],
                    vfront=geometry['vtotal']-geometry['vde_start']-geometry['height'])
    if min(geometry.values())<0 or not geometry['width'] or not geometry['height']:
        raise ValueError('invalid locked geometry')
    code=byte(0x111)>>4
    bits={5:10,6:12,7:16}.get(code,8)
    expected_rgb={8:'kColorFmt_RGB_888',10:'kColorFmt_RGB_101010',
                  12:'kColorFmt_RGB_121212',16:'kColorFmt_RGB_161616'}[bits]
    pixel_hz=(tmds*8)//bits if app.get('format')==expected_rgb else None
    timing={'geometry':geometry,'interlaced':bool(byte(0xa1)&1),
            'deep_color_code':code,'bits_per_component_inferred':bits,
            'tmds_hz':tmds,'rgb_pixel_hz':pixel_hz,
            'rgb_refresh_hz':pixel_hz/(geometry['htotal']*geometry['vtotal']) if pixel_hz else None,
            'matches_stock_geometry':all(app['geometry'].get(k)==geometry[k] for k in app['geometry'])}
    result.update(timing_valid=True,timing=timing)
    return result

def inspect_hdr_packet(samples):
    """Only report a repeated, checksummed type-1 snapshot on locked port 2."""
    selector = LINK + 0x1c0
    frames = []
    for sample in samples:
        regs = {int(k, 16): int(v, 16) if isinstance(v, str) else v for k, v in sample.items()}
        if selector not in regs:
            return {"status": "not captured"}
        if (regs[LINK + 0x37a] & 15) != 4 or not (regs[LINK + 1] & 32 and regs[PHY_STATUS] & 4):
            return {"status": "no unambiguous port-2 lock"}
        if regs[selector] != 0x87:
            return {"status": "packet selector differs"}
        if any(selector + i not in regs for i in range(1, 31)):
            return {"status": "incomplete window"}
        frames.append(bytes(regs[selector + i] for i in range(1, 31)))
    if len(frames) != 2 or frames[0] != frames[1]:
        return {"status": "need two matching snapshots"}
    packet = frames[0]
    if packet[:3] != bytes([0x87, 1, 26]) or sum(packet) & 255:
        return {"status": "invalid DRM InfoFrame header or checksum"}
    eotf, descriptor = packet[4:6]
    if eotf not in (2, 3) or descriptor != 0:
        return {"status": "unsupported EOTF or descriptor"}
    coords = struct.unpack_from("<8H", packet, 6)
    max_master, min_master, max_cll, max_fall = struct.unpack_from("<4H", packet, 22)
    return {"status": "matching snapshots", "hardware_coherent": False,
            "transfer": "PQ" if eotf == 2 else "HLG", "static_metadata_type": 1,
            "primary_xy_codes": [coords[i:i+2] for i in (0, 2, 4)],
            "white_xy_codes": coords[6:8], "chromaticity_units": 0.00002,
            "mastering_max_nits": max_master, "mastering_min_nits": min_master / 10000,
            "max_cll_nits": max_cll, "max_fall_nits": max_fall}


def inspect(directory):
    record=json.loads((directory/'receiver.json').read_text(encoding='utf-8'))
    app=app_fields((directory/'app-dump.txt').read_text(encoding='utf-8'))
    samples=[inspect_sample(sample,app) for sample in record['samples']]
    return {'captured_utc':record['captured_utc'],'state':record['state'],
            'stock_build':record['stock_build'],'stock_app':app,'samples':samples,
            'hdr_drm_infoframe':inspect_hdr_packet(record['samples']),
            'limits':['Saved-file analysis only; no HDMI initialization or capture implementation',
                      'TMDS is not pixel clock for deep colour; RGB conversion requires matching app metadata',
                      'No physical panel-rate or latency measurement',
                      'Kernel observer still rejects deep colour; 12-bit RGB is not mainline scanout support']}

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('directory',type=Path)
    p.add_argument('--out',type=Path)
    args=p.parse_args()
    text=json.dumps(inspect(args.directory),indent=2)+'\n'
    if args.out: args.out.write_text(text,encoding='utf-8')
    else: print(text,end='')

if __name__=='__main__':main()
