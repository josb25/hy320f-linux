#!/usr/bin/env python3
"""Collect numeric receiver-control evidence by offline ARM emulation only."""
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SPEC = [
    ('port_select', range(3)), ('phy_reset', [0]), ('aec', range(2)),
    ('irq', range(2)), ('tmds_reset', [0]), ('tmds_release', [0]),
    ('idclk_toggle', [0]), ('sync_output', range(2)), ('video_output', range(2)),
    ('icg', range(2)), ('output_channel', range(2)), ('scdc_reset', [0]),
]
WITH_ARG = {'port_select','aec','irq','sync_output','video_output','icg','output_channel'}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('library', type=Path)
    p.add_argument('--out', type=Path, required=True)
    args = p.parse_args()
    spec = importlib.util.spec_from_file_location('rx_trace', ROOT / 'tools/hdmi/trace-rx-init.py')
    native = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(native)
    controls, rejected = [], []
    for name, values in SPEC:
        for value in values:
            try:
                traces = [native.trace(args.library, name, [value] if name in WITH_ARG else [], seed)
                          for seed in [0,255]]
                if any(t['reads'] for t in traces):
                    raise ValueError('standalone reads need separate analysis')
                if traces[0]['operations'] != traces[1]['operations']:
                    raise ValueError('seed-dependent sequence')
                controls.append({'name':name, 'argument':value, 'traces':traces})
                print(f'{name} {value}: {len(traces[0]["operations"])} ops')
            except Exception as error:
                rejected.append({'name':name, 'argument':value, 'error':str(error)})
                print(f'{name} {value}: REJECTED: {error}')
    report = {'offline_only':True, 'applied_to_hardware':False,
              'library_sha256':hashlib.sha256(args.library.read_bytes()).hexdigest(),
              'register_helper_sha256':hashlib.sha256(args.library.with_name('lib_dp_reg.so').read_bytes()).hexdigest(),
              'controls':controls, 'rejected':rejected,
              'limits':['byte-RAM simulation does not model hardware side effects or settle times',
                        'no clocks/reset ownership, source timing or complete state execution']}
    args.out.write_text(json.dumps(report,indent=2)+'\n',encoding='utf-8')


if __name__ == '__main__':
    main()
