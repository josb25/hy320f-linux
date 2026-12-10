// SPDX-License-Identifier: GPL-2.0
/*
 * Allwinner H726 (sun50iw15p1) main CCU - minimal bring-up subset.
 *
 * Register base and every offset/field used here were checked against
 * Allwinner's own sun50iw15p1 register header (brandy u-boot-2018,
 * plat-sun50iw15p1/clock_autogen.h: CCMU base 0x02001000). The H726 main
 * CCU shares this core layout with the A523 (sun55iw3), so the clock
 * definitions below are taken from the mainline ccu-sun55i-a523.c driver
 * (Copyright (C) 2023-2024 Arm Ltd., based on the D1 driver by Samuel
 * Holland), restricted to registers present in the H726 map.
 *
 * Deliberately NOT modelled (bootloader-owned, must not be touched):
 *   - CCU offset 0x000: CPU PLL (separate "cpupll" block in the vendor DT;
 *     the cluster PLL at 0x080 is modelled for cpufreq, see pll_cpu_clk)
 *   - PLL_DDR (0x010) and MBUS (0x540)
 *   - display / video / NPU / GPU PLLs and the H726-specific media blocks
 *     (PLL_GPU and the GPU clock are modelled; see below)
 * The probe writes only the VE mux and PLL_AUDIO's enable bits (see
 * sun50i_h726_ccu_probe). PLL_PERIPH0/1 are
 * marked critical so the clock core never gates them.
 */

#include <linux/clk-provider.h>
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/module.h>
#include <linux/platform_device.h>

#include <dt-bindings/clock/sun50i-h726-ccu.h>
#include <dt-bindings/reset/sun50i-h726-ccu.h>

#include "../clk.h"

#include "ccu_common.h"
#include "ccu_reset.h"

#include "ccu_div.h"
#include "ccu_gate.h"
#include "ccu_mp.h"
#include "ccu_mult.h"
#include "ccu_nm.h"

static const struct clk_parent_data osc24M[] = {
	{ .fw_name = "hosc" }
};

/* PLL_PERI0_CTRL_REG 0x020: EN31 LDO30 LOCK_EN29 LOCK28 GATE27 P0[22:20] P1[18:16] N[15:8] P2[4:2] DIV2[1] */
static struct ccu_nm pll_periph0_4x_clk = {
	.enable		= BIT(27),
	.lock		= BIT(28),
	.n		= _SUNXI_CCU_MULT_MIN(8, 8, 11),
	.m		= _SUNXI_CCU_DIV(1, 1),
	.common		= {
		.reg		= 0x020,
		.hw.init	= CLK_HW_INIT_PARENTS_DATA("pll-periph0-4x", osc24M,
							   &ccu_nm_ops,
							   CLK_SET_RATE_GATE |
							   CLK_IS_CRITICAL),
	},
};
static const struct clk_hw *pll_periph0_4x_hws[] = {
	&pll_periph0_4x_clk.common.hw
};
/* H726: 2x is P0 [22:20], 800M is P1 [18:16] (swapped vs the A523; on
 * hardware P0 = 1 -> 1200 MHz, P1 = 2 -> 800 MHz). */
static SUNXI_CCU_M_HWS(pll_periph0_2x_clk, "pll-periph0-2x",
		       pll_periph0_4x_hws, 0x020, 20, 3, 0);
static const struct clk_hw *pll_periph0_2x_hws[] = {
	&pll_periph0_2x_clk.common.hw
};
static SUNXI_CCU_M_HWS(pll_periph0_800M_clk, "pll-periph0-800M",
		       pll_periph0_4x_hws, 0x020, 16, 3, 0);
static SUNXI_CCU_M_HWS(pll_periph0_480M_clk, "pll-periph0-480M",
		       pll_periph0_4x_hws, 0x020, 2, 3, 0);
static CLK_FIXED_FACTOR_HWS(pll_periph0_600M_clk, "pll-periph0-600M",
			    pll_periph0_2x_hws, 2, 1, 0);
static CLK_FIXED_FACTOR_HWS(pll_periph0_400M_clk, "pll-periph0-400M",
			    pll_periph0_2x_hws, 3, 1, 0);
static CLK_FIXED_FACTOR_HWS(pll_periph0_300M_clk, "pll-periph0-300M",
			    pll_periph0_2x_hws, 4, 1, 0);
static CLK_FIXED_FACTOR_HWS(pll_periph0_200M_clk, "pll-periph0-200M",
			    pll_periph0_2x_hws, 6, 1, 0);

/* PLL_PERI1_CTRL_REG 0x028: same field layout as PERI0 */
static struct ccu_nm pll_periph1_4x_clk = {
	.enable		= BIT(27),
	.lock		= BIT(28),
	.n		= _SUNXI_CCU_MULT_MIN(8, 8, 11),
	.m		= _SUNXI_CCU_DIV(1, 1),
	.common		= {
		.reg		= 0x028,
		.hw.init	= CLK_HW_INIT_PARENTS_DATA("pll-periph1-4x", osc24M,
							   &ccu_nm_ops,
							   CLK_SET_RATE_GATE |
							   CLK_IS_CRITICAL),
	},
};
static const struct clk_hw *pll_periph1_4x_hws[] = {
	&pll_periph1_4x_clk.common.hw
};
/* H726: 2x is P0 [22:20], 800M is P1 [18:16] (swapped vs the A523; on
 * hardware P0 = 1 -> 1200 MHz, P1 = 2 -> 800 MHz). */
