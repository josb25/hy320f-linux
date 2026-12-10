# CPU / GPU frequency scaling

## CPU (working, 2026-11-10)

- Clock: `pll-cpu` in `ccu-sun50i-h726.c` (CCU 0x080, rate = 24 MHz * N,
  P = 0). The CPU mux stays on this PLL, as in the stock kernel.
- Rate change, as in the vendor sun50iw15 cpupll + ccu_nkmp code: set
  PLL_CPU_SSC (0x404) bit 31 (step/ramp mode), write N, write N | BIT(26),
  wait for bit 26 to clear, wait for LOCK (bit 28) **while still in step
  mode**, settle 1 ms, then clear SSC bit 31. Leaving step mode before the
  ramp finished hung the SoC on 480 -> 1128 MHz (kernel #66).
- Only 32-bit writes: Python mmap + struct wrote bytes and hung the SoC;
  use `busybox devmem` for live tests.
- OPPs: vendor `cluster-opp-table`, column `opp-microvolt-vf0200` (SID
  0x3006230 bits [23:16] = 0x02 on this unit): 480/720/1128/1200 MHz at
  900 mV, 1272 @ 920, 1392 @ 980, 1512 @ 1040, 1608 @ 1100 mV.
  1512/1608 are `turbo-mode` (`/sys/devices/system/cpu/cpufreq/boost`)
  until a thermal sensor driver exists (vendor THS at 0x7070400, trips
  80/105 C passive, 115 C critical).
- vdd-cpu: AXP1530 (AXP313A) DCDC2, 0.90-1.10 V, settling 1 ms up.
- Test: `tools/dvfs_walk.sh` walks all 56 OPP pairs 3x under load with a
  synced log; 168/168 transitions passed on the fixed driver. Live
  measurement before the driver: 1608 MHz = 1.84x the 1008 MHz rate.

## GPU (fixed 600 MHz)

Vendor OPPs 600/400/300/200 MHz all run at 900 mV (no GPU regulator).
Changing the PLL_GPU post-divider P0 at runtime through Panfrost devfreq
(600/450/300/225 MHz) hung the SoC with the desktop running (kernel #67),
so the table has a single 600 MHz OPP, as Android effectively runs it.
