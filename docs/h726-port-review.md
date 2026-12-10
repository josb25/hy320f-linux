# Review of the HY300 Ultra H726 mainline port against HY320F evidence

Reviewed 2026-11-09 against
[hoangphi01/h726-customOS@1f92a59](https://github.com/hoangphi01/h726-customOS/tree/1f92a599e84c0acfda50f30098c9989cfd78fb22).
That port reached an interactive mainline 6.16.7 busybox shell (32-bit) on an
H726 HY300 Ultra on 2026-11-07, booting through the stock U-Boot. It is the
closest prior art. Three findings matter before reusing its drivers on the
HY320F:

| # | Issue in that port | Evidence | Consequence | Our fix |
|---|---|---|---|---|
| 1 | Main CCU mapped at `0x02002000` | Allwinner `plat-sun50iw15p1/cpu_autogen.h`: `SUNXI_CCMU_BASE 0x02001000`; this unit's live DT `ccu@2002000` has `reg = <0x02001000 0x2000>`; every gate/reset offset in the port (0x90c, 0x84c, 0x838 …) matches `clock_autogen.h` relative to 0x02001000 | Every clock/reset access is 0x1000 too high. It is harmless today only because UART uses a fixed clock and eMMC was not yet deployed | Base `0x02001000` |
| 2 | `pll-cpu` modelled at CCU offset 0x000; PLL_DDR/PERI not critical | Offset 0x000 is the CPU PLL (`cpupll` regs in the live DT start at 0x02001000) | After fixing #1, unused-clock cleanup could gate the CPU, DDR or peripheral PLL | CPU/DDR PLLs and MBUS are not modelled; PERI0/1 are `CLK_IS_CRITICAL`; `clk_ignore_unused` is set |
| 3 | eMMC node uses `allwinner,sun50i-h6-emmc` | Vendor `sunxi_mmc.c`: controller version ≥ 0x50300 writes IDMA descriptor and buffer addresses `>> 2`; the H726 reports `SUNXI SDMMC Controller Version:0x50530`. Mainline `h6-emmc` uses the A64 eMMC cfg (`idma_des_shift = 0`) | IDMA would fetch descriptors and DMA data at 4× the intended address: memory corruption or bus faults on the first eMMC read | `allwinner,sun50i-a100-emmc` (13-bit, shift 2) |

Other observations:

* The H726 main CCU shares 129 of 240 A523 clock/reset register offsets
  (bus, UART, I2C, SPI, MMC, USB, DMA, GPU, VE). Display, video-out, CSI/ISP, NPU and
  fan-out registers differ. The mainline A523 driver must not be bound as-is.
  Our driver reuses A523 definitions only for registers verified in the H726 map.
* The pin controller sets `POW_MOD_SEL` at PIO + 0x380 (`cpu_sun50iw15.h`),
  which is the mainline `SUNXI_PINCTRL_ELEVEN_BANKS` position used by A523. The
  port's pinctrl driver uses the old 0x24-stride layout. Not needed yet:
  U-Boot leaves UART0 and eMMC pins muxed.
* The tina-v821 BSP's `pinctrl-sun50iw15.c` table does **not** list `uart0` on
  PH0/PH1, while this unit's live DT does. That BSP table is not the shipped
  pin table.
* Their memreserve list was copied from a 720p unit's `/sys/firmware/fdt`. The
  HY320F has a 1080p panel and a newer U-Boot (2025-11-10 vs 2025-07-23), so the
  splash/secure regions are not assumed to match.
