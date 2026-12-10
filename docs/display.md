# Display

**Current state (2026-11-10): working.** U-Boot leaves the logo as a linear
a8r8g8b8 1920x1080 buffer at 0x7a53c000 (AFBD CTRL 0x03001901, unpacker
swizzle 0xc6). Mainline `simple-framebuffer` in `/chosen` scans out through it
unchanged. Requirements:

- `bootloader_b` must hold the boot-resource FAT (cloned from `bootloader_a`).
  The factory `bootloader_b` is empty, so U-Boot never sets up the display on
  slot B.
- `/chosen` needs `#address-cells`, `#size-cells` and `ranges`, or simplefb
  gets no memory resource.
- The `fw@79000000` no-map reservation keeps the buffer out of the kernel's RAM.

`SCREEN=1 kernel/build.sh` shows colour bands for 10 s, a summary for 60 s, and
then resets. The rest of this file is the investigation log. The DISPFIX, PROBE,
PROBE2, NOFB and DISP2 build variants it mentions were removed after the fix;
they are in git history before the cleanup commit.

## AFBD register notes (U-Boot disassembly)

The stock fastlogo leaves the AFBD (AFBC decoder, 0x05600000) scanning out
an AFBC-compressed buffer at 0x7a53c000. Linear writes through simplefb then
decode as black (screen and FBTEST runs, docs/first-boot-test.md).

The shipped U-Boot (work/bl31/u-boot.bin, base 0x4a000000, Thumb-2) has a
linear layer path. The layer setup is at 0x4a02e400; the layer struct holds
`[0x08]` format index, `[0x28]` afbc flag, `[0x30]` width, `[0x40]/[0x44]`
crop w/h, and `[0x50]` buffer.

| Register | Writer | AFBC | Linear |
|---|---|---|---|
| AFBD 0x140 CTRL bit31 | 0x4a02e62c | 1 | 0 |
| AFBD 0x140 bits 15:8 | 0x4a02e648 | fmt | 0x19 for idx 0/1 (4 bpp), 0x17 idx 2/3, 0x18 idx 4/5 |
| AFBD 0x140 bits 22:20 | 0x4a02e69c | block split | untouched (0 after init) |
| AFBD 0x140 bits 3:2 | 0x4a02e82c | 2 | 0 |
| AFBD 0x150/154/158 | 0x4a02e69c | size, superblocks | not written |
| AFBD 0x170 STRIDE[15:0] | 0x4a02e78c | - | width × bpp |
| AFBD 0x174 | 0x4a02e7a0 | - | (crop_w × bpp)[12:0], crop_h << 16 |
| AFBD 0x178 SRC | 0x4a02e868 | buffer | buffer + x·bpp + y·stride |
| AFBD 0x140 bit0, 0x144 bit0 | 0x4a02e614, 0x4a02e874 | enable, latch | same |
| 0x0524c01c bit4 / 15:8 / 19:16 | 0x4a02eac8 | 0 / 0x1b / 6 | 0 / swizzle / mode |

The format tables are at 0x4a0680d4 (bpp 4,4,...), 0x4a0680ec (mode 6,6,14,14,11,11)
and 0x4a0680f4 (swizzle 0xc6,0xe4,0x06,0x24,0x06,0x24). Index 0 and 1 differ only
in the swizzle (0xc6 against 0xe4 = identity), so one of them is ARGB8888 and the
other ABGR8888. The DISPFIX test uses 0xe4. If the top band of the pattern shows
blue instead of red, switch to 0xc6.

The linear CTRL value works out to 0x03001901, the same value the H713 sibling
driver (sun50i-h713-afbd) uses for its linear XRGB console.

`DISPFIX=1 kernel/build.sh` does this from /init with busybox `devmem`:
it shows the band pattern for 20 s and the screen console for 90 s, then
resets.

## DISPFIX run 1 (2026-11-10)

