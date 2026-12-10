// SPDX-License-Identifier: GPL-2.0
/*
 * Allwinner H726 (sun50iw15p1) main PIO pinctrl driver.
 *
 * Uses the mainline generic DT pinmux table (sunxi_pinctrl_dt_table_init)
 * with the new 0x30-stride bank register layout (measured on HY320F,
 * matching the A523 generation). Banks PB..PH carry 7 EINT banks (SPI 54..60).
 */

#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pinctrl/pinctrl.h>

#include "pinctrl-sunxi.h"

static const u8 h726_nr_bank_pins[SUNXI_PINCTRL_MAX_BANKS] =
/*	  PA  PB  PC  PD  PE  PF  PG  PH */
	{  0, 15, 17, 24, 16,  7, 15, 20 };

static const unsigned int h726_irq_bank_map[] = { 0, 1, 2, 3, 4, 5, 6 };

static const u8 h726_irq_bank_muxes[SUNXI_PINCTRL_MAX_BANKS] =
/*	  PA  PB  PC  PD  PE  PF  PG  PH */
	{  0, 14, 14, 14, 14, 14, 14, 14 };

static struct sunxi_pinctrl_desc h726_pinctrl_data = {
	.irq_banks = ARRAY_SIZE(h726_irq_bank_map),
	.irq_bank_map = h726_irq_bank_map,
	.io_bias_cfg_variant = BIAS_VOLTAGE_PIO_POW_MODE_CTL_INV,
};

static int h726_pinctrl_probe(struct platform_device *pdev)
{
	return sunxi_pinctrl_dt_table_init(pdev, h726_nr_bank_pins,
					   h726_irq_bank_muxes,
					   &h726_pinctrl_data,
					   SUNXI_PINCTRL_NEW_REG_LAYOUT);
}

static const struct of_device_id h726_pinctrl_match[] = {
	{ .compatible = "allwinner,sun50i-h726-pinctrl" },
	{ }
};

static struct platform_driver h726_pinctrl_driver = {
	.probe	= h726_pinctrl_probe,
	.driver	= {
		.name		= "sun50i-h726-pinctrl",
		.of_match_table	= h726_pinctrl_match,
	},
};
builtin_platform_driver(h726_pinctrl_driver);
