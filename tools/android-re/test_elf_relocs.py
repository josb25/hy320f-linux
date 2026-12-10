import importlib.util
from pathlib import Path
import unittest

spec=importlib.util.spec_from_file_location('relocs',Path(__file__).with_name('elf-relocs.py'))
relocs=importlib.util.module_from_spec(spec);spec.loader.exec_module(relocs)


def sleb(n):
    data=[]
    while True:
        b=n&127;n>>=7
        done=n==0 and not b&64 or n==-1 and b&64
        data.append(b if done else b|128)
        if done:return bytes(data)


def packed(*values):return b'APS2'+b''.join(sleb(n) for n in values)


class RelocsTests(unittest.TestCase):
    def test_all_grouping_variants(self):
        expected=[(4,0x102),(8,0x102),(12,0x102)]
        for values in [(3,0,3,3,4,0x102),(3,0,3,1,0x102,4,4,4),
                       (3,0,3,2,4,0x102,0x102,0x102),
                       (3,0,3,0,4,0x102,4,0x102,4,0x102)]:
            self.assertEqual(relocs.decode_aps2(packed(*values)),expected)

    def test_multiple_groups_signed_delta(self):
        self.assertEqual(relocs.decode_aps2(packed(3,0,2,3,16,23,1,0,-28,0x202)),
                         [(16,23),(32,23),(4,0x202)])

    def test_bad_inputs(self):
        for value in [b'',b'APS2',b'APS2\x80',b'APS2'+b'\x80'*6,
                      packed(-1,0),packed(1,0,0,0),packed(1,0,2,3,4,23),
                      packed(1,0,1,4),packed(1,0,1,3,1,23),
                      packed(2,0,2,3,0,23),packed(0,0,1),packed(1,0,1,3,-4,23)]:
            with self.assertRaises(ValueError):relocs.decode_aps2(value)


if __name__=='__main__':unittest.main()
