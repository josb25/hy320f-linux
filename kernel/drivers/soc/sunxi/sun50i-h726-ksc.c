// SPDX-License-Identifier: GPL-2.0
/*
 * Allwinner H726 KSC (Keystone Correction, 0x05900000) driver.
 *
 * The stock bootloader leaves the KSC running online in mode 0 with its YUV
 * frame banks configured and the warp disabled. This driver exposes
 * /dev/hy320f-ksc so userspace (hy320f-keystone) can atomically upload a new
 * warp LUT into double-buffered DMA-coherent memory and commit it on the next
 * frame without touching /dev/mem or hardcoded carve-out addresses.
 */
#include <linux/dma-mapping.h>
#include <linux/fs.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/uaccess.h>
#include <uapi/linux/h726-ksc.h>

#define KSC_PANEL_W		1920U
#define KSC_PANEL_H		1080U

#define R_CTRL			0x04
#define R_COMMIT		0x10
#define R_UPDATE		0x14
#define R_STRIDE		0x34
#define R_GRID_X		0x48
#define R_GRID_Y		0x4c
#define R_LUT			0x84
#define R_FILTER		0x94
#define R_LUT_TAIL		0x9c
#define R_PQ0			0xc0
#define R_PQ1			0xcc

#define CTRL_WARP		BIT(28)
#define COMMIT_BIT		BIT(8)
#define UPDATE_BIT		BIT(4)
#define COMMIT_TIMEOUT_US	100000U

struct h726_ksc {
	struct device *dev;
	void __iomem *base;
	struct miscdevice misc;
	struct mutex lock;
	void *bank_cpu[2];
	dma_addr_t bank_dma[2];
};

static void ksc_rmw(struct h726_ksc *ksc, u32 off, u32 clear, u32 set)
{
	u32 val = readl(ksc->base + off);

	writel((val & ~clear) | set, ksc->base + off);
}

static int ksc_wait_commit(struct h726_ksc *ksc)
{
	u32 val;

	return readl_poll_timeout(ksc->base + R_COMMIT, val,
				  !(val & COMMIT_BIT), 2000, COMMIT_TIMEOUT_US);
}

static int ksc_apply(struct h726_ksc *ksc, const struct h726_ksc_apply *req)
{
	int ret;

	if (req->enable > 1)
		return -EINVAL;

	if (req->enable) {
		if (!req->stride || req->stride > 0xfff)
			return -EINVAL;
		if (req->x0 >= KSC_PANEL_W || req->x1 >= KSC_PANEL_W || req->x0 > req->x1)
			return -EINVAL;
		if (req->y0 >= KSC_PANEL_H || req->y1 >= KSC_PANEL_H || req->y0 > req->y1)
			return -EINVAL;
		if (!req->lut_ptr || req->lut_size > H726_KSC_LUT_MAX_SIZE)
			return -EINVAL;
		if (req->filter_offset & (H726_KSC_PAGE_SIZE - 1))
			return -EINVAL;
		if (req->filter_offset > req->lut_size ||
		    req->lut_size - req->filter_offset < 2 * H726_KSC_PAGE_SIZE)
			return -EINVAL;
	}

	mutex_lock(&ksc->lock);

	ret = ksc_wait_commit(ksc);
	if (ret) {
		dev_warn(ksc->dev, "previous commit did not clear\n");
		goto out;
	}

	if (!req->enable) {
		ksc_rmw(ksc, R_CTRL, CTRL_WARP, 0);
		ksc_rmw(ksc, R_UPDATE, 0, UPDATE_BIT);
		ksc_rmw(ksc, R_STRIDE, 0xfff, 0);
		writel(0, ksc->base + R_LUT);
		writel(0, ksc->base + R_FILTER);
		writel(0, ksc->base + R_LUT_TAIL);
		writel((KSC_PANEL_W - 1) << 16, ksc->base + R_GRID_X);
		writel((KSC_PANEL_H - 1) << 16, ksc->base + R_GRID_Y);
		writel(0, ksc->base + R_PQ0);
		writel(0x100, ksc->base + R_PQ1);
	} else {
		u32 cur_lut = readl(ksc->base + R_LUT);
		unsigned int bank = (cur_lut == (u32)ksc->bank_dma[0]) ? 1 : 0;
		u32 phys = (u32)ksc->bank_dma[bank];

		if (copy_from_user(ksc->bank_cpu[bank],
				   u64_to_user_ptr(req->lut_ptr),
				   req->lut_size)) {
			ret = -EFAULT;
			goto out;
		}
		dma_wmb();

		ksc_rmw(ksc, R_CTRL, 0, CTRL_WARP);
		ksc_rmw(ksc, R_UPDATE, 0, UPDATE_BIT);
		ksc_rmw(ksc, R_STRIDE, 0xfff, req->stride & 0xfff);
		writel(phys, ksc->base + R_LUT);
		writel(phys + req->filter_offset, ksc->base + R_FILTER);
		writel(phys + req->filter_offset + H726_KSC_PAGE_SIZE,
		       ksc->base + R_LUT_TAIL);
		writel((req->x1 << 16) | req->x0, ksc->base + R_GRID_X);
		writel((req->y1 << 16) | req->y0, ksc->base + R_GRID_Y);
		writel(0x08020000, ksc->base + R_PQ0);
		writel(0x01ff0200, ksc->base + R_PQ1);
	}

	ksc_rmw(ksc, R_COMMIT, 0, COMMIT_BIT);
	ret = ksc_wait_commit(ksc);
	if (ret)
		dev_warn(ksc->dev, "commit timed out\n");

out:
	mutex_unlock(&ksc->lock);
	return ret;
}

