// SPDX-License-Identifier: GPL-2.0
/*
 * Allwinner H726 NSI interconnect: master port priorities.
 *
 * The NSI at 0x02020000 has one 0x200-byte block per master port. Register
 * +0x14 holds the port priority (read in bits 3:2, write in bits 1:0).
 * The boot loader leaves every port at priority 0. The vendor DT
 * (nsi-controller@2020000) gives ve_r/ve priority 2 and the TV masters
 * (tvd_ksc, tvd_dec, tvdisp, tvcap, iommu) priority 3. Without that the TV
 * display path runs short of DRAM bandwidth and shows one-frame white/green
 * flashes (docs/hdmi-input.md, 2026-11-16).
 *
 * DT: allwinner,port-priorities = <port priority>, ...;
 */
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>

#define NSI_PORT_STRIDE		0x200
#define NSI_PORT_PRI		0x14
#define NSI_MAX_PORTS		32

static int h726_nsi_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	void __iomem *base;
	u32 pairs[2 * NSI_MAX_PORTS];
	int n, i;

	base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(base))
		return PTR_ERR(base);

	n = of_property_count_u32_elems(dev->of_node, "allwinner,port-priorities");
	if (n <= 0 || n % 2 || n > ARRAY_SIZE(pairs))
		return dev_err_probe(dev, -EINVAL, "bad allwinner,port-priorities\n");
	of_property_read_u32_array(dev->of_node, "allwinner,port-priorities", pairs, n);

	for (i = 0; i < n; i += 2) {
		u32 port = pairs[i], pri = pairs[i + 1];
		void __iomem *reg = base + port * NSI_PORT_STRIDE + NSI_PORT_PRI;

		if (port >= NSI_MAX_PORTS || pri > 3)
			return dev_err_probe(dev, -EINVAL, "bad port %u priority %u\n", port, pri);
		writel((readl(reg) & ~0xf) | pri << 2 | pri, reg);
		dev_dbg(dev, "port %u priority %u\n", port, pri);
	}
	dev_info(dev, "%d port priorities set\n", n / 2);
	return 0;
}

static const struct of_device_id h726_nsi_of_match[] = {
	{ .compatible = "allwinner,sun50i-h726-nsi" },
	{ }
};
MODULE_DEVICE_TABLE(of, h726_nsi_of_match);

static struct platform_driver h726_nsi_driver = {
	.probe = h726_nsi_probe,
	.driver = {
		.name = "sun50i-h726-nsi",
		.of_match_table = h726_nsi_of_match,
		.suppress_bind_attrs = true,
	},
};
builtin_platform_driver(h726_nsi_driver);

MODULE_DESCRIPTION("Allwinner H726 NSI interconnect priorities");
MODULE_LICENSE("GPL");
