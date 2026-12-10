// SPDX-License-Identifier: GPL-2.0-only
/* Passive H726 HDMI receiver observer for supervised handoff experiments.
 * Does not initialize PHY/DDC, publish EDID, assert HPD, capture or route video.
 * A separate verified owner must keep the receiver powered and configured.
 */
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/property.h>
#include <media/v4l2-device.h>
#include <media/v4l2-subdev.h>

#include "h726-hdmirx-core.h"

struct h726_rx {
	struct v4l2_device v4l2;
	struct v4l2_subdev sd;
	struct media_pad pad;
	struct mutex lock;
	struct h726_rx_snapshot samples[2];
	void __iomem *link;
	void __iomem *phy;
	u32 port;
	bool disconnected;
};

static struct h726_rx *to_rx(struct v4l2_subdev *sd)
{
	return container_of(sd, struct h726_rx, sd);
}

static void h726_rx_snapshot(struct h726_rx *rx, struct h726_rx_snapshot *s)
{
	unsigned int offset;

	memset(s, 0, sizeof(*s));
	/* Byte accesses match ldrb in the stock _dp_reg_r8 at 0x2230.
	 * Do not sweep packet FIFOs, interrupt registers, or HDCP material.
	 */
	s->link[1] = readb(rx->link + 1);
	for (offset = 0x28; offset <= 0x3f; offset++)
		s->link[offset] = readb(rx->link + offset);
	for (offset = 0xc9; offset <= 0xcd; offset++)
		s->link[offset] = readb(rx->link + offset);
	s->link[0xa1] = readb(rx->link + 0xa1);
	s->link[0x111] = readb(rx->link + 0x111);
	s->link[0x37a] = readb(rx->link + 0x37a);
	s->phy_status = readb(rx->phy + H726_RX_PHY_STATUS);
}

static int h726_rx_input_status(struct v4l2_subdev *sd, u32 *status)
{
	struct h726_rx *rx = to_rx(sd);
	u8 present;
	int ret = 0;

	mutex_lock(&rx->lock);
	if (rx->disconnected) {
		ret = -ENODEV;
		goto out;
	}
	present = readb(rx->link + 0x37a);
	*status = present & BIT(rx->port) ? 0 : V4L2_IN_ST_NO_SIGNAL;
	if (!*status && (!(readb(rx->link + 1) & BIT(5)) ||
	    !(readb(rx->phy + H726_RX_PHY_STATUS) & BIT(2))))
		*status = V4L2_IN_ST_NO_SYNC;
out:
	mutex_unlock(&rx->lock);
	return ret;
}

static int h726_rx_query_timings(struct v4l2_subdev *sd, unsigned int pad,
				 struct v4l2_dv_timings *timings)
{
	struct h726_rx *rx = to_rx(sd);
	struct h726_rx_snapshot *a = &rx->samples[0], *b = &rx->samples[1];
	struct h726_rx_timing first = { }, second = { };
	struct v4l2_bt_timings *bt = &timings->bt;
	int ret;

	if (pad)
		return -EINVAL;
	mutex_lock(&rx->lock);
	if (rx->disconnected) {
		ret = -ENODEV;
		goto out;
	}
	h726_rx_snapshot(rx, a);
	usleep_range(100, 200);
	h726_rx_snapshot(rx, b);
	ret = h726_rx_decode(a, rx->port, &first);
	if (ret)
		goto out;
	ret = h726_rx_decode(b, rx->port, &second);
	if (ret)
		goto out;
	/* Counter measurements may vary; geometry and sync must be stable. */
	if (first.htotal != second.htotal || first.vtotal != second.vtotal ||
	    first.width != second.width || first.height != second.height ||
	    first.hde_start != second.hde_start || first.vde_start != second.vde_start ||
	    first.hsync != second.hsync || first.vsync != second.vsync ||
	    first.hpositive != second.hpositive || first.vpositive != second.vpositive) {
		ret = -ENOLCK;
		goto out;
	}
	/* First handoff profile is progressive, 8-bit, through 1080p60.
	 * This is not a claim about the receiver's full capabilities.
	 */
	if (second.width > 1920 || second.height > 1080 ||
	    second.tmds_hz > 150000000) {
		ret = -ERANGE;
		goto out;
	}
	memset(timings, 0, sizeof(*timings));
	timings->type = V4L2_DV_BT_656_1120;
	bt->width = second.width;
	bt->height = second.height;
	bt->pixelclock = second.tmds_hz;
	bt->hfrontporch = second.hfront;
	bt->hsync = second.hsync;
	bt->hbackporch = second.hback;
	bt->vfrontporch = second.vfront;
	bt->vsync = second.vsync;
	bt->vbackporch = second.vback;
	if (second.hpositive)
		bt->polarities |= V4L2_DV_HSYNC_POS_POL;
	if (second.vpositive)
		bt->polarities |= V4L2_DV_VSYNC_POS_POL;
out:
	mutex_unlock(&rx->lock);
	return ret;
}