static SUNXI_CCU_M_HWS(pll_periph1_2x_clk, "pll-periph1-2x",
		       pll_periph1_4x_hws, 0x028, 20, 3, 0);
static const struct clk_hw *pll_periph1_2x_hws[] = {
	&pll_periph1_2x_clk.common.hw
};
static SUNXI_CCU_M_HWS(pll_periph1_800M_clk, "pll-periph1-800M",
		       pll_periph1_4x_hws, 0x028, 16, 3, 0);
static SUNXI_CCU_M_HWS(pll_periph1_480M_clk, "pll-periph1-480M",
		       pll_periph1_4x_hws, 0x028, 2, 3, 0);
static CLK_FIXED_FACTOR_HWS(pll_periph1_600M_clk, "pll-periph1-600M",
			    pll_periph1_2x_hws, 2, 1, 0);
static CLK_FIXED_FACTOR_HWS(pll_periph1_400M_clk, "pll-periph1-400M",
			    pll_periph1_2x_hws, 3, 1, 0);
static CLK_FIXED_FACTOR_HWS(pll_periph1_300M_clk, "pll-periph1-300M",
			    pll_periph1_2x_hws, 4, 1, 0);

/* Bus clocks: AHB 0x510, APB0 0x520 (mux 24, 2 bits), APB1 0x524 (mux 24, 3 bits) */
static const struct clk_parent_data ahb_apb0_parents[] = {
	{ .fw_name = "hosc" },
	{ .fw_name = "losc" },
	{ .fw_name = "iosc" },
	{ .hw = &pll_periph0_600M_clk.hw },
};
static SUNXI_CCU_M_DATA_WITH_MUX(ahb_clk, "ahb", ahb_apb0_parents, 0x510,
				 0, 5, 24, 2, 0);
static const struct clk_hw *ahb_hws[] = { &ahb_clk.common.hw };

static SUNXI_CCU_M_DATA_WITH_MUX(apb0_clk, "apb0", ahb_apb0_parents, 0x520,
				 0, 5, 24, 2, 0);

static const struct clk_parent_data apb1_parents[] = {
	{ .fw_name = "hosc" },
	{ .fw_name = "losc" },
	{ .fw_name = "iosc" },
	{ .hw = &pll_periph0_600M_clk.hw },
	{ .hw = &pll_periph0_480M_clk.common.hw },
};
static SUNXI_CCU_M_DATA_WITH_MUX(apb1_clk, "apb1", apb1_parents, 0x524,
				 0, 5, 24, 3, 0);
static const struct clk_hw *apb1_hws[] = { &apb1_clk.common.hw };

/*
 * GPU (Mali-G31 MP1). It only runs from its own PLL, as in the vendor
 * kernel: with GPU_CORE_CLK pointing at a periph0 output the GPU register
 * window hangs the bus (tested 2026-11-10), so the mux is fixed to pll-gpu
 * and rate requests go to the PLL.
 *
 * PLL_GPU_CTRL_REG 0x030: EN 31, LDO 30, LOCK_EN 29, LOCK 28, OUTPUT_GATE
 * 27, P0 [22:20] (output divider), N [15:8], input DIV2 bit 1. U-Boot leaves
 * 0x40204A00 (N = 75, P0 = 2: 1800 MHz VCO / 3 -> 600 MHz, disabled).
 */
static struct ccu_nm pll_gpu_vco_clk = {
	.enable		= BIT(31) | BIT(29) | BIT(27),
	.lock		= BIT(28),
	.n		= _SUNXI_CCU_MULT_MIN(8, 8, 11),
	.m		= _SUNXI_CCU_DIV(1, 1),
	.common		= {
		.reg		= 0x030,
		.hw.init	= CLK_HW_INIT_PARENTS_DATA("pll-gpu-vco", osc24M,
							   &ccu_nm_ops,
							   CLK_SET_RATE_GATE),
	},
};
static const struct clk_hw *pll_gpu_vco_hws[] = {
	&pll_gpu_vco_clk.common.hw
};
/* P0 is a linear divider (value + 1), not a power of two as in ccu_nkmp. */
static SUNXI_CCU_M_HWS(pll_gpu_clk, "pll-gpu", pll_gpu_vco_hws, 0x030, 20, 3, 0);

/*
 * GPU_CORE_CLK_REG 0x670: gate 31, mux [26:24] (0 pll-gpu, 1..5 periph0
 * 800M/600M/400M/300M/200M), [3:0] cycle mask. GPU_BGR_REG 0x67c: gate 0,
 * reset 16. Kept on: GPU AHB/MBUS "sw cfg" gates 0x5c0/0x5e0 bit 0 and the
 * CM_GPU_CFG module enable 0xea0 bit 0 (vendor sets it; 0 after U-Boot).
 */
static const struct clk_parent_data gpu_parents[] = {
	{ .hw = &pll_gpu_clk.common.hw },
	{ .hw = &pll_periph0_800M_clk.common.hw },
	{ .hw = &pll_periph0_600M_clk.hw },
	{ .hw = &pll_periph0_400M_clk.hw },
	{ .hw = &pll_periph0_300M_clk.hw },
	{ .hw = &pll_periph0_200M_clk.hw },
};
static SUNXI_CCU_MUX_DATA_WITH_GATE(gpu_clk, "gpu", gpu_parents, 0x670,
				    24, 3, BIT(31),
				    CLK_SET_RATE_PARENT | CLK_SET_RATE_NO_REPARENT);
