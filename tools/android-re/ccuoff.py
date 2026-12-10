import re, struct, sys
d = open("C:/Tech/hy320f-mainline/work/stock/zImage", "rb").read()
BASE = 0xc0008000
u32s = {}
for o in range(0, len(d) - 3, 4):
    v = struct.unpack_from("<I", d, o)[0]
    if 0xc0008000 <= v < 0xc0008000 + len(d):
        u32s.setdefault(v, []).append(o)
names = sys.argv[1:]
for n in names:
    res = []
    for m in re.finditer(re.escape(n.encode()) + b"\0", d):
        if m.start() and d[m.start() - 1] != 0:
            continue
        va = BASE + m.start()
        for io in u32s.get(va, []):              # clk_init_data.name
            for ho in u32s.get(BASE + io, []):   # clk_hw.init
                common = ho - 0x1c
                reg = struct.unpack_from("<H", d, common + 4)[0]
                pre = struct.unpack_from("<4I", d, common - 16)
                res.append("reg 0x%03x  (u32 before common: %s)" % (reg, " ".join("%08x" % x for x in pre)))
    print("%-24s %s" % (n, "; ".join(res) if res else "-"))
