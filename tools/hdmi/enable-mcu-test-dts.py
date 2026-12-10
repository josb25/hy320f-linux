#!/usr/bin/env python3
"""Patch only the build copy for an explicitly requested MCU query test."""
from pathlib import Path
import re
import sys

p=Path(sys.argv[1])
s=p.read_text()
match=re.search(r'(hdmi_mcu:\s*hdmi-mcu@3003000\s*\{)(.*?)(\};)',s,re.S)
if not match or 'status = "disabled";' not in match[2]:
    raise SystemExit('expected disabled MCU node not found')
if 'allwinner,firmware-initialized' in match[2] or 'allwinner,exclusive-channel' in match[2]:
    raise SystemExit('handoff markers already present')
body=match[2].replace('status = "disabled";',
    'allwinner,firmware-initialized;\n\t\t\tallwinner,exclusive-channel;\n\t\t\tstatus = "okay";')
s=s[:match.start()]+match[1]+body+match[3]+s[match.end():]
p.write_text(s)