static SUNXI_CCU_GATE_HWS(bus_gpu_clk, "bus-gpu", ahb_hws, 0x67c, BIT(0), 0);
static SUNXI_CCU_GATE_HWS(gpu_ahb_sw_clk, "gpu-ahb-sw", ahb_hws, 0x5c0, BIT(0),
			  CLK_IS_CRITICAL);
static SUNXI_CCU_GATE_HWS(gpu_mbus_sw_clk, "gpu-mbus-sw", ahb_hws, 0x5e0, BIT(0),
			  CLK_IS_CRITICAL);
static SUNXI_CCU_GATE_HWS(gpu_cm_clk, "gpu-cm", ahb_hws, 0xea0, BIT(0),
			  CLK_IS_CRITICAL);

/* DMA_BGR_REG 0x70c */
/*
 * IOMMU (0x2010000) bus gate, as on the A523 (0x7bc bit 0, no reset bit).
 * Gated, the IOMMU still answers register reads but drops every write
 * (seen 2026-11-10: TTB/ENABLE stayed 0 and the display read IOVAs as
 * physical addresses). The A523 module clock at 0x7b0 does not exist here.
 */
static SUNXI_CCU_GATE_HWS(bus_iommu_clk, "bus-iommu", ahb_hws, 0x7bc, BIT(0), 0);

/* PWM (0x2000c00) bus gate and reset, as on the A523/D1 (0x7ac). */
static const struct clk_hw *apb0_hws[] = { &apb0_clk.common.hw };
static SUNXI_CCU_GATE_HWS(bus_pwm_clk, "bus-pwm", apb0_hws, 0x7ac, BIT(0), 0);

static SUNXI_CCU_GATE_HWS(bus_dma_clk, "bus-dma", ahb_hws, 0x70c, BIT(0), 0);
/* MBUS_MAT_CLK_GATING_REG 0x804 bit 0: DMA_MCLK_GATING (left on by U-Boot) */
static SUNXI_CCU_GATE_HWS(mbus_dma_clk, "mbus-dma", ahb_hws, 0x804, BIT(0), 0);

/*
 * PLL_AUDIO_CTRL_REG 0x078 (clock_autogen.h): EN31 LDO30 LOCK_EN29 LOCK28
 * GATE27 SDM_EN24 P[21:16] N[15:8] INPUT_DIV2 1 OUTPUT_DIV2 0, pattern at
 * 0x178. Same fields as the A523 PLL_AUDIO0, so its model and SDM table:
 * 4 x 22.5792 MHz and 4 x 24.576 MHz exactly. U-Boot leaves N = 128,
 * P = 5 (614.4 MHz), LDO on, PLL off; Android's codec runs it at 614.4.
 * Measured 2026-11-20: EN | LOCK_EN | GATE locks within 50 ms.
 */
static struct ccu_sdm_setting pll_audio_sdm_table[] = {
	{ .rate = 90316800, .pattern = 0xc000872b, .m = 20, .n = 75 },
	{ .rate = 98304000, .pattern = 0xc0004dd3, .m = 12, .n = 49 },
};

static struct ccu_nm pll_audio_4x_clk = {
	.enable		= BIT(27),
	.lock		= BIT(28),
	.n		= _SUNXI_CCU_MULT_MIN(8, 8, 11),
	.m		= _SUNXI_CCU_DIV(16, 6),
	.sdm		= _SUNXI_CCU_SDM(pll_audio_sdm_table, BIT(24),
					 0x178, BIT(31)),
	.min_rate	= 90000000U,
	.max_rate	= 3000000000U,
	.common		= {
		.reg		= 0x078,
		.features	= CCU_FEATURE_SIGMA_DELTA_MOD,
		.hw.init	= CLK_HW_INIT_PARENTS_DATA("pll-audio-4x",
							   osc24M, &ccu_nm_ops,
							   CLK_SET_RATE_GATE),
	},
};

/*
 * AUDIO_CODEC_DAC_1X_CLK_REG 0xa60: gate 31, mux bit 24 (0 = pll-audio-4x,
 * 1 = TVFE audio clock; left at 0 and not modelled), M[4:0].
 * AUDIO_CODEC_BGR_REG 0xa6c: gate 0, reset 16.
 */
static const struct clk_hw *pll_audio_4x_hws[] = {
	&pll_audio_4x_clk.common.hw
};
static SUNXI_CCU_M_HWS_WITH_GATE(audio_codec_dac_clk, "audio-codec-dac",
				 pll_audio_4x_hws, 0xa60, 0, 5, BIT(31),
				 CLK_SET_RATE_PARENT);
static SUNXI_CCU_GATE_HWS(bus_audio_codec_clk, "bus-audio-codec", ahb_hws,
			  0xa6c, BIT(0), 0);

#if IS_ENABLED(CONFIG_VIDEO_H726_HDMI_MCU)
/* clock_autogen.h MSGBOX_BGR_REG: gate bit 0, reset bit 16.
 * The explicit HDMI_MCU build adopts live ARISC firmware. Its shared bus
 * must remain available even if the Linux client unbinds. No reset writes.
 * Stock reports msgbox-bus directly beneath the 24 MHz oscillator.
 */
static SUNXI_CCU_GATE_DATA(bus_msgbox_clk, "bus-msgbox", osc24M,
			  0x71c, BIT(0), CLK_IS_CRITICAL);
