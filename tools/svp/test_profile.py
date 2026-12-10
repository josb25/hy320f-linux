#!/usr/bin/env python3
"""Host checks for the evidence-derived SDR profile and DMA relocations."""
import importlib.util
import re
import unittest

import gen_profile as profile

class ProfileTests(unittest.TestCase):
    def setUp(self):
        self.text = profile.generate()
        self.rows = [(int(a, 16), int(v, 16), int(d))
                     for a, v, d in re.findall(
                         r'\{ 0x([0-9a-f]+), 0x([0-9a-f]+), ([01]) \}', self.text)]

    def test_generated_file_is_current(self):
        self.assertEqual(profile.OUTPUT.read_text(), self.text)

    def test_ranges_and_no_statistics_or_undecoded_windows(self):
        stats = profile.addresses(profile.ROOT / 'tools/svp/stat-regs.txt')
        addresses = [0x05000000 + a for a, _, _ in self.rows]
        self.assertEqual(len(addresses), len(set(addresses)))
        for a in addresses:
            self.assertIn(a >> 12, profile.PAGES)
            self.assertEqual(a % 4, 0)
            self.assertNotIn(a, stats)
            self.assertNotEqual(a >> 12, 0x05001)

    def test_relocations_match_proven_replay(self):
        # Load the actual implementation without opening /dev/mem.
        spec = importlib.util.spec_from_file_location('replay', profile.ROOT / 'tools/svp/replay.py')
        replay = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(replay)
        values = {}
        for page in profile.PAGES:
            for line in (profile.REF / f'{page:05x}.txt').read_text().splitlines():
                w = line.split()
                values[int(w[0], 16)] = int(w[4], 16)
        count = 0
        dma_base = 0x65000000
        for a, value, dma in self.rows:
            if not dma:
                continue
            count += 1
            captured = values.get(0x05000000 + a, 0)
            old_phys = replay.ma_phys(captured)
            expected_offset = old_phys - 0x79000000
            self.assertEqual((value & 0x0fffffff) << 4, expected_offset)
            self.assertEqual(value & 0xf0000000, captured & 0xf0000000)
            relocated = (dma_base >> 4) + (value & 0x0fffffff)
            self.assertGreaterEqual(relocated << 4, dma_base)
            self.assertLess(relocated << 4, dma_base + 0x1000000)
        expected = {a for a in profile.addresses(profile.ROOT / "tools/svp/ma-addr.txt") if a >> 12 in profile.PAGES}
        actual = {0x05000000 + a for a, _, dma in self.rows if dma}
        self.assertEqual(actual, expected)
        self.assertEqual(count, len(expected))

    def test_effective_test5_configuration_is_covered(self):
        volatile = set()
        for page in profile.PAGES:
            for line in (profile.REF / f'{page:05x}.txt').read_text().splitlines():
                if 'volatile' in line:
                    volatile.add(int(line.split()[0], 16))
        stats = profile.addresses(profile.ROOT / 'tools/svp/stat-regs.txt')
        expected = {a for a in profile.addresses(profile.UNDO)
                    if a >> 12 in profile.PAGES and a not in volatile | stats}
        actual = {0x05000000 + a for a, _, _ in self.rows}
        self.assertLessEqual(expected, actual)

if __name__ == '__main__':
    unittest.main()