static long h726_ksc_ioctl(struct file *file, unsigned int cmd,
			   unsigned long arg)
{
	struct h726_ksc *ksc = container_of(file->private_data,
					    struct h726_ksc, misc);
	struct h726_ksc_apply req;

	if (cmd != H726_KSC_IOC_APPLY)
		return -ENOTTY;
	if (copy_from_user(&req, (const void __user *)arg, sizeof(req)))
		return -EFAULT;

	return ksc_apply(ksc, &req);
}

static const struct file_operations h726_ksc_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = h726_ksc_ioctl,
};

static int h726_ksc_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct h726_ksc *ksc;
	int i, ret;

	ksc = devm_kzalloc(dev, sizeof(*ksc), GFP_KERNEL);
	if (!ksc)
		return -ENOMEM;

	ksc->dev = dev;
	mutex_init(&ksc->lock);

	ksc->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(ksc->base))
		return PTR_ERR(ksc->base);

	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (ret)
		return dev_err_probe(dev, ret, "32-bit DMA mask failed\n");

	for (i = 0; i < 2; i++) {
		ksc->bank_cpu[i] = dmam_alloc_coherent(dev,
						       H726_KSC_LUT_MAX_SIZE,
						       &ksc->bank_dma[i],
						       GFP_KERNEL);
		if (!ksc->bank_cpu[i])
			return -ENOMEM;
	}

	ksc->misc.minor = MISC_DYNAMIC_MINOR;
	ksc->misc.name = "hy320f-ksc";
	ksc->misc.fops = &h726_ksc_fops;
	ksc->misc.mode = 0600;

	ret = misc_register(&ksc->misc);
	if (ret)
		return dev_err_probe(dev, ret, "misc_register failed\n");

	platform_set_drvdata(pdev, ksc);
	dev_info(dev, "ready (/dev/hy320f-ksc, LUT banks %pad, %pad)\n",
		 &ksc->bank_dma[0], &ksc->bank_dma[1]);
	return 0;
}

static void h726_ksc_remove(struct platform_device *pdev)
{
	struct h726_ksc *ksc = platform_get_drvdata(pdev);

	misc_deregister(&ksc->misc);
}

static const struct of_device_id h726_ksc_of_match[] = {
	{ .compatible = "allwinner,sun50i-h726-ksc" },
	{ }
};
MODULE_DEVICE_TABLE(of, h726_ksc_of_match);

static struct platform_driver h726_ksc_driver = {
	.probe = h726_ksc_probe,
	.remove = h726_ksc_remove,
	.driver = {
		.name = "sun50i-h726-ksc",
		.of_match_table = h726_ksc_of_match,
	},
};
module_platform_driver(h726_ksc_driver);

MODULE_DESCRIPTION("Allwinner H726 KSC keystone driver");
MODULE_LICENSE("GPL");