#endif


/*
 * SMHC0/1/2_CLK_REG 0x830/0x834/0x838: gate31, mux[26:24], N[12:8], M[4:0].
 * Parent lists follow the vendor sun50iw15 CCU source.
 */
static const struct clk_parent_data mmc01_parents[] = {
	{ .fw_name = "hosc" },
	{ .hw = &pll_periph0_400M_clk.hw },
	{ .hw = &pll_periph0_300M_clk.hw },
	{ .hw = &pll_periph1_400M_clk.hw },
	{ .hw = &pll_periph1_300M_clk.hw },
};
static SUNXI_CCU_MP_MUX_GATE_POSTDIV_DUALDIV(mmc0_clk, "mmc0", mmc01_parents,
					     0x830, 0, 5, 8, 5, 24, 3,
					     BIT(31), 2, 0);
static SUNXI_CCU_MP_MUX_GATE_POSTDIV_DUALDIV(mmc1_clk, "mmc1", mmc01_parents,
					     0x834, 0, 5, 8, 5, 24, 3,
					     BIT(31), 2, 0);

static const struct clk_parent_data mmc2_parents[] = {
	{ .fw_name = "hosc" },
	{ .hw = &pll_periph0_800M_clk.common.hw },
	{ .hw = &pll_periph0_600M_clk.hw },
	{ .hw = &pll_periph1_800M_clk.common.hw },
	{ .hw = &pll_periph1_600M_clk.hw },
};
static SUNXI_CCU_MP_MUX_GATE_POSTDIV_DUALDIV(mmc2_clk, "mmc2", mmc2_parents,
					     0x838, 0, 5, 8, 5, 24, 3,
					     BIT(31), 2, 0);

/* SMHC_BGR_REG 0x84c */
static SUNXI_CCU_GATE_HWS(bus_mmc0_clk, "bus-mmc0", ahb_hws, 0x84c, BIT(0), 0);
static SUNXI_CCU_GATE_HWS(bus_mmc1_clk, "bus-mmc1", ahb_hws, 0x84c, BIT(1), 0);
static SUNXI_CCU_GATE_HWS(bus_mmc2_clk, "bus-mmc2", ahb_hws, 0x84c, BIT(2), 0);

/* UART_BGR_REG 0x90c */
static SUNXI_CCU_GATE_HWS(bus_uart0_clk, "bus-uart0", apb1_hws, 0x90c, BIT(0), 0);
static SUNXI_CCU_GATE_HWS(bus_uart1_clk, "bus-uart1", apb1_hws, 0x90c, BIT(1), 0);
static SUNXI_CCU_GATE_HWS(bus_uart2_clk, "bus-uart2", apb1_hws, 0x90c, BIT(2), 0);
static SUNXI_CCU_GATE_HWS(bus_uart3_clk, "bus-uart3", apb1_hws, 0x90c, BIT(3), 0);

/* TWI_BGR_REG 0x91c */
static SUNXI_CCU_GATE_HWS(bus_i2c0_clk, "bus-i2c0", apb1_hws, 0x91c, BIT(0), 0);
static SUNXI_CCU_GATE_HWS(bus_i2c1_clk, "bus-i2c1", apb1_hws, 0x91c, BIT(1), 0);
static SUNXI_CCU_GATE_HWS(bus_i2c2_clk, "bus-i2c2", apb1_hws, 0x91c, BIT(2), 0);
static SUNXI_CCU_GATE_HWS(bus_i2c3_clk, "bus-i2c3", apb1_hws, 0x91c, BIT(3), 0);
static SUNXI_CCU_GATE_HWS(bus_i2c4_clk, "bus-i2c4", apb1_hws, 0x91c, BIT(4), 0);

/* USB_BGR_REG 0xa8c: OTG gate bit 8, OTG reset bit 24 (vendor header) */
static SUNXI_CCU_GATE_HWS(bus_otg_clk, "bus-otg", ahb_hws, 0xa8c, BIT(8), 0);

/*
 * USB1 (the USB-A host port): USB1_CLK_REG 0xa78 (A523 has it at 0xa74):
 * gate bit 31, PHY1 reset bit 30, 12M source mux [26:24]. Parents and fixed
 * predividers as in ccu-sun55i-a523.c (48 MHz / 4 is pll-periph0-4x / 50).
 */
