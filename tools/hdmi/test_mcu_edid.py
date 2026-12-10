import importlib.util
from pathlib import Path
import struct
import unittest
import protocol

spec = importlib.util.spec_from_file_location('mcu_edid', Path(__file__).with_name('inspect-mcu-edid.py'))
mcu_edid = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mcu_edid)


def fixture(order=(0, 1, 2, 3)):
    edid = protocol.edid_1080p()
    out = struct.pack('<II', 4, 0)
    for i in order:
        payload = b'\xff\xf8\x02\x41' + bytes([i]) + edid[64*i:64*(i+1)] + b'\x00\x45\xfe'
        out += bytes([i, 1, 72, 0]) + payload + bytes(56)
    return out + bytes(12*132)


class EdidTests(unittest.TestCase):
    def test_reorders_chunks_and_does_not_claim_trailer_or_port(self):
        for order in ((0, 1, 2, 3), (3, 1, 0, 2)):
            edid, report = mcu_edid.assemble(fixture(order))
            self.assertEqual(edid, protocol.edid_1080p())
            self.assertTrue(report['edid_data_valid'])
            self.assertFalse(report['packet_trailer_checksum_verified'])
            self.assertFalse(report['physical_port_mapping_verified'])

    def test_advertised_hdr(self):
        def parse(blocks):
            extension = bytearray(128)
            extension[:3] = bytes([2, 3, 4 + len(blocks)])
            extension[4:4+len(blocks)] = blocks
            return mcu_edid.cta_hdr(extension)
        hdr = parse(bytes.fromhex('42 10 01 e3 06 0f 01'))
        self.assertTrue(hdr['pq'] and hdr['hlg'] and hdr['static_metadata_type_1'])
        self.assertTrue(all(v is None for v in hdr['desired_content_luminance_codes'].values()))
        hdr = parse(bytes.fromhex('e6 06 04 00 40 00 20'))
        self.assertEqual(hdr['desired_content_luminance_codes'],
                         {'max': 64, 'max_frame_average': 0, 'min': 32})
        self.assertFalse(hdr['hlg'] or hdr['static_metadata_type_1'])
        self.assertEqual(parse(bytes.fromhex('e2 00 ff'))['status'], 'absent')
        for blocks in ('e3 06 04', 'e2 06 04', 'e0', 'e3 06 04 01 e3 06 08 01'):
            with self.subTest(blocks=blocks), self.assertRaises(ValueError):
                parse(bytes.fromhex(blocks))
        self.assertEqual(mcu_edid.cta_hdr(bytes(128))['status'], 'unsupported extension')

    def test_invalid_envelopes_and_data(self):
        for offset, value in ((0,3), (4,1), (9,0), (10,71), (12,0),
                              (14,3), (15,64), (16,4), (17,1), (81,1), (83,0)):
            data = bytearray(fixture()); data[offset] = value
            with self.assertRaises(ValueError): mcu_edid.assemble(data)
        with self.assertRaises(ValueError): mcu_edid.assemble(fixture((0,1,2,2)))


if __name__ == '__main__':
    unittest.main()
