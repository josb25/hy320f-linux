// SPDX-License-Identifier: GPL-2.0
/*
 * Development helper for HDMI audio capture tests (docs/hdmi-audio.md):
 * one 64 KiB DMA buffer, its physical address and contents in debugfs
 * (audcap/phys, audcap/buf). The test script programs the TV audio bridge
 * itself. Not a driver.
 *
 * The bridge takes 24 address bits plus phys[31:28] (0x06404390), so bits
 * 27:24 must be zero. CMA and the page allocator rarely hand out such
 * blocks, so this claims a fixed range at the start of a fitting 256 MiB
 * window (migrating what is there) and maps it for the device; reads sync
 * the CPU caches first.
 */
#include <linux/debugfs.h>
#include <linux/dma-mapping.h>
#include <linux/fs.h>
#include <linux/gfp.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/slab.h>

#define AUDCAP_ORDER	4
#define AUDCAP_SIZE	(PAGE_SIZE << AUDCAP_ORDER)

static struct platform_device *pdev;
static struct dentry *dir;
static struct page *page;
static dma_addr_t dma;
static u64 phys;

static bool audcap_fits(phys_addr_t p)
{
	return !(p >> 32) && !(p & 0x0f000000) &&
	       !((p + AUDCAP_SIZE - 1) & 0x0f000000);
}

static ssize_t audcap_buf_read(struct file *f, char __user *ubuf, size_t n,
			       loff_t *pos)
{
	dma_sync_single_for_cpu(&pdev->dev, dma, AUDCAP_SIZE, DMA_FROM_DEVICE);
	return simple_read_from_buffer(ubuf, n, pos, page_address(page),
				       AUDCAP_SIZE);
}

static const struct file_operations audcap_buf_fops = {
	.owner	= THIS_MODULE,
	.read	= audcap_buf_read,
	.llseek	= default_llseek,
};

static const unsigned long audcap_cand[] = {
	0x50000000, 0x60000000, 0x70000000, 0x40f00000,
};

static int __init audcap_init(void)
{
	unsigned long pfn, nr = AUDCAP_SIZE >> PAGE_SHIFT;
	int i, ret = -EBUSY;

	pdev = platform_device_register_simple("audcap-buf", -1, NULL, 0);
	if (IS_ERR(pdev))
		return PTR_ERR(pdev);
	ret = dma_coerce_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(32));
	if (ret)
		goto err;

	page = NULL;
	for (i = 0; i < ARRAY_SIZE(audcap_cand); i++) {
		pfn = PHYS_PFN(audcap_cand[i]);
		if (!pfn_valid(pfn))
			continue;
		ret = alloc_contig_range(pfn, pfn + nr, ACR_FLAGS_NONE,
					 GFP_KERNEL | __GFP_NOWARN);
		if (ret)
			ret = alloc_contig_range(pfn, pfn + nr, ACR_FLAGS_CMA,
						 GFP_KERNEL | __GFP_NOWARN);
		pr_info("audcap: %#lx: %d\n", audcap_cand[i], ret);
		if (!ret) {
			page = pfn_to_page(pfn);
			break;
		}
	}
	if (!page) {
		ret = -ENOMEM;
		goto err;
	}
	/* 0xa5 fill: the test tells untouched bytes from written silence */
	memset(page_address(page), 0xa5, AUDCAP_SIZE);

	dma = dma_map_page(&pdev->dev, page, 0, AUDCAP_SIZE, DMA_FROM_DEVICE);
	if (dma_mapping_error(&pdev->dev, dma)) {
		ret = -EIO;
		goto err_page;
	}
	if (dma != page_to_phys(page) || !audcap_fits(dma)) {
		dma_unmap_page(&pdev->dev, dma, AUDCAP_SIZE, DMA_FROM_DEVICE);
		ret = -EIO;
		goto err_page;
	}
	phys = dma;
	dir = debugfs_create_dir("audcap", NULL);
	debugfs_create_x64("phys", 0400, dir, &phys);
	debugfs_create_file("buf", 0400, dir, NULL, &audcap_buf_fops);
	dev_info(&pdev->dev, "buffer at %pad\n", &dma);
	return 0;

err_page:
	free_contig_range(page_to_pfn(page), nr);
err:
	platform_device_unregister(pdev);
	return ret;
}

static void __exit audcap_exit(void)
{
	debugfs_remove_recursive(dir);
	dma_unmap_page(&pdev->dev, dma, AUDCAP_SIZE, DMA_FROM_DEVICE);
	free_contig_range(page_to_pfn(page), AUDCAP_SIZE >> PAGE_SHIFT);
	platform_device_unregister(pdev);
}

module_init(audcap_init);
module_exit(audcap_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("HY320F HDMI audio capture test buffer");
