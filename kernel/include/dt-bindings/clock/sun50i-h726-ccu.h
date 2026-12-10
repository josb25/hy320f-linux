/* SPDX-License-Identifier: (GPL-2.0-only OR MIT) */
/*
 * Allwinner H726 (sun50iw15p1) main CCU clock IDs.
 *
 * Project-local numbering for the HY320F bring-up. These IDs are NOT the
 * vendor kernel's numbering and NOT the tina-v821 BSP header's numbering.
 */

#ifndef _DT_BINDINGS_CLK_SUN50I_H726_CCU_H_
#define _DT_BINDINGS_CLK_SUN50I_H726_CCU_H_

#define CLK_PLL_PERIPH0_4X	0
#define CLK_PLL_PERIPH0_2X	1
#define CLK_PLL_PERIPH0_800M	2
#define CLK_PLL_PERIPH0_480M	3
#define CLK_PLL_PERIPH0_600M	4
#define CLK_PLL_PERIPH0_400M	5
#define CLK_PLL_PERIPH0_300M	6
#define CLK_PLL_PERIPH0_200M	7
#define CLK_PLL_PERIPH1_4X	8
#define CLK_PLL_PERIPH1_2X	9
#define CLK_PLL_PERIPH1_800M	10
#define CLK_PLL_PERIPH1_480M	11
#define CLK_PLL_PERIPH1_600M	12
#define CLK_PLL_PERIPH1_400M	13
#define CLK_PLL_PERIPH1_300M	14
#define CLK_AHB			15
#define CLK_APB0		16
#define CLK_APB1		17
#define CLK_BUS_DMA		18
#define CLK_MMC0		19
#define CLK_MMC1		20
#define CLK_MMC2		21
#define CLK_BUS_MMC0		22
#define CLK_BUS_MMC1		23
#define CLK_BUS_MMC2		24
#define CLK_BUS_UART0		25
#define CLK_BUS_UART1		26
#define CLK_BUS_UART2		27
#define CLK_BUS_UART3		28
#define CLK_BUS_I2C0		29
#define CLK_BUS_I2C1		30
#define CLK_BUS_I2C2		31
#define CLK_BUS_I2C3		32
#define CLK_BUS_I2C4		33
#define CLK_BUS_OTG		34
#define CLK_USB_OHCI1		35
#define CLK_BUS_OHCI1		36
#define CLK_BUS_EHCI1		37
#define CLK_USB_OHCI0		38
#define CLK_BUS_OHCI0		39
#define CLK_BUS_EHCI0		40
#define CLK_GPU			41
#define CLK_BUS_GPU		42
#define CLK_GPU_AHB_SW		43
#define CLK_GPU_MBUS_SW		44
#define CLK_PLL_GPU		45
#define CLK_GPU_CM		46
#define CLK_PLL_GPU_VCO		47
#define CLK_BUS_IOMMU		48
#define CLK_BUS_PWM		49
#define CLK_PLL_CPU		50
#define CLK_VE			51
#define CLK_BUS_VE		52
#define CLK_MBUS_VE		53
#define CLK_VE_MBUS_SW		54
#define CLK_VE_AHB_SW		55

/* Available only in the explicit HDMI_MCU experimental build. */
#define CLK_BUS_MSGBOX		56

#define CLK_MBUS_DMA		57
#define CLK_PLL_AUDIO_4X	58
#define CLK_AUDIO_CODEC_DAC	59
#define CLK_BUS_AUDIO_CODEC	60

#endif /* _DT_BINDINGS_CLK_SUN50I_H726_CCU_H_ */