static const struct clk_parent_data usb_ohci_parents[] = {
	{ .hw = &pll_periph0_4x_clk.common.hw },
	{ .fw_name = "hosc" },
	{ .fw_name = "losc" },
};
static const struct ccu_mux_fixed_prediv usb_ohci_predivs[] = {
	{ .index = 0, .div = 50 },
	{ .index = 1, .div = 2 },
};
static struct ccu_mux usb_ohci0_clk = {
	.enable		= BIT(31),
	.mux		= {
		.shift		= 24,
		.width		= 2,
		.fixed_predivs	= usb_ohci_predivs,
		.n_predivs	= ARRAY_SIZE(usb_ohci_predivs),
	},
	.common		= {
		.reg		= 0xa70,
		.features	= CCU_FEATURE_FIXED_PREDIV,
		.hw.init	= CLK_HW_INIT_PARENTS_DATA("usb-ohci0",
							   usb_ohci_parents,
							   &ccu_mux_ops,
							   0),
	},
};
static struct ccu_mux usb_ohci1_clk = {
	.enable		= BIT(31),
	.mux		= {
		.shift		= 24,
		.width		= 2,
		.fixed_predivs	= usb_ohci_predivs,
		.n_predivs	= ARRAY_SIZE(usb_ohci_predivs),
	},
	.common		= {
		.reg		= 0xa78,
		.features	= CCU_FEATURE_FIXED_PREDIV,
		.hw.init	= CLK_HW_INIT_PARENTS_DATA("usb-ohci1",
							   usb_ohci_parents,
							   &ccu_mux_ops,
							   0),
	},
};
static SUNXI_CCU_GATE_HWS(bus_ohci0_clk, "bus-ohci0", ahb_hws, 0xa8c, BIT(0), 0);
static SUNXI_CCU_GATE_HWS(bus_ehci0_clk, "bus-ehci0", ahb_hws, 0xa8c, BIT(4), 0);
static SUNXI_CCU_GATE_HWS(bus_ohci1_clk, "bus-ohci1", ahb_hws, 0xa8c, BIT(1), 0);
static SUNXI_CCU_GATE_HWS(bus_ehci1_clk, "bus-ehci1", ahb_hws, 0xa8c, BIT(5), 0);

/*
 * Video engine (vendor ccu-sun50iw15.c): VE_CLK_REG 0x690 (gate 31, mux
 * [26:24] = pll-ve, periph0 480M/400M/300M, M [4:0]), VE_BGR_REG 0x69c
 * (gate 0, reset 16), MBUS gate 0x804 bit 1 ("ve3-mbus": the H726 VE is
 * the VE3 generation of the A523). Config-bus gates as read from the stock
 * kernel's gate table: ve-ahb-sw-cfg-bus 0x5c0 bit 9, ve-mbus-sw-cfg-bus
 * 0x5e0 bit 4 (on after U-Boot, kept on like the GPU ones). PLL_VE (0x058)
 * is off after U-Boot and not modelled, so mux index 0 is left out (and
 * probe moves the mux off 0, see sun50i_h726_ccu_probe()).
 */
static const struct clk_parent_data ve_parents[] = {
	{ .hw = &pll_periph0_480M_clk.common.hw },
	{ .hw = &pll_periph0_400M_clk.hw },
	{ .hw = &pll_periph0_300M_clk.hw },
};
static const u8 ve_mux_table[] = { 1, 2, 3 };
static struct ccu_div ve_clk = {
	.enable	= BIT(31),
	.div	= _SUNXI_CCU_DIV(0, 5),
	.mux	= _SUNXI_CCU_MUX_TABLE(24, 3, ve_mux_table),
	.common	= {
		.reg		= 0x690,
		.hw.init	= CLK_HW_INIT_PARENTS_DATA("ve", ve_parents,
							   &ccu_div_ops, 0),
	},
};
static SUNXI_CCU_GATE_HWS(bus_ve_clk, "bus-ve", ahb_hws, 0x69c, BIT(0), 0);
static SUNXI_CCU_GATE_HWS(mbus_ve_clk, "mbus-ve", ahb_hws, 0x804, BIT(1), 0);
static SUNXI_CCU_GATE_HWS(ve_mbus_sw_clk, "ve-mbus-sw", ahb_hws, 0x5e0,
			  BIT(4), CLK_IS_CRITICAL);
static SUNXI_CCU_GATE_HWS(ve_ahb_sw_clk, "ve-ahb-sw", ahb_hws, 0x5c0, BIT(9),
			  CLK_IS_CRITICAL);

/*
 * PLL_CPU (0x080), the CPU cluster clock. Not part of the vendor "ccu"
 * node (it has its own "cpupll" block), and the CPU mux stays where the
 * bootloader left it: on this PLL. EN 31, LDO 30, LOCK_EN 29, LOCK 28,
 * output gate 27, update 26 (self-clearing), P [17:16], N [15:8];
 * rate = 24 MHz * N with P = 0. Only N is changed, using the stock
 * kernel's sequence (sun50iw15 cpupll driver + vendor ccu_nkmp, checked
 * by disassembly and live on hardware): enable the SSC block's step mode
 * (PLL_CPU_SSC 0x404 bit 31) so the PLL ramps instead of jumping, write
 * N, write N | UPDATE, wait for UPDATE to clear, wait for lock, settle,
 * and only then leave step mode. Byte-wide or partial writes to this register hang the SoC,
 * so everything is a full 32-bit writel. No enable/disable ops: the clock
 * core must never gate it.
 */
#define H726_PLL_CPU_N_SHIFT	8
#define H726_PLL_CPU_N_MASK	GENMASK(15, 8)
#define H726_PLL_CPU_P_MASK	GENMASK(17, 16)
#define H726_PLL_CPU_UPDATE	BIT(26)
#define H726_PLL_CPU_LOCK	BIT(28)
#define H726_PLL_CPU_SSC	0x404
#define H726_PLL_CPU_SSC_STEP	BIT(31)
#define H726_PLL_CPU_N_MIN	20	/*  480 MHz */
#define H726_PLL_CPU_N_MAX	67	/* 1608 MHz, top vendor OPP */

static unsigned long h726_pll_cpu_recalc_rate(struct clk_hw *hw,
					      unsigned long parent_rate)
{
	struct ccu_common *cm = hw_to_ccu_common(hw);
	u32 reg = readl(cm->base + cm->reg);
	unsigned long n = (reg & H726_PLL_CPU_N_MASK) >> H726_PLL_CPU_N_SHIFT;

	return parent_rate * n >> ((reg & H726_PLL_CPU_P_MASK) >> 16);
}

