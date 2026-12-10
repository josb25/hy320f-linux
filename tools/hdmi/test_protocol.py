#!/usr/bin/env python3
"""Offline packet and generated-EDID checks. No hardware access."""
import struct
import unittest
import protocol

class ProtocolTests(unittest.TestCase):
    def test_hpd_matches_stock_ioctl_layout(self):
        for port in range(3):
            for high in (False,True):
                frame=protocol.hpd_frame(port,high)
                self.assertEqual(len(frame),132)
                self.assertEqual(frame[:8],struct.pack('<IHBB',4,0x211,port,high))
                self.assertEqual(frame[8:],bytes(124))
        self.assertEqual((protocol.MCU_COMM_SEND_FRAME >> 16) & 0x3fff,132)

    def test_rejects_unverified_port_and_bad_state(self):
        for port in (-1,3,True,'1'):
            with self.assertRaises(ValueError): protocol.hpd_frame(port,False)
        with self.assertRaises(ValueError): protocol.hpd_frame(0,2)

    def test_edid_header_checksum_and_extension(self):
        data=protocol.edid_1080p()
        self.assertEqual(len(data),256)
        self.assertEqual(sum(data[:128]) & 255,0)
        self.assertEqual(sum(data[128:]) & 255,0)
        self.assertEqual(data[126],1)
        protocol.validate_edid(data)

    def test_preferred_timing_independently_decoded(self):
        d=protocol.edid_1080p()[54:72]
        clock=struct.unpack_from('<H',d)[0]*10000
        ha=d[2]+((d[4]>>4)<<8); hb=d[3]+((d[4]&15)<<8)
        va=d[5]+((d[7]>>4)<<8); vb=d[6]+((d[7]&15)<<8)
        self.assertEqual((clock,ha,hb,va,vb),(148500000,1920,280,1080,45))
        self.assertEqual(clock/((ha+hb)*(va+vb)),60)
        self.assertEqual((d[8],d[9],d[10]>>4,d[10]&15),(88,44,4,5))
        self.assertEqual(d[17],0x1e)

    def test_cta_advertises_only_implemented_development_policy(self):
        c=protocol.edid_1080p()[128:]
        self.assertEqual(c[3] & 0x70,0)  # no audio or YCbCr claims
        offset=4; blocks=[]
        while offset<c[2]:
            tag=c[offset]>>5; size=c[offset]&31
            blocks.append((tag,c[offset+1:offset+1+size])); offset+=1+size
        self.assertEqual(blocks,[(2,bytes([16,31,32,33,34,1])),(3,bytes([3,12,0,0,0,0,30])),(7,bytes([0,0x4a]))])
        self.assertEqual(protocol.edid_1080p()[18:21],bytes([1,3,0x80])) # HDMI EDID 1.3

    def test_deep_variant(self):
        d=protocol.edid_1080p(True)
        protocol.validate_edid(d)
        self.assertEqual(d[128+4+7:128+4+15],bytes([0x67,3,12,0,0,0,0x30,45]))

    def test_edid_chunks_match_stock_hal_and_reassemble(self):
        data=protocol.edid_1080p()
        for port in range(3):
            frames=protocol.edid_update_frames(data,port)
            self.assertEqual(len(frames),4)
            for i,frame in enumerate(frames):
                self.assertEqual(len(frame),132)
                self.assertEqual(frame[:7],struct.pack('<IHB',67,0x111,(port<<2)|i))
                self.assertEqual(frame[71:],bytes(61))
            self.assertEqual(b''.join(f[7:71] for f in frames),data)
            self.assertEqual(protocol.edid_request_frame(port),
                             struct.pack('<IHB',3,0x315,port)+bytes(125))
        with self.assertRaises(ValueError): protocol.edid_update_frames(data,3)
        with self.assertRaises(ValueError): protocol.edid_request_frame(True)
        with self.assertRaises(ValueError): protocol.edid_update_frames(data[:128],0)

    def test_corruption_is_detected(self):
        data=bytearray(protocol.edid_1080p()); data[55]^=1
        with self.assertRaises(ValueError): protocol.validate_edid(data)

if __name__=='__main__': unittest.main()
