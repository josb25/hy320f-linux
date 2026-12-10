# cedar-ve (third-party)

Allwinner BSP `cedar_ve` driver (GPL-2.0-or-later, Allwinner Technology),
ported to Linux 6.18 by the orangepi-4a-mainline project
(https://github.com/ut-slayer/orangepi-4a-mainline, patches 0085, 0104,
0110, 0128, 0129, 0131, fetched 2026-11-10) for the A523/T527 VE3. Used
unchanged here for the H726 (same VE generation, docs/ve.md). It exposes
/dev/cedar_dev for Allwinner libcedarc; it is not a V4L2 codec driver.