static int h726_pll_cpu_determine_rate(struct clk_hw *hw,
				       struct clk_rate_request *req)
{
	unsigned long n;

	if (!req->best_parent_rate)
		return -EINVAL;
	n = req->rate / req->best_parent_rate;
	n = clamp_t(unsigned long, n, H726_PLL_CPU_N_MIN, H726_PLL_CPU_N_MAX);
	req->rate = req->best_parent_rate * n;
	return 0;
}

static int h726_pll_cpu_set_rate(struct clk_hw *hw, unsigned long rate,
				 unsigned long parent_rate)
{
	struct ccu_common *cm = hw_to_ccu_common(hw);
	void __iomem *pll = cm->base + cm->reg;
	void __iomem *ssc = cm->base + H726_PLL_CPU_SSC;
	unsigned long flags, n = rate / parent_rate;
	u32 reg, val;
	int ret, lret;

	if (n < H726_PLL_CPU_N_MIN || n > H726_PLL_CPU_N_MAX)
		return -EINVAL;

	spin_lock_irqsave(cm->lock, flags);
	reg = readl(pll);
	if (reg & H726_PLL_CPU_P_MASK) {
		/* Only P = 0 is modelled; U-Boot always leaves it there. */
		spin_unlock_irqrestore(cm->lock, flags);
		return -EINVAL;
	}
	writel(readl(ssc) | H726_PLL_CPU_SSC_STEP, ssc);
	reg = (reg & ~H726_PLL_CPU_N_MASK) | (n << H726_PLL_CPU_N_SHIFT);
	writel(reg, pll);
	writel(reg | H726_PLL_CPU_UPDATE, pll);
	ret = readl_poll_timeout_atomic(pll, val, !(val & H726_PLL_CPU_UPDATE),
					100, 10000);
	spin_unlock_irqrestore(cm->lock, flags);

	/*
	 * Same order as the vendor driver: wait for lock while the PLL is
	 * still in step mode, and only then leave it (its POST_RATE_CHANGE
	 * notifier). Leaving step mode right after UPDATE cleared, before
	 * the ramp had finished, hung the SoC on a 480 -> 1128 MHz change.
	 * The DT clock-latency (1.5 ms) covers the extra settle time.
	 */
	lret = readl_poll_timeout(pll, val, val & H726_PLL_CPU_LOCK, 100, 70000);
	usleep_range(1000, 1500);

	spin_lock_irqsave(cm->lock, flags);
	writel(readl(ssc) & ~H726_PLL_CPU_SSC_STEP, ssc);
	spin_unlock_irqrestore(cm->lock, flags);
	lret = lret ?: readl_poll_timeout(pll, val, val & H726_PLL_CPU_LOCK,
					  100, 70000);

	if (ret || lret)
		pr_err("h726 pll-cpu: %s timeout setting N=%lu (%08x)\n",
		       ret ? "update" : "lock", n, readl(pll));
	return ret ?: lret;
}

static const struct clk_ops h726_pll_cpu_ops = {
	.recalc_rate	= h726_pll_cpu_recalc_rate,
	.determine_rate	= h726_pll_cpu_determine_rate,
	.set_rate	= h726_pll_cpu_set_rate,
};

static struct ccu_common pll_cpu_clk = {
	.reg		= 0x080,
	.hw.init	= CLK_HW_INIT_PARENTS_DATA("pll-cpu", osc24M,
						   &h726_pll_cpu_ops,
						   CLK_GET_RATE_NOCACHE),
};

static struct ccu_common *sun50i_h726_ccu_clks[] = {
	&pll_cpu_clk,
	&ve_clk.common,
	&bus_ve_clk.common,
	&mbus_ve_clk.common,
	&ve_mbus_sw_clk.common,
	&ve_ahb_sw_clk.common,
	&pll_periph0_4x_clk.common,
	&pll_periph0_2x_clk.common,
	&pll_periph0_800M_clk.common,
	&pll_periph0_480M_clk.common,
	&pll_periph1_4x_clk.common,
	&pll_periph1_2x_clk.common,
	&pll_periph1_800M_clk.common,
	&pll_periph1_480M_clk.common,
	&ahb_clk.common,
	&apb0_clk.common,
	&apb1_clk.common,
	&bus_dma_clk.common,
	&mbus_dma_clk.common,
	&pll_audio_4x_clk.common,
	&audio_codec_dac_clk.common,
	&bus_audio_codec_clk.common,
#if IS_ENABLED(CONFIG_VIDEO_H726_HDMI_MCU)
	&bus_msgbox_clk.common,
#endif
	&mmc0_clk.common,
	&mmc1_clk.common,
	&mmc2_clk.common,
	&bus_mmc0_clk.common,
	&bus_mmc1_clk.common,
	&bus_mmc2_clk.common,
	&bus_uart0_clk.common,
	&bus_uart1_clk.common,
	&bus_uart2_clk.common,
	&bus_uart3_clk.common,
	&bus_i2c0_clk.common,
	&bus_i2c1_clk.common,
	&bus_i2c2_clk.common,
	&bus_i2c3_clk.common,
	&bus_i2c4_clk.common,
	&bus_otg_clk.common,
	&usb_ohci1_clk.common,
	&bus_ohci1_clk.common,
	&bus_ehci1_clk.common,
	&usb_ohci0_clk.common,
	&bus_ohci0_clk.common,
	&bus_ehci0_clk.common,
	&pll_gpu_vco_clk.common,
	&pll_gpu_clk.common,
	&gpu_clk.common,
	&bus_gpu_clk.common,
	&bus_iommu_clk.common,
	&bus_pwm_clk.common,
	&gpu_cm_clk.common,
	&gpu_ahb_sw_clk.common,
	&gpu_mbus_sw_clk.common,
};

