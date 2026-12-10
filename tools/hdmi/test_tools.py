#!/usr/bin/env python3
import importlib.util
from pathlib import Path
import struct
import unittest
import latency_budget
import latency_counter

spec=importlib.util.spec_from_file_location('collector',Path(__file__).with_name('collect-stock.py'))
collector=importlib.util.module_from_spec(spec); spec.loader.exec_module(collector)

class LatencyTests(unittest.TestCase):
    def test_counter_round_trip_and_wrap(self):
        for value in range(0,65536,17):
            self.assertEqual(latency_counter.decode_counter(latency_counter.encode_counter(value)),value)
        self.assertEqual(latency_counter.lag_frames(1,65534),3)
        self.assertIsNone(latency_counter.lag_frames(0,100))

    def test_counter_rejects_bad_sync_and_parity(self):
        code=latency_counter.encode_counter(123); code[0]^=1
        self.assertIsNone(latency_counter.decode_counter(code))
        code=latency_counter.encode_counter(123); code[11]^=1
        self.assertIsNone(latency_counter.decode_counter(code))

    def test_three_and_four_slot_accounting(self):
        r={a:0 for a in latency_budget.REGISTERS}
        r[0x05000440]=0x1300 # mode 3, offset 1 -> 2 frames
        r[0x052c0340]=0x2000 # PP offset 2 -> 1 frame
        r[0x05000040]=1
        report=latency_budget.account(r,60)
        self.assertEqual((report['input_ring_frames'],report['deinterlace_frames'],report['pp_ring_frames']),(2,1,1))
        self.assertEqual(report['buffer_accounting_ms'],67)
        r[0x052fff20]=16
        self.assertEqual(latency_budget.account(r,60)['pp_ring_frames'],0)
        for offset in (1,2,3):
            r[0x05000440]=0x400|(offset<<12)
            self.assertEqual(latency_budget.account(r,60)['input_ring_frames'],4-offset)

    def test_crtc_fraction_and_source_override(self):
        r={a:0 for a in latency_budget.REGISTERS}
        r[0x052ffd70]=1000; r[0x052ffd8c]=500<<20
        r[0x052ffe70]=1000; r[0x052ffe8c]=250<<20
        report=latency_budget.account(r,60,'vdec')
        self.assertEqual(report['input_ring_frames'],1)
        self.assertEqual(report['crtc_accounting_ms'],13)
        with self.assertRaises(ValueError): latency_budget.account({},60)

    def test_hdr_packet_window(self):
        spec = importlib.util.spec_from_file_location('inspect_stock', Path(__file__).with_name('inspect-stock.py'))
        inspector = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(inspector)
        packet = bytearray([0x87, 1, 26, 0, 2, 0])
        packet.extend(struct.pack('<12H', *range(8), 1000, 50, 600, 200))
        packet[3] = (-sum(packet)) & 255
        def sample(packet):
            regs = {'0684037a': 4, '06840001': 32, '068009ab': 4, '068401c0': 0x87}
            regs.update({f'{0x068401c1+i:08x}': b for i, b in enumerate(packet)})
            return regs
        first = sample(packet)
        decode = lambda a, b: inspector.inspect_hdr_packet([a, b])
        report = decode(first, first)
        self.assertEqual(report['transfer'], 'PQ')
        self.assertEqual(report['mastering_min_nits'], 0.005)
        self.assertEqual(report['max_fall_nits'], 200)
        self.assertEqual(report['white_xy_codes'], (6, 7))
        self.assertEqual(decode({}, {})['status'], 'not captured')
        for key, val in [('0684037a', 0), ('06840001', 0), ('068009ab', 0), ('068401c0', 0)]:
            self.assertNotIn('transfer', decode(first, dict(first, **{key:val})))
        short = first.copy()
        short.pop('068401de')
        self.assertNotIn('transfer', decode(short, short))
        packet[4] = 3
        invalid = sample(packet)
        self.assertNotIn('transfer', decode(first, invalid))
        self.assertNotIn('transfer', decode(invalid, invalid))
        packet[3] -= 1
        self.assertEqual(decode(sample(packet), sample(packet))['transfer'], 'HLG')

    def test_collector_only_lists_allowed_reads(self):
        for command in collector.commands():
            self.assertRegex(command,r'^reg r(?:8|32) [0-9a-f]{8}$')
        self.assertNotIn(0x06840008,collector.ADDRESSES) # HDCP control excluded
        self.assertEqual(collector.parse_reply(0x06840028,b'Read reg 0x06840028 = 0x08'),8)
        with self.assertRaises(ValueError): collector.parse_reply(0x06840028,b'unknown command')

if __name__=='__main__': unittest.main()
