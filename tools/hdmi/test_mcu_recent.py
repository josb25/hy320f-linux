import importlib.util
from pathlib import Path
import struct
import unittest

spec = importlib.util.spec_from_file_location('recent', Path(__file__).with_name('inspect-mcu-recent.py'))
recent = importlib.util.module_from_spec(spec)
spec.loader.exec_module(recent)


class RecentTests(unittest.TestCase):
    def test_empty_and_all_types(self):
        self.assertEqual(recent.inspect(bytes(2120))['count'], 0)
        for kind in range(256):
            for length in (0, 1, 2, 67, 128):
                data = struct.pack('<II4B', 1, 0, 255, kind, length, 0)
                data += bytes([0xa5])*length + bytes(128-length) + bytes(132*15)
                result = recent.inspect(data)['records'][0]
                self.assertEqual((result['sequence'],result['type'],result['length']), (255,kind,length))
                self.assertNotIn('payload', result)

    def test_malformed(self):
        for size in (0, 2119, 2121):
            with self.assertRaises(ValueError): recent.inspect(bytes(size))
        for offset, value in ((0,17), (10,129), (11,1), (12,1), (140,1)):
            data=bytearray(2120); data[0]=1; data[offset]=value
            with self.assertRaises(ValueError): recent.inspect(data)


if __name__ == '__main__':
    unittest.main()