static struct clk_hw_onecell_data sun50i_h726_hw_clks = {
	.num	= CLK_BUS_AUDIO_CODEC + 1,
	.hws	= {
#if IS_ENABLED(CONFIG_VIDEO_H726_HDMI_MCU)
		[CLK_BUS_MSGBOX] = &bus_msgbox_clk.common.hw,
#endif
		[CLK_PLL_PERIPH0_4X]	= &pll_periph0_4x_clk.common.hw,
		[CLK_PLL_PERIPH0_2X]	= &pll_periph0_2x_clk.common.hw,
		[CLK_PLL_PERIPH0_800M]	= &pll_periph0_800M_clk.common.hw,
		[CLK_PLL_PERIPH0_480M]	= &pll_periph0_480M_clk.common.hw,
		[CLK_PLL_PERIPH0_600M]	= &pll_periph0_600M_clk.hw,
		[CLK_PLL_PERIPH0_400M]	= &pll_periph0_400M_clk.hw,
		[CLK_PLL_PERIPH0_300M]	= &pll_periph0_300M_clk.hw,
		[CLK_PLL_PERIPH0_200M]	= &pll_periph0_200M_clk.hw,
		[CLK_PLL_PERIPH1_4X]	= &pll_periph1_4x_clk.common.hw,
		[CLK_PLL_PERIPH1_2X]	= &pll_periph1_2x_clk.common.hw,
		[CLK_PLL_PERIPH1_800M]	= &pll_periph1_800M_clk.common.hw,
		[CLK_PLL_PERIPH1_480M]	= &pll_periph1_480M_clk.common.hw,
		[CLK_PLL_PERIPH1_600M]	= &pll_periph1_600M_clk.hw,
		[CLK_PLL_PERIPH1_400M]	= &pll_periph1_400M_clk.hw,
		[CLK_PLL_PERIPH1_300M]	= &pll_periph1_300M_clk.hw,
		[CLK_AHB]		= &ahb_clk.common.hw,
		[CLK_APB0]		= &apb0_clk.common.hw,
		[CLK_APB1]		= &apb1_clk.common.hw,
		[CLK_BUS_DMA]		= &bus_dma_clk.common.hw,
		[CLK_MBUS_DMA]		= &mbus_dma_clk.common.hw,
		[CLK_PLL_AUDIO_4X]	= &pll_audio_4x_clk.common.hw,
		[CLK_AUDIO_CODEC_DAC]	= &audio_codec_dac_clk.common.hw,
		[CLK_BUS_AUDIO_CODEC]	= &bus_audio_codec_clk.common.hw,
		[CLK_MMC0]		= &mmc0_clk.common.hw,
		[CLK_MMC1]		= &mmc1_clk.common.hw,
		[CLK_MMC2]		= &mmc2_clk.common.hw,
		[CLK_BUS_MMC0]		= &bus_mmc0_clk.common.hw,
		[CLK_BUS_MMC1]		= &bus_mmc1_clk.common.hw,
		[CLK_BUS_MMC2]		= &bus_mmc2_clk.common.hw,
		[CLK_BUS_UART0]		= &bus_uart0_clk.common.hw,
		[CLK_BUS_UART1]		= &bus_uart1_clk.common.hw,
		[CLK_BUS_UART2]		= &bus_uart2_clk.common.hw,
		[CLK_BUS_UART3]		= &bus_uart3_clk.common.hw,
		[CLK_BUS_I2C0]		= &bus_i2c0_clk.common.hw,
		[CLK_BUS_I2C1]		= &bus_i2c1_clk.common.hw,
		[CLK_BUS_I2C2]		= &bus_i2c2_clk.common.hw,
		[CLK_BUS_I2C3]		= &bus_i2c3_clk.common.hw,
		[CLK_BUS_I2C4]		= &bus_i2c4_clk.common.hw,
		[CLK_BUS_OTG]		= &bus_otg_clk.common.hw,
		[CLK_USB_OHCI1]		= &usb_ohci1_clk.common.hw,
		[CLK_BUS_OHCI1]		= &bus_ohci1_clk.common.hw,
		[CLK_BUS_EHCI1]		= &bus_ehci1_clk.common.hw,
		[CLK_USB_OHCI0]		= &usb_ohci0_clk.common.hw,
		[CLK_BUS_OHCI0]		= &bus_ohci0_clk.common.hw,
		[CLK_BUS_EHCI0]		= &bus_ehci0_clk.common.hw,
		[CLK_GPU]		= &gpu_clk.common.hw,
		[CLK_BUS_GPU]		= &bus_gpu_clk.common.hw,
		[CLK_BUS_IOMMU]		= &bus_iommu_clk.common.hw,
		[CLK_BUS_PWM]		= &bus_pwm_clk.common.hw,
		[CLK_PLL_CPU]		= &pll_cpu_clk.hw,
		[CLK_VE]		= &ve_clk.common.hw,
		[CLK_BUS_VE]		= &bus_ve_clk.common.hw,
		[CLK_MBUS_VE]		= &mbus_ve_clk.common.hw,
		[CLK_VE_MBUS_SW]	= &ve_mbus_sw_clk.common.hw,
		[CLK_VE_AHB_SW]		= &ve_ahb_sw_clk.common.hw,
		[CLK_GPU_AHB_SW]	= &gpu_ahb_sw_clk.common.hw,
		[CLK_GPU_MBUS_SW]	= &gpu_mbus_sw_clk.common.hw,
		[CLK_PLL_GPU]		= &pll_gpu_clk.common.hw,
		[CLK_GPU_CM]		= &gpu_cm_clk.common.hw,
		[CLK_PLL_GPU_VCO]	= &pll_gpu_vco_clk.common.hw,
	},
};

