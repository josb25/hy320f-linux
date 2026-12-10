#!/usr/bin/env python3
"""Host checks for the fixed HDR reference and standards-based PQ samples."""
import importlib.util
from pathlib import Path
import re
import os
import subprocess
import unittest

ROOT=Path(__file__).resolve().parents[2]


def module(name,file):
    spec=importlib.util.spec_from_file_location(name,ROOT/'tools/hdr'/file)
    m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m)
    return m


class HdrTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.profile=module('hdr_profile','gen-reference.py')
        cls.pq=module('pq_pattern','pq-pattern.py')
        cls.text=cls.profile.generate()
        cls.rows={0x05000000+int(a,16):int(v,16) for a,v in
                  re.findall(r'\{ 0x([0-9a-f]+), 0x([0-9a-f]+), 0 \}',cls.text)}

    def test_generated_profile_current(self):
        self.assertEqual(self.profile.OUTPUT.read_text(encoding='utf-8'),self.text)

    def test_no_new_dma_stats_or_volatile_registers(self):
        sdr=(ROOT/'kernel/drivers/gpu/drm/tiny/h726-svp-sdr.h').read_text(encoding='utf-8')
        owned={0x05000000+int(a,16) for a in re.findall(r'\{ 0x([0-9a-f]+), 0x[0-9a-f]+, 0 \}',sdr)}
        banned=set()
        for filename in ['ma-addr.txt','stat-regs.txt']:
            banned.update(int(line.split()[0],16) for line in (ROOT/'tools/svp'/filename).read_text(encoding='utf-8').splitlines() if line and not line.startswith('#'))
        for path in (ROOT/'docs/logs/2026-11-11-android-svp-regs').glob('*.txt'):
            for line in path.read_text(encoding='utf-8').splitlines():
                if 'volatile' in line and re.match(r'^[0-9a-f]{8} ',line):banned.add(int(line.split()[0],16))
        self.assertTrue(set(self.rows)<=owned)
        self.assertFalse(set(self.rows)&banned)
        self.assertFalse(any(a>>12 in [0x05001,0x05080,0x05600] for a in self.rows))

    def test_vproc_values_match_independent_full_dump(self):
        raw={int(w[0],16):int(w[1],16) for line in
             (ROOT/'docs/logs/2026-11-11-android-hdr-regs/hdr10-vproc.txt').read_text(encoding='utf-8').splitlines()
             if len(w:=line.split())==2}
        selected={a:v for a,v in self.rows.items() if a>>12==0x05140}
        self.assertTrue(selected)
        # Separate runs show small scene/state drift in ancillary curves.
        # Pin it explicitly; neither snapshot is claimed to be one atomic frame.
        expected={0x05140600:(0x0cc00440,0x0cc0043f),
                  0x05140608:(0x021601f5,0x020d01ec),
                  0x05140610:(0x000001f5,0x000001ec),
                  0x05140e08:(0x01be0374,0x01ba0374),
                  0x05140e0c:(0x00000202,0x00000204),
                  0x05140e44:(0x06410642,0x06480642)}
        drift={a:(v,raw[a]) for a,v in selected.items() if v!=raw[a]}
        self.assertEqual(drift,expected)
        self.assertGreater(len(selected)-len(drift),90)

    def test_pq_lut_and_gray_neutral_matrix(self):
        addresses=list(range(0x051402dc,0x05140300,4))+list(range(0x05140800,0x051408e0,4))
        baseline=(ROOT/'kernel/drivers/gpu/drm/tiny/h726-svp-sdr.h').read_text(encoding='utf-8')
        effective={0x05000000+int(a,16):int(v,16) for a,v in
                   re.findall(r'\{ 0x([0-9a-f]+), 0x([0-9a-f]+), 0 \}',baseline)}
        effective.update(self.rows)
        values=[effective[a] for a in addresses]
        self.assertEqual(len(values),65)
        self.assertEqual(values,sorted(values))
        self.assertLessEqual(max(values),0x1ffff)
        matrix=[]
        for a in range(0x05140210,0x05140224,4):
            v=self.rows[a]
            for x in [v&65535,v>>16]:matrix.append(x if x<32768 else x-65536)
        for i in range(3):self.assertEqual(sum(matrix[i*3:i*3+3]),4096)

    def test_pq_roundtrip_and_gray_order(self):
        for n in [0,.001,.1,1,10,100,203,400,1000,4000,10000]:
            self.assertAlmostEqual(self.pq.decode(self.pq.encode(n)),n,delta=max(1e-7,n*1e-8))
        gray,_=self.pq.samples()
        self.assertEqual([v[0] for v in gray],sorted(v[0] for v in gray))
        self.assertTrue(all(v[1:]==(128,128) for v in gray))
        self.assertEqual(gray[-1][0],181)

    def test_build_guard_preserves_existing_bundles(self):
        env=dict(os.environ,SVP='1',HDR_REFERENCE='1',HDMI_MCU='0',HDMI_MCU_TEST='0',
                 SMOKE='0',SCREEN='0',FLIPTEST='0',HDR_HISTOGRAM='0')
        paths=['out/relative',str(ROOT/'out'),str(ROOT/'out/svp'),str(ROOT/'out/svp-next'),
               str(ROOT/'out/hdmi-mcu-test'),str(ROOT/'out/svp/nested'),'/tmp/OneDrive/hdr-output']
        for path in paths:
            result=subprocess.run(['bash',str(ROOT/'kernel/build.sh')],env=dict(env,BUILD_OUT=path),
                                  capture_output=True,text=True,timeout=10)
            self.assertEqual(result.returncode,1,path)
            self.assertIn('HDR_REFERENCE',result.stdout)
            self.assertNotIn('busybox',result.stdout)

    def test_scouting_is_read_only_and_bounded(self):
        collector=module('hdr_collect','collect-stock.py')
        self.assertEqual(len(collector.REQUESTS),274)
        self.assertEqual(collector.REQUESTS[:9],collector.REQUESTS[-9:])
        self.assertEqual(collector.REQUESTS[9:-9],list(range(0x05080000,0x05080400,4)))
        self.assertTrue(all(c.startswith('reg r32 ') and len(c.split())==3 for c in collector.commands()))

    def test_hdr_collector_requires_exact_active_source(self):
        collector=module('hdr_active_collect','collect-stock.py')
        raw=(ROOT/'docs/logs/2026-11-11-android-svp-regs/appdump-hdr10.txt').read_text(encoding='utf-8')
        self.assertTrue(collector.active_hdr10(raw))
        self.assertTrue(collector.active_hdr10('\x1b[37;22m'+raw+'\x1b[0m'))
        self.assertTrue(collector.active_hdr10(raw.replace('\n','\n\r\x1b[37;22m')+'\x1b[0m'))
        for changed in [raw.replace('kHdrScheme_Hdr10','kHdrScheme_Hdr10Plus'),
                        raw.replace('kSrcId_VDec','kSrcId_Dummy'),
                        raw.replace('kAppStm_SignalStable','kAppStm_NoSignal'),
                        raw.replace('kColorSpace_BT2020_NCLYCC','kColorSpace_BT709'),
                        raw+'\n| hdr_scheme : kHdrScheme_Hdr10\n']:
            self.assertFalse(collector.active_hdr10(changed))

    def test_bad_pq_inputs(self):
        for n in [-1,10001,float('inf'),float('nan')]:
            with self.assertRaises(ValueError):self.pq.encode(n)
        for n in [-.1,1.1,float('inf'),float('nan')]:
            with self.assertRaises(ValueError):self.pq.decode(n)


if __name__=='__main__':unittest.main()
