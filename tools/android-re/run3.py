"""usage: run3.py mode cs [maxcll maxdml] -> emu-<mode>-cs<cs>.txt
HDR init with the real panel, then one programming pass (fresh state)."""
import sys
MODE, CS = sys.argv[1], int(sys.argv[2])
MAXCLL = int(sys.argv[3]) if len(sys.argv) > 3 else 1000
MAXDML = int(sys.argv[4]) if len(sys.argv) > 4 else 1000
sys.argv = [sys.argv[0]]
from emu import *
ST = 0x51428
FN = {"sdr": 0x35674, "hdr10": 0x3683c, "hlg": 0x364f0, "sdr2hdr": 0x35934}[MODE]
call(0x3788c)
call(0x354b4, 0, 0)
w16(ST + 6, MAXCLL); w16(ST + 8, MAXDML)
w8(ST + 1, CS)
log.clear(); calls.clear()
call(FN, 1)
fin = regs_final(log)
with open("emu-%s-cs%d.txt" % (MODE, CS), "w") as o:
    for a in sorted(fin):
        o.write("%08x %08x\n" % (a, fin[a]))
print(MODE, CS, len(log), "writes", len(fin), "regs; unknown", unknown,
      "| mtx", " ".join("%08x" % r32(0x05140210 + 4 * i) for i in range(5)),
      "| 200..20c", " ".join("%08x" % r32(0x05140200 + 4 * i) for i in range(4)))