static const struct ccu_reset_map sun50i_h726_ccu_resets[] = {
#if IS_ENABLED(CONFIG_VIDEO_H726_HDMI_MCU)
	[RST_BUS_MSGBOX] = { 0x71c, BIT(16) },
#endif
	[RST_BUS_DMA]	= { 0x70c, BIT(16) },
	[RST_BUS_MMC0]	= { 0x84c, BIT(16) },
	[RST_BUS_MMC1]	= { 0x84c, BIT(17) },
	[RST_BUS_MMC2]	= { 0x84c, BIT(18) },
	[RST_BUS_UART0]	= { 0x90c, BIT(16) },
	[RST_BUS_UART1]	= { 0x90c, BIT(17) },
	[RST_BUS_UART2]	= { 0x90c, BIT(18) },
	[RST_BUS_UART3]	= { 0x90c, BIT(19) },
	[RST_BUS_I2C0]	= { 0x91c, BIT(16) },
	[RST_BUS_I2C1]	= { 0x91c, BIT(17) },
	[RST_BUS_I2C2]	= { 0x91c, BIT(18) },
	[RST_BUS_I2C3]	= { 0x91c, BIT(19) },
	[RST_BUS_I2C4]	= { 0x91c, BIT(20) },
	[RST_USB_PHY0]	= { 0xa70, BIT(30) },	/* USB0_CLK_REG USBPHY0_RSTN */
	[RST_BUS_OTG]	= { 0xa8c, BIT(24) },
	[RST_USB_PHY1]	= { 0xa78, BIT(30) },	/* USB1_CLK_REG USBPHY1_RSTN */
	[RST_BUS_OHCI1]	= { 0xa8c, BIT(17) },
	[RST_BUS_EHCI1]	= { 0xa8c, BIT(21) },
	[RST_BUS_OHCI0]	= { 0xa8c, BIT(16) },
	[RST_BUS_EHCI0]	= { 0xa8c, BIT(20) },
	[RST_BUS_GPU]	= { 0x67c, BIT(16) },
	[RST_BUS_PWM]	= { 0x7ac, BIT(16) },
	[RST_BUS_VE]	= { 0x69c, BIT(16) },
	[RST_BUS_AUDIO_CODEC] = { 0xa6c, BIT(16) },
};

static const struct sunxi_ccu_desc sun50i_h726_ccu_desc = {
	.ccu_clks	= sun50i_h726_ccu_clks,
	.num_ccu_clks	= ARRAY_SIZE(sun50i_h726_ccu_clks),
	.hw_clks	= &sun50i_h726_hw_clks,
	.resets		= sun50i_h726_ccu_resets,
	.num_resets	= ARRAY_SIZE(sun50i_h726_ccu_resets),
};

static int sun50i_h726_ccu_probe(struct platform_device *pdev)
{
	void __iomem *reg;

	reg = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(reg))
		return PTR_ERR(reg);

	/*
	 * The VE clock comes up with mux 0 (the unmodelled, disabled PLL_VE).
	 * The table mux reads that back as periph0-480M, so the framework
	 * never rewrites it and the VE runs without a clock: the first VE
	 * register read stalls the bus. Select periph0-480M, M = 1, gate off.
	 */
	if (!(readl(reg + 0x690) & GENMASK(26, 24)))
		writel(1 << 24, reg + 0x690);

	/*
	 * PLL_AUDIO: the framework only drives the output gate (bit 27), so
	 * set EN, LDO_EN and LOCK_EN as the A523 driver does for every PLL.
	 * Nothing else uses this PLL, and the gate stays off until the codec
	 * asks for it.
	 */
	writel(readl(reg + 0x078) | GENMASK(31, 29), reg + 0x078);

	return devm_sunxi_ccu_probe(&pdev->dev, reg, &sun50i_h726_ccu_desc);
}

static const struct of_device_id sun50i_h726_ccu_ids[] = {
	{ .compatible = "allwinner,sun50i-h726-ccu" },
	{ }
};
MODULE_DEVICE_TABLE(of, sun50i_h726_ccu_ids);

static struct platform_driver sun50i_h726_ccu_driver = {
	.probe	= sun50i_h726_ccu_probe,
	.driver	= {
		.name			= "sun50i-h726-ccu",
		.suppress_bind_attrs	= true,
		.of_match_table		= sun50i_h726_ccu_ids,
	},
};
module_platform_driver(sun50i_h726_ccu_driver);

MODULE_IMPORT_NS("SUNXI_CCU");
MODULE_DESCRIPTION("Allwinner H726 (sun50iw15) CCU bring-up driver");
MODULE_LICENSE("GPL");