static const struct v4l2_subdev_video_ops h726_rx_video_ops = {
	.g_input_status = h726_rx_input_status,
};

static const struct v4l2_subdev_pad_ops h726_rx_pad_ops = {
	.query_dv_timings = h726_rx_query_timings,
};

static const struct v4l2_subdev_ops h726_rx_ops = {
	.video = &h726_rx_video_ops,
	.pad = &h726_rx_pad_ops,
};

static void h726_rx_release(struct v4l2_device *v4l2)
{
	struct h726_rx *rx = container_of(v4l2, struct h726_rx, v4l2);

	media_entity_cleanup(&rx->sd.entity);
	kfree(rx);
}

static int h726_rx_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct h726_rx *rx;
	u32 port;
	int ret;

	/* No MMIO read is safe until the receiver's actual clock/reset/PHY
	 * sequence is verified. A disabled node alone is not this guarantee.
	 */
	if (!IS_ENABLED(CONFIG_VIDEO_V4L2_SUBDEV_API) ||
	    !of_machine_is_compatible("magcubic,hy320f") ||
	    !device_property_read_bool(dev, "allwinner,receiver-initialized"))
		return dev_err_probe(dev, -EOPNOTSUPP,
				     "requires supervised initialized-receiver handoff\n");
	ret = device_property_read_u32(dev, "allwinner,hdmi-port", &port);
	if (ret || port > 2)
		return dev_err_probe(dev, -EINVAL, "verified port index 0..2 required\n");
	rx = kzalloc(sizeof(*rx), GFP_KERNEL);
	if (!rx)
		return -ENOMEM;
	rx->port = port;
	mutex_init(&rx->lock);
	rx->link = devm_platform_ioremap_resource_byname(pdev, "link");
	if (IS_ERR(rx->link)) {
		ret = PTR_ERR(rx->link);
		goto free;
	}
	rx->phy = devm_platform_ioremap_resource_byname(pdev, "phy");
	if (IS_ERR(rx->phy)) {
		ret = PTR_ERR(rx->phy);
		goto free;
	}
	v4l2_subdev_init(&rx->sd, &h726_rx_ops);
	rx->sd.owner = THIS_MODULE;
	rx->sd.dev = dev;
	rx->sd.flags = V4L2_SUBDEV_FL_HAS_DEVNODE;
	strscpy(rx->sd.name, "h726-hdmirx-observer", sizeof(rx->sd.name));
	rx->sd.entity.function = MEDIA_ENT_F_DV_DECODER;
	rx->pad.flags = MEDIA_PAD_FL_SOURCE;
	ret = media_entity_pads_init(&rx->sd.entity, 1, &rx->pad);
	if (ret)
		goto free;
	ret = v4l2_device_register(dev, &rx->v4l2);
	if (ret) {
		media_entity_cleanup(&rx->sd.entity);
		goto free;
	}
	rx->v4l2.release = h726_rx_release;
	ret = v4l2_device_register_subdev(&rx->v4l2, &rx->sd);
	if (ret)
		goto unregister;
	ret = v4l2_device_register_ro_subdev_nodes(&rx->v4l2);
	if (ret)
		goto unregister;
	platform_set_drvdata(pdev, rx);
	dev_info(dev, "passive receiver observer registered; capture/HPD untouched\n");
	return 0;
unregister:
	v4l2_device_unregister(&rx->v4l2);
	v4l2_device_put(&rx->v4l2);
	return ret;
free:
	kfree(rx);
	return ret;
}

static void h726_rx_remove(struct platform_device *pdev)
{
	struct h726_rx *rx = platform_get_drvdata(pdev);

	mutex_lock(&rx->lock);
	rx->disconnected = true;
	mutex_unlock(&rx->lock);
	v4l2_device_unregister(&rx->v4l2);
	/* Video-node references keep state alive until the last close. */
	v4l2_device_put(&rx->v4l2);
}

static const struct of_device_id h726_rx_of_match[] = {
	{ .compatible = "allwinner,sun50i-h726-hdmirx-observer" },
	{ }
};
MODULE_DEVICE_TABLE(of, h726_rx_of_match);

static struct platform_driver h726_rx_driver = {
	.probe = h726_rx_probe,
	.remove = h726_rx_remove,
	.driver = {
		.name = "h726-hdmirx-observer",
		.of_match_table = h726_rx_of_match,
	},
};
module_platform_driver(h726_rx_driver);

MODULE_DESCRIPTION("Passive Allwinner H726 HDMI receiver handoff observer");
MODULE_LICENSE("GPL");
