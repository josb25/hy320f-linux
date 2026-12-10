# Keystone: the KSC warp grid (2026-11-20)

How four corners become the coordinate grid the H726's keystone block
(KSC, `0x05900000`) resamples through. Reimplemented from the behaviour of
Android's `libksc.so` in [`tools/ksc/ksc-lut.c`](../tools/ksc/ksc-lut.c)
and checked against the native library under emulation. No vendor code is
in the tree; the library and the kernel module stay in `work/` (untracked).
Plan and UI side: [hdmi-keystone-ui.md](hdmi-keystone-ui.md).

## Call chain on Android

`libdisplayconfig.so` `TvDisplayConfig::keystoneSetCoordinates(float zoomH,
float zoomV, KscPoint p[4])` → `libksc.so`:

1. `libksc_init`: opens `/dev/ksc`, maps the 1 MiB LUT buffer.
2. `libksc_get_para` (ioctl `0x41546b01`, `_IOW('k', 1, 0x154)`): the
   driver's state, 0x154 bytes. The source window (w, h) is at `+0x38`,
   the panel window at `+0x48`.
3. Fills the 0x108-byte para struct and calls `libksc_set_para`, which
   computes the matrix and the LUT and sends the state back with SET
   (`0x41546b00`). `0x401c6b02` turns the block on.

Para struct, as far as needed:

| Offset | Field |
|---|---|
| `+0x00`, `+0x03` | 1 (enable, apply) |
| `+0x08`..`+0x24` | corners as int32 pairs, TL, TR, BL, BR, panel pixels (the library narrows them to int16) |
| `+0x28`/`+0x2c` | source w, h (from the driver state) |
| `+0x30`/`+0x34` | panel w, h |
| `+0x38`/`+0x3c` | zoom H, V as float percent (100 = none) |
| `+0x40`/`+0x44` | rotate |
| `+0x4a`/`+0x4b` | h/v flip |
| `+0xd4` | 0 |

In the SET state the corners change `0x18`..`0x24` and `0xc4`/`0xc8`
(probably the valid area); zoom changes `0x84`, `0x88` and `0xb4`..`0xd0`.

## The math

**Matrix.** A homography from panel pixel to source pixel that takes
corner i to source corner i: (0, 0), (w-1, 0), (0, h-1), (w-1, h-1).
`coords_warping` evaluates `(m0 x + m1 y + m2, m3 x + m4 y + m5) / (m6 x +
m7 y + m8)`; when the divisor is at most `DBL_MIN` the point becomes 0.
The vendor solve is not exact (identity comes out scaled by √3, errors up
to about 0.01 px); ours is a plain 8×8 Gauss-Jordan.

**Region and stride.** The grid covers only the corners' bounding box:
x0, y0 rounded down to 8, x1, y1 the next multiple of 8 above the largest
coordinate. Columns = (x1 - x0) / 8 + 1, rows = (y1 - y0) / 8 + 1, and the
row stride in memory is columns rounded up to 16 entries. Full panel:
region (0, 0, 1920, 1080), 241 × 136 points, stride 256 (0x22000 bytes).
Corners (100,50) (1800,30) (40,1000) (1880,1050): region (40, 24, 1888,
1056), stride 240.

**Entries.** One 32-bit word per point at
`((y - y0) / 8) * stride + (x - x0) / 8`:
`clamp16((int)(sx * 16) + 0x200) << 16 | clamp16((int)(sy * 16) + 0x200)`,
the source position in 1/16 pixels plus a bias of 32 px, computed in
double and narrowed to float first. Row padding is 0. (The library adds
two per-context byte offsets, `ctx+0x1c`/`+0x1d`; they were 0 in every
case.)

**After the grid**, on the next 4 KiB page: a constant 0xc0-byte filter
table, and `ksc_init_lut` writes further words at that page + `0x1000`..
`0x107c`. Not reimplemented yet.

**Zoom** shrinks the corners before the rest (zoom 90 on the full panel:
region (96, 48, 1824, 1032), stride 224). Not reimplemented yet; the UI
needs only corners.

## Check

```
wsl -d hy320f-mainline -- python3 tools/ksc/check-ksc-native.py work/android-vendor/lib/libksc.so --cases 40
```

`tools/ksc/ksc-native.py` runs `libksc.so` under Unicorn with `/dev/ksc`
stubbed (GET returns a 1920×1080 state, SET is recorded, the LUT is plain
memory); the checker hooks `ksc_cal_lut` for region and stride, builds
`ksc-grid` with `cc` and compares. Random corners move each panel corner
inwards by up to a quarter of the panel.

