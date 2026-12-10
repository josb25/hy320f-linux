"""dis.py lib.so start end : Thumb disassembly with PLT/symbol names and literals."""
import re, sys
path, a, b = sys.argv[1], int(sys.argv[2], 16), int(sys.argv[3], 16)
sys.argv = [sys.argv[0], path]
g = {"__name__": "xref_head"}
exec(open(__file__.replace("tdis.py", "xref.py")).read().split("text = elf.get_section_by_name")[0], g)
from capstone import Cs, CS_ARCH_ARM, CS_MODE_THUMB
cs = Cs(CS_ARCH_ARM, CS_MODE_THUMB); cs.skipdata = True
o = g["v2o"](a)
for i in cs.disasm(g["data"][o:o + (b - a)], a):
    c = ""
    if i.mnemonic in ("bl", "blx") and i.op_str.startswith("#"):
        t = int(i.op_str[1:], 16); c = g["plt"].get(t) or g["names"].get(t & ~1) or ""
    m = re.match(r"(\w+), \[pc, #(-?0x[0-9a-f]+|\d+)\]", i.op_str)
    if m and i.mnemonic.startswith("ldr"):
        v = g["u32"](((i.address + 4) & ~3) + int(m.group(2), 0))
        if v is not None: c = "=0x%x" % v
    print("%x: %-8s %-34s %s" % (i.address, i.mnemonic, i.op_str, c))