Flashed at 00:09:14 (boot_b, vendor_boot_b and init_boot_b from out/dispfix, misc armed).
The screen stayed black the whole time. Android's kernel started again at +147 s.
A self-reset would land at about +128 s (init at ~18 s, then 20 s of bands and
90 s of console), with ~19 s unexplained. A power-cycle at about that time is
also possible. So the linear switch either did not take effect or still
produced black.

Next: `PROBE=1` keeps the stock AFBC logo on screen (no `console=tty0`,
deferred fbcon takeover) and changes AFBD registers in timed phases, so a
video of the screen shows which writes have an effect.

## PROBE run 1 (2026-11-10)

Flashed at 00:15:53. The user saw no logo at any point: black straight after the
fastbootd screen, and no change in any phase. Android's kernel restarted at +74 s,
which matches the probe's own scheduled reset. So the devmem writes completed
without a bus hang. Android's own logo and UI were normal afterwards.

The smoke image (test 2) kept the logo up for about 30 s. Its only differences
are `CONFIG_FB_SIMPLE` (plus fbcon/fonts) and the `/chosen` simple-framebuffer
node. The shipped U-Boot has no simplefb strings, so it cannot react to the node.
Suspect: something on the kernel's simplefb path takes the scanout down.
Next is `PROBE=1 NOFB=1`: the same probe without the simplefb driver.

## PROBE NOFB run 1 (2026-11-10)

This build had `FB_SIMPLE` off but still the `/chosen` node. Flashed at 00:21:00.
Again there was no logo after the fastbootd screen and nothing visible, and the
board self-reset at +73.5 s. Apart from fonts and deferred takeover, the kernel
config now equals the smoke kernel's, so the simplefb driver is ruled out. The
remaining difference to the smoke run is the DTB's `/chosen` framebuffer node,
which U-Boot sees in vendor_boot. `NOFB=1` now removes that node too.

## PROBE NOFB run 2 (smoke-identical DTB, 2026-11-10)

Flashed at 00:24:36. Again no logo after the fastbootd screen, and the board
self-reset on schedule. The user notes that the logo probably never appeared
after the fastbootd screen in any slot-B run, test 2 included. Android's boot
after our kernel's PSCI reset does show the logo.

**Consequence:** every display test so far (screen, FBTEST, DISPFIX, PROBE) ran
with the display pipeline probably not set up by U-Boot. None of them says
anything about the AFBD linear switch. Open question: does U-Boot skip the logo
when rebooting out of fastbootd, or when booting our slot-B images?

## Root cause of the missing logo on slot B (2026-11-10)

The user reports that rebooting from fastbootd into Android (slot A) shows the
logo normally. The 2026-11-06 dump explains the difference:

- `bootloader_a.img` (32 MiB) is a FAT16 boot-resource volume containing
  `BOOTLOGO`, `FASTBO~1` (fastbootlogo.bmp) and `LOGORE~1` (LogoRegData.bin).
- `bootloader_b.img` is all zero bytes.

