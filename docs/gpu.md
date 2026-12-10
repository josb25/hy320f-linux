# GPU: Mali-G31 MP1 via Panfrost

**State (2026-11-10): GPU answers (GPU_ID 0x70930000) when clocked from
PLL_GPU; Panfrost bring-up with that clock pending.**

## Bring-up findings (devmem over SSH in Debian, each hang = power cycle)

1. First Panfrost load hung the boot: udev auto-loaded it (modalias) before
   the gpuup guard ran. Now blacklisted; gpuup loads it by name.
2. PCK-600 GPU domain is on (PWSR 8), r-ppu clock on. Reading GPU_ID with
   GPU_CORE_CLK = periph0-400M (src 3), reset released and CM_GPU_CFG bit 0
   set still hangs. Clearing the H616-style PRCM GPU gate (0x07010254 bit 0,
   set after boot: 0x11) does not help, and setting it again later does not
   matter.
3. The vendor kbase glue (`mali_kbase.ko`, 32-bit, not stripped) touches no
   registers itself: runtime-PM (domain) then six clocks, the first being
   the GPU PLL. With PLL_GPU enabled (0x030: 0x40204A00 -> 0xF8204A00, N 75,
   P0 3, 600 MHz, locked) and GPU_CORE_CLK = 0x80000000 (src 0), GPU_ID
   reads 0x70930000, L2_FEATURES 0x070F0206, SHADER_PRESENT 0x1.
4. Kernel: PLL_GPU modelled (nkmp, P0 [22:20]); GPU mux fixed to it
   (no reparenting, rate goes to the PLL); CM_GPU_CFG bit 0 kept on; one
   600 MHz OPP. Also fixed: periph0/1 2x and 800M divider fields were
   swapped (2x is P0 [22:20] on the H726).

## Hardware (read from Android over adb, no root needed)

- `/sys/class/misc/mali0/device/gpuinfo`: **Mali-G31 1 cores r0p0 0x7093**
  (Bifrost; kbase log "arch 7.0.9"). SurfaceFlinger: OpenGL ES 3.2, DDK
  r20p0. The vendor DT says `arm,mali-midgard`, but that is only the kbase
  binding name.
- `gpu@0x01800000`, IRQs job 117, mmu 118, gpu 76 (level high).
- Vendor OPPs: 600 / 400 / 300 / 200 MHz, all at 900 mV, no regulator
  ("Regulators probed: 0"). Kbase runs it at 600 MHz.
- Power: `power-domains = <&pd 0>`, where `pd` is
  `pck-600@7060000/power-controller` (`allwinner,sun50iw15-pck-600`, reg
  0x2000, domains `pd_gpu@0` and `pd_ve@1`), clocked/reset by vendor
  r_ccu index 0x10 / 7.

## Registers

- Main CCU (`0x02001000`, Allwinner `clock_autogen.h`): `GPU_CORE_CLK_REG`
  0x670 (gate 31, source [26:24]: pll-gpu, periph0 800M/600M/400M/300M/200M;
  [3:0] is a cycle mask, not a divider), `GPU_BGR_REG` 0x67c (gate 0,
  reset 16), GPU AHB / MBUS "sw cfg" gates 0x5c0 / 0x5e0 bit 0,
  `PLL_GPU_CTRL_REG` 0x030 (not used: the DT picks a periph0 output).
- R-CCU: the vendor DT clock users come in exactly the A523 R-CCU register
  order (r-pwm, r-uart, r-twi, r-ppu, r-irrx, gpadc, ths, rtc), so the DT
  now uses the mainline `allwinner,sun55i-a523-r-ccu` driver; the PCK-600
  clock is `CLK_BUS_R_PPU0` (0x1ac bit 0, reset bit 16), the IR receiver
  `CLK_BUS_R_IR_RX` / `CLK_R_IR_RX`.

## Software

- Kernel: GPU clock/gates/reset added to `ccu-sun50i-h726.c`; H726 entry
  (domains GPU, VE; A523 delay values) for the mainline
  `sun55i-pck600` driver via
  [kernel/patches/linux-h726-pck600.patch](../kernel/patches/linux-h726-pck600.patch);
  DT node `allwinner,sun50i-h726-mali`, `arm,mali-bifrost` with an OPP table.
- `DRM_PANFROST=m`: not loaded at boot. `hy320f-gpu.service` (installed by
  the initramfs) runs [tools/gpuup](../tools/gpuup) before tty1: it writes
  `trying` to `/var/lib/hy320f/gpu.state`, syncs, loads `panfrost`. If that
  boot hangs, the next boot sees `trying` and skips the GPU. Log:
  `/var/log/hy320f-gpu.log`. Retry: `rm /var/lib/hy320f/gpu.state`.
- Mesa pairs a display-only KMS driver with a render-only GPU ("kmsro") by
  DRM driver name. The AFBD KMS driver therefore registers as `sun4i-drm`,
  a name Mesa already maps to kmsro, so Debian's stock Mesa can use
  Panfrost on our display. Scanout buffers come from CMA (raised to
  160 MiB).
- TV session: KWin composites with OpenGL when `/dev/dri/renderD128`
  exists, otherwise QPainter (`KWIN_COMPOSE=Q`).

## Next

- AFBC: the display block is an AFBC decoder (AFBD); scanning out
  compressed GPU buffers would save memory bandwidth.
- devfreq/thermal: vendor thermal zone `gpu_thermal_zone`.