Result (identity + 40 random sets, seed 726): region and stride equal in
every case; 915 308 grid points, 93.38 % bit-exact, the rest off by 1/16 px
(the vendor solve's rounding), never more. Seed 1, 150 sets: 3 502 865
points, 96.20 % exact, worst 1/16 px.

## Registers, and the first warp on hardware (2026-11-20, kernel #120)

Under mainline the stock bootloader leaves the KSC running in mode 0
(`0x00` bits 8-9) with two YUV 4:2:2 frame banks (`0x54`/`0x58` and
`0x64`/`0x68`, Y then C, 1920 × 1080 each, at `0x7AD26000` and `0x7B11C000`,
the DT's `ksc_mem_phy_addr_str`) and the warp off. Mode 0 is also what
Android uses for keystone; modes 1 and 2 take DMA-BUF input.

[`tools/ksc/ksc-ko-regs.py`](../tools/ksc/ksc-ko-regs.py) runs the module's
`ksc_reg_update_all` under Unicorn on a register file and the driver
context: the 0x154-byte SET state, then the driver's fields (`+0x160`,
`+0x168` frame banks, `+0x170` Y size, `+0x17c` LUT physical address). A
context like the one `ksc_online_enable(…, 1920, 1080, 8 bit)` builds
(`0x38`..`0x4c` sizes, `0x50`/`0x58` = 12, `0x54` = 6, `0x60` = 8,
`0xa8`/`0xac`, `0xc0`/`0xc2` = 1919/1079) reproduces every live register
except `0xdc` (the vendor code always sets `0x00ff0000` there).

With libksc's SET state for given corners on top, the warp needs:

| Register | Value |
|---|---|
| `0x04` bit 28 | warp on (state `+0x00`) |
| `0x34` [11:0] | grid row stride in entries (state `+0xb4`) |
| `0x48`, `0x4c` | grid region x, y: `max << 16 \| min` |
| `0x84` | LUT physical address |
| `0x94`, `0x9c` | LUT + state `+0xcc` (filter table), + `+0xd0` (the page after it) |
| `0xc0`, `0xcc` | `0x08020000`, `0x01ff0200` (from the pq fields) |
| `0x10` bit 8 | commit; the hardware clears it |

The IRQ handler only counts and acknowledges, so no per-frame work is
needed. Test (scratch `work/ksc/ksc-try.py`, LUT at `0x7BC00000`, a zero,
unchanging 1 MiB inside the no-map `fw@79000000`): corners at the panel
corners left the picture unchanged; (200, 0) (1719, 0) (0, 1079)
(1919, 1079) gave the expected trapezoid, top narrower, live on the desktop.
Writing the saved registers back and committing restored the plain path.

## Applying it: `hy320f-keystone` (2026-11-20)

[`tools/ksc/hy320f-keystone.c`](../tools/ksc/hy320f-keystone.c) programs the
block itself through `/dev/mem`, no kernel driver:

- The LUT image (`ksc_lut_build` in `ksc-lut.c`): the grid, the filters on
  the next 4 KiB page, a zero page. Two 1 MiB buffers at `0x7BC00000` and
  `0x7BD00000`; each update goes into the one `0x84` doesn't point at,
  then the registers above and the commit. It waits for the previous
  commit first (bit 8 clear, at most 100 ms).
- Full-panel corners turn the warp off and write the registers back as
  the bootloader leaves them: the picture is passed through unresampled.
- **Filters**: our own, not the vendor's: a Lanczos-2 kernel stretched by
  1 / cutoff, 16 phases × 4 taps summing to 128, three tables with cutoffs
  from the corners' shrink (longest edge, mean, shortest edge relative to
  the source, clamped to 0.5..1). The vendor computes its tables from the
  shrink too (`ksc_init_filter_lut`); ours are a little softer for strong
  shrinks (up to 26/128 per tap). Sharp on the device.
- `set` (the launcher, as `tv`) only stores the corners; the root service
  `hy320f-keystone.service` (`hy320f-keystone watch`) applies them at boot
  and on every change of the file (inotify), after checking them again.
  An apply takes about 10 ms.
- `plan FILE X0 .. Y3` writes the image and prints the register writes;
  [`check-ksc-apply.py`](../tools/ksc/check-ksc-apply.py) compares them
  with libksc → `ksc_reg_update_all`. Seed 726, 11 sets: every register
  equal (stride, region, LUT, filter and tail addresses, pq values).

On hardware: trapezoid and an off-centre quad (grid region from x 96,
stride 240) both from the second buffer, sharp; Settings → Projector →
Keystone follows the corners live while they move.

## Still open

- Zoom and rotation, if ever needed.
- The KSC's frame banks are 4:2:2: colour is halved horizontally even
  with the warp off (the bootloader's choice, `0x54` = 6).