The shipped U-Boot loads its logo and LogoRegData.bin ("load and display logo
from resource partition") from the boot-resource partition. On slot B there is
nothing to load, so no logo is shown and the display pipeline is probably never
set up. U-Boot's `/soc/fastlogo` code (0x4a02d2ce) only writes the buffer
description into the kernel FDT; it does not draw.

Fix: clone `bootloader_a.img` to `bootloader_b` along with `env_b`, `vbmeta_b` and
`dtbo_b`, then repeat DISPFIX.

## DISPFIX run 2, with bootloader_b cloned from bootloader_a (2026-11-10)

`bootloader_b` was flashed from the verified `bootloader_a.img` dump (sha256
e01004a9…). Then the DISPFIX images were flashed and booted at 00:28:41. Results:

- The Magcubic logo now appears on slot B.
- When /init ran, the logo changed from yellow to light blue and stayed that way.
- No bands and no console appeared.
- The board self-reset at +123.9 s, on schedule.

The resource FAT holds `bootlogo.bmp` (1920x1080, 24 bpp), `fastbootlogo.bmp`,
`LogoRegData.bin`, `gamma.tbl` and fonts. `LogoRegData.bin` is a table of
16-byte records (address, value, mask, size 4). It has **no AFBD (0x0560xxxx)
writes**. It sets the unpacker `0x0524c01c = 0x0806c601` (swizzle 0xc6, mode 6)
and programs 0x051c00xx and 0x0524c0xx.

Our 0xe4 swizzle swaps red and blue, which explains the yellow-to-blue change.
So 0xc6 is the correct swizzle for the logo format, and devmem writes do reach
the pipeline. The AFBD writes and the framebuffer writes made no visible
difference: either the scanout does not read from 0x7a53c000, or simplefb
never wrote there.

Next: `PROBE2=1` reports two facts as swizzle blink counts (whether /dev/fb0
exists, whether AFBD SRC equals 0x7a53c000). Then it writes the bands directly
to 0x7a53c000 via /dev/mem, then to the address in AFBD SRC, then through
/dev/fb0.

## PROBE2 run (2026-11-10)

Flashed at 00:35:14. The logo blinked blue **3 times**, so `/dev/fb0` was absent and
AFBD SRC = 0x7a53c000. No bands appeared in any window, including the direct
/dev/mem write to 0x7a53c000. Self-reset at +86.5 s.

Reading: the scanout buffer is 0x7a53c000, but the kernel treats it as mapped
System RAM. arm64 `ioremap` refuses mapped RAM (simplefb fails, no fb0), and
STRICT_DEVMEM refuses /dev/mem on RAM. That means our `fw@79000000` no-map
reservation was probably not in effect. Android's live DT has only `bl31` and
`linux,cma` under reserved-memory, so U-Boot may rebuild that node. Fix under
test: `DISP2=1` adds `mem=912M` so RAM ends at 0x79000000, leaves AFBD as
U-Boot set it, and blinks N = 1 + fb0 + 2·(fw@79000000 in live DT).

## DISP2 run 1 (mem=912M, 2026-11-10)

Flashed at 00:41:17. The logo stayed, with 3 blue blinks and no bands. Self-reset at
+101.7 s. Here 3 means the `fw@79000000` reservation was present in the live DT
and `/dev/fb0` was absent, so the RAM theory was wrong.

**Actual bug:** `/chosen` had no `#address-cells`, `#size-cells` or `ranges`.
`of_translate_one()` stops at a parent without `ranges` ("no ranges; cannot
translate"). The simplefb platform device therefore had no MEM resource, and
`simplefb_probe()` failed with "No memory resource". dtc had been warning about
the default address cells all along. Fixed in the DTS. DISP2 is rebuilt with
the fix and keeps mem=912M for now.

## DISP2 run 2: screen console works (2026-11-10)

Flashed at 00:46:07 with the `/chosen` ranges fix. The fbcon summary appeared on the
projector. The user transcribed it from a photo, and OCR errors are corrected
here where obvious:

    === HY320F mainline arm64 - screen console ===
    6.18.62 aarch64 up 33.52s n=4
    fb: simple 1920,1080
    afbd ctrl=0x03001901 src=0x7a53c000 unpack=0x0806c601   (as read)
    40000000-47ffffff : System RAM ...
    simple-framebuffer 7a53c000.framebuffer: framebuffer at 0x7a53c000, 0x7e9000 bytes
    simple-framebuffer 7a53c000.framebuffer: format=a8r8g8b8, mode=1920x1080x32, linelength=7680
    simple-framebuffer 7a53c000.framebuffer: fb0: simplefb registered!
    cfg80211: failed to load regulatory.db (harmless)

n=4 means /dev/fb0 exists and the fw@79000000 reservation is present.

**Corrections to earlier conclusions:**
- U-Boot already scans the logo out **linear**: AFBD CTRL reads 0x03001901, the
  same value as the H713 linear console. The "AFBC-compressed buffer" finding
  was wrong, so no AFBD switch is needed. The screen, FBTEST and DISPFIX
  runs were black only because bootloader_b was empty (no display setup on
  slot B). DISPFIX run 2 failed only because simplefb never probed (the
  /chosen ranges bug).
- Swizzle 0xc6 is the stock value, so a8r8g8b8 shows correct colours.

Working recipe: bootloader_b cloned from bootloader_a, plus /chosen with
`#address-cells`, `#size-cells` and `ranges`, plus the simple-framebuffer node,
plus `console=tty0`. `mem=912M` was not the fix and can be dropped.

Band check (user, same run): top to bottom red, green, blue, white, white, grey,
blue. The pattern is red, green, blue, white, 0x00FFFFFF, 0x80FFFFFF, grey,
0x000000FF, so **a8r8g8b8 is correct** and alpha is ignored: the three white
bands blend together, so the user saw two. The blue blinks swapped red/blue on
the bands as expected.

## Display IOMMU attempt (2026-11-10, abandoned: stock bypasses it)

Goal: let the AFBD scan out non-contiguous buffers, so KWin can put a
fullscreen client buffer on screen directly (measured: KWin compositing is
61 % of the Mali-G31 fragment time at 1080p60, Bigscreen itself 50 %).

Hardware facts:

- IOMMU at 0x2010000, vendor `allwinner,iommu-v14-sun50iw15`, SPI 71.
  Registers match the H6/H616 layout of `drivers/iommu/sun50i-iommu.c`
  (version 0x14; reset 0x10 = 0x8003007F, bypass 0x30 = 0x7F at boot).
- Vendor masters: 0 VE, 2 vs-display/vs-osd (AFBD 0x5600000), 3 tvdisp,
  4 tvtop.
- Bus gate CCU 0x7bc bit 0 (`CLK_BUS_IOMMU`). While gated, the IOMMU
  answers reads but silently drops writes. The A523 module clock at 0x7b0
  does not exist on the H726.
- Reset values of DM_AUT_CTRL: 0xb0 = 0x0FFF0000, 0xb4 = 0x05550000.

What happened with `iommus = <&iommu 2>` on the AFBD node:

1. Without the gate: ENABLE/TTB stayed 0, the AFBD got IOVAs (0xFF000000)
   and read them as physical addresses: vertical stripes.
2. With the gate: IOMMU enabled (TTB set, bypass 0x7B), one L1 fault for the
   boot logo address (0x7a827000, expected), then no faults. Screen black,
   also on a plain fbcon VT.
3. A page-table walk from a kernel module (work in scratch, `ptwalk.ko`)
   showed correct DTE/PTE entries (PTE ACI 4 = RD_WR) and the framebuffer
   pixels in the mapped pages.
4. Live changes that did not help: clearing DM_AUT_CTRL 0xb0-0xbc with the
   overwrite bit, TLB flush, prefetch off, translating master 3 as well.

5. Second try with the A523 IOMMU patches ported (BSP PTE READABLE/WRITABLE
   bits, PTE 0x...00e): IOMMU enabled, KWin page flips between IOVAs
   0xFE800000/0xFF000000, PTEs valid and pointing at the real frame content,
   no faults after the boot-logo one. Screen completely white.

Conclusion: the vendor DT gives vs-display and vs-osd `iommus = <&mmu_aw 2 0>`
while every other user (VE, tvdisp, tvtop, audio bridge, ts0) has `<.. N 1>`.
In the BSP driver (`sunxi-iommu-v1.c`, radxa/allwinner-bsp, `of_xlate`) the
second cell is the translate flag: 0 keeps the master in bypass. The BSP names
master 2 "TVD_MBUS"; the stock display scans out physically contiguous buffers
only. So the AFBD stays on CMA, and direct scanout of non-contiguous client
buffers is not possible on this display path. The IOMMU driver stays enabled
for later users (video engine masters 0/1).
