// SPDX-License-Identifier: GPL-2.0
/*
 * H726 "fake power off" (stock Allwinner TV box behaviour).
 *
 * A real PSCI SYSTEM_OFF makes the SCP cut all power. The power button
 * (SoC pin PL4) and the IR receiver are then unwatched, and only a DC
 * replug starts the board again. Stock firmware never powers off for real:
 * it writes a flag to RTC general-purpose register 2 and resets. Stock
 * U-Boot reads that register (start_mode 2 or 0xe), prints "enter fake
 * poweroff" and goes into standby, using its own DT for the PL4 key, the
 * IR power codes and the standby rails. A key press boots the board again.
 *
 * This driver does the same as a power-off handler with a priority above
 * PSCI: write the flag, then restart through the normal restart handlers.
 * See docs/poweroff.md.
 */
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/reboot.h>

#define FAKE_POWEROFF_DEFAULT	2

struct h726_fake_poweroff {
	void __iomem *reg;
	u32 value;
};

static int h726_fake_poweroff(struct sys_off_data *data)
{
	struct h726_fake_poweroff *fpo = data->cb_data;

	writel(fpo->value, fpo->reg);
	if (readl(fpo->reg) != fpo->value)
		return NOTIFY_DONE;	/* fall back to the real power off */

	do_kernel_restart(NULL);
	return NOTIFY_DONE;
}

static int h726_fake_poweroff_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct h726_fake_poweroff *fpo;

	fpo = devm_kzalloc(dev, sizeof(*fpo), GFP_KERNEL);
	if (!fpo)
		return -ENOMEM;

	fpo->reg = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(fpo->reg))
		return PTR_ERR(fpo->reg);

	fpo->value = FAKE_POWEROFF_DEFAULT;
	of_property_read_u32(dev->of_node, "allwinner,start-mode", &fpo->value);

	dev_info(dev, "power off enters U-Boot standby (start_mode %u)\n",
		 fpo->value);

	return devm_register_sys_off_handler(dev, SYS_OFF_MODE_POWER_OFF,
					     SYS_OFF_PRIO_HIGH,
					     h726_fake_poweroff, fpo);
}

static const struct of_device_id h726_fake_poweroff_of_match[] = {
	{ .compatible = "allwinner,sun50i-h726-fake-poweroff" },
	{ }
};
MODULE_DEVICE_TABLE(of, h726_fake_poweroff_of_match);

static struct platform_driver h726_fake_poweroff_driver = {
	.probe = h726_fake_poweroff_probe,
	.driver = {
		.name = "sun50i-h726-fake-poweroff",
		.of_match_table = h726_fake_poweroff_of_match,
	},
};
builtin_platform_driver(h726_fake_poweroff_driver);
