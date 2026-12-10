// SPDX-License-Identifier: GPL-2.0-only
/* Experimental initialized-firmware H726 HDMI/MCU transport.
 * Framing and FIFO layout: Allwinner sunxi_arisc_rpm.c / sunxi_amp.c,
 * cross-checked against this board's stock kernel and DTS. This adopts only
 * ARM<->ARISC FIFO 1. It never resets the shared block; its bus clock is
 * held critical by the explicit experimental CCU configuration.
 * A verified owner must keep firmware/clocks alive and relinquish this FIFO.
 */
#include <linux/capability.h>
#include <linux/compat.h>
#include <linux/clk.h>
#include <linux/reset.h>
#include <linux/fs.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/jiffies.h>
#include <linux/kfifo.h>
#include <linux/kref.h>
#include <linux/ktime.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/poll.h>
#include <linux/property.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/unaligned.h>
#include <uapi/linux/h726-hdmi-mcu.h>

#include "h726-rpm.h"
#include "h726-mcu-history.h"

#define ARM_BANK 0x03003000
#define ARISC_BANK 0x03003400
#define READ_ENABLE 0x20
#define READ_STATUS 0x24
#define FIFO_COUNT 0x64
#define FIFO_DATA 0x74
#define FIFO_IRQ BIT(2)
#define FIFO_DEPTH 8
#define IRQ_BUDGET 64
#define TX_TIMEOUT_US 100000

static bool allow_tx;
module_param(allow_tx, bool, 0444);
MODULE_PARM_DESC(allow_tx, "Permit supervised HDMI query transmission (default off)");
static bool allow_control;
module_param(allow_control, bool, 0444);
MODULE_PARM_DESC(allow_control, "Also permit supervised HPD/EDID commands (default off)");

struct h726_mcu {
	struct miscdevice misc;
	struct kref refs;
	struct mutex tx_lock;
	struct mutex read_lock;
	spinlock_t rx_lock;
	wait_queue_head_t wait;
	DECLARE_KFIFO_PTR(queue, struct h726_hdmi_mcu_frame);
	struct h726_rpm_rx rx;
	struct h726_mcu_history history;
	struct h726_hdmi_mcu_stats stats;
	void __iomem *arm;
	void __iomem *arisc;
	unsigned long rx_deadline;
	u8 sequence;
	bool dead;
	bool rx_fault;
	bool tx_poisoned;
	int irq;
};

static void h726_mcu_release(struct kref *ref)
{
	struct h726_mcu *m = container_of(ref, struct h726_mcu, refs);

	kfifo_free(&m->queue);
	kfree(m);
}

static irqreturn_t h726_mcu_irq(int irq, void *data)
{
	struct h726_mcu *m = data;
	struct h726_hdmi_mcu_frame frame;
	u32 count;
	unsigned int budget = IRQ_BUDGET;
	bool wake = false;
	int ret;

	if (READ_ONCE(m->dead) ||
	    !(readl(m->arm + READ_ENABLE) & readl(m->arm + READ_STATUS) & FIFO_IRQ))
		return IRQ_NONE;
	spin_lock(&m->rx_lock);
	while (budget--) {
		count = readl(m->arm + FIFO_COUNT);
		if (!count)
			break;
		if (count > FIFO_DEPTH) {
			WRITE_ONCE(m->rx_fault, true);
			m->stats.rx_bad++;
			writel(readl(m->arm + READ_ENABLE) & ~FIFO_IRQ,
			       m->arm + READ_ENABLE);
			wake = true;
			break;
		}
		if (m->rx.phase != H726_RPM_IDLE &&
		    time_after(jiffies, m->rx_deadline)) {
			h726_rpm_reset(&m->rx);
			m->stats.rx_expired++;
		}
		ret = h726_rpm_receive(&m->rx, readl(m->arm + FIFO_DATA));
		m->rx_deadline = jiffies + msecs_to_jiffies(1000);
		if (ret < 0) {
			m->stats.rx_bad++;
			continue;
		}
		if (ret != 1)
			continue;
		/* Stock forwards every type to its MCU callback. Preserve the
		 * wire metadata separately; a type is not an HDMI reply verdict.
		 */
		h726_mcu_history_add(&m->history, &m->rx.message);
		memset(&frame, 0, sizeof(frame));
		frame.length = cpu_to_le32(m->rx.message.length);
		memcpy(frame.payload, m->rx.message.payload, m->rx.message.length);
		m->stats.rx_frames++;
		if (!kfifo_in(&m->queue, &frame, 1))
			m->stats.rx_dropped++;
		wake = true;
	}
	/* Do not acknowledge another channel, or a FIFO we have not drained. */
	if (!m->rx_fault && !readl(m->arm + FIFO_COUNT))
		writel(FIFO_IRQ, m->arm + READ_STATUS);
	spin_unlock(&m->rx_lock);
	if (wake)
		wake_up_interruptible(&m->wait);
	return IRQ_HANDLED;
}

static int h726_mcu_open(struct inode *inode, struct file *file)
{
	struct h726_mcu *m = container_of(file->private_data, struct h726_mcu, misc);
	int ret = 0;

	mutex_lock(&m->tx_lock);
	if (m->dead) {
		ret = -ENODEV;
	} else {
		kref_get(&m->refs);
		file->private_data = m;
		ret = stream_open(inode, file);
	}
	mutex_unlock(&m->tx_lock);
	return ret;
}

static int h726_mcu_close(struct inode *inode, struct file *file)
{
	struct h726_mcu *m = file->private_data;

	kref_put(&m->refs, h726_mcu_release);
	return 0;
}

static ssize_t h726_mcu_read(struct file *file, char __user *buf,
			     size_t size, loff_t *offset)
{
	struct h726_mcu *m = file->private_data;
	struct h726_hdmi_mcu_frame frame;
	unsigned long flags;
	int ret;

	if (size < sizeof(frame))
		return -EMSGSIZE;
	if (file->f_flags & O_NONBLOCK) {
		if (!mutex_trylock(&m->read_lock))
			return -EAGAIN;
	} else if (mutex_lock_interruptible(&m->read_lock)) {
		return -ERESTARTSYS;
	}
	for (;;) {
		if (READ_ONCE(m->dead) || READ_ONCE(m->rx_fault)) {
			ret = READ_ONCE(m->dead) ? -ENODEV : -EIO;
			break;
		}
		spin_lock_irqsave(&m->rx_lock, flags);
		ret = kfifo_out(&m->queue, &frame, 1);
		spin_unlock_irqrestore(&m->rx_lock, flags);
		if (ret) {
			ret = copy_to_user(buf, &frame, sizeof(frame)) ? -EFAULT : sizeof(frame);
			break;
		}
		if (file->f_flags & O_NONBLOCK) {
			ret = -EAGAIN;
			break;
		}
		ret = wait_event_interruptible(m->wait, READ_ONCE(m->dead) ||
			READ_ONCE(m->rx_fault) || !kfifo_is_empty(&m->queue));
		if (ret)
			break;
	}
	mutex_unlock(&m->read_lock);
	return ret;
}

static __poll_t h726_mcu_poll(struct file *file, poll_table *wait)
{
	struct h726_mcu *m = file->private_data;
	__poll_t mask = 0;

	poll_wait(file, &m->wait, wait);
	if (READ_ONCE(m->dead))
		return EPOLLHUP | EPOLLERR;
	if (READ_ONCE(m->rx_fault))
		return EPOLLERR;
	if (!kfifo_is_empty(&m->queue))
		mask |= EPOLLIN | EPOLLRDNORM;
	return mask;
}

static int h726_mcu_validate(const struct h726_hdmi_mcu_frame *f)
{
	unsigned int length = le32_to_cpu(f->length);

	if (length < 2 || length > sizeof(f->payload) ||
	    memchr_inv(f->payload + length, 0, sizeof(f->payload) - length))
		return -EINVAL;
	return h726_hdmi_command(f->payload, length, allow_control);
}

static int h726_mcu_transmit(struct h726_mcu *m, const struct h726_hdmi_mcu_frame *f)
{
	u32 words[H726_RPM_MAX_WORDS], count;
	ktime_t deadline = ktime_add_us(ktime_get(), TX_TIMEOUT_US);
	unsigned long flags;
	s64 left;
	int n, i, ret = 0;

	if (m->dead)
		return -ENODEV;
	if (m->tx_poisoned || READ_ONCE(m->rx_fault))
		return -EIO;
	n = h726_rpm_encode(m->sequence, 0, f->payload, le32_to_cpu(f->length),
			    words, ARRAY_SIZE(words));
	if (n < 0)
		return n;
	for (i = 0; i < n; i++) {
		left = ktime_us_delta(deadline, ktime_get());
		if (left <= 0) {
			ret = -ETIMEDOUT;
			break;
		}
		ret = readl_poll_timeout(m->arisc + FIFO_COUNT, count,
					count != FIFO_DEPTH, 50, left);
		if (!ret && count > FIFO_DEPTH)
			ret = -EIO;
		if (ret)
			break;
		writel(words[i], m->arisc + FIFO_DATA);
	}
	/* A partially sent frame cannot safely be retried or followed by a new
	 * header without a verified peer recovery. Latch this transport closed.
	 */
	if (ret && i)
		WRITE_ONCE(m->tx_poisoned, true);
	spin_lock_irqsave(&m->rx_lock, flags);
	if (ret)
		m->stats.tx_errors++;
	else
		m->stats.tx_frames++;
	spin_unlock_irqrestore(&m->rx_lock, flags);
	if (!ret)
		m->sequence++;
	return ret;
}

static long h726_mcu_ioctl(struct file *file, unsigned int command, unsigned long arg)
{
	struct h726_mcu *m = file->private_data;
	struct h726_hdmi_mcu_frame frame;
	struct h726_hdmi_mcu_stats stats;
	void __user *user = (void __user *)arg;
	unsigned long flags;
	int ret;

	if (command == H726_HDMI_MCU_RECENT) {
		struct h726_hdmi_mcu_recent *recent;

		if (!(file->f_mode & FMODE_READ))
			return -EBADF;
		recent = kzalloc(sizeof(*recent), GFP_KERNEL);
		if (!recent)
			return -ENOMEM;
		spin_lock_irqsave(&m->rx_lock, flags);
		h726_mcu_history_snapshot(&m->history, recent);
		spin_unlock_irqrestore(&m->rx_lock, flags);
		ret = copy_to_user(user, recent, sizeof(*recent)) ? -EFAULT : 0;
		kfree(recent);
		return ret;
	}
	if (command == H726_HDMI_MCU_STATS) {
		spin_lock_irqsave(&m->rx_lock, flags);
		stats = m->stats;
		spin_unlock_irqrestore(&m->rx_lock, flags);
		stats.flags = (READ_ONCE(m->dead) ? H726_MCU_DEAD : 0) |
			(allow_tx ? H726_MCU_TX_ALLOWED : 0) |
			(allow_control ? H726_MCU_CONTROL_ALLOWED : 0) |
			(READ_ONCE(m->tx_poisoned) ? H726_MCU_TX_POISONED : 0) |
			(READ_ONCE(m->rx_fault) ? H726_MCU_RX_FAULT : 0);
		return copy_to_user(user, &stats, sizeof(stats)) ? -EFAULT : 0;
	}
	if (command != H726_HDMI_MCU_SEND)
		return -ENOTTY;
	if (!allow_tx || !capable(CAP_SYS_RAWIO))
		return -EPERM;
	if (!(file->f_mode & FMODE_WRITE))
		return -EBADF;
	if (copy_from_user(&frame, user, sizeof(frame)))
		return -EFAULT;
	ret = h726_mcu_validate(&frame);
	if (ret)
		return ret;
	if (mutex_lock_interruptible(&m->tx_lock))
		return -ERESTARTSYS;
	ret = h726_mcu_transmit(m, &frame);
	mutex_unlock(&m->tx_lock);
	return ret;
}

static const struct file_operations h726_mcu_fops = {
	.owner = THIS_MODULE,
	.open = h726_mcu_open,
	.release = h726_mcu_close,
	.read = h726_mcu_read,
	.poll = h726_mcu_poll,
	.unlocked_ioctl = h726_mcu_ioctl,
	.compat_ioctl = compat_ptr_ioctl,
};

static bool h726_mcu_resource(struct platform_device *pdev, const char *name,
			      resource_size_t address)
{
	struct resource *r = platform_get_resource_byname(pdev, IORESOURCE_MEM, name);

	return r && r->start == address && resource_size(r) == 0x400;
}

static int h726_mcu_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct h726_mcu *m;
	struct clk *clk;
	struct reset_control *reset;
	int ret;

	/* Nothing touches shared MMIO until an explicit, verified handoff.
	 * Neither a disabled node nor absence of another driver proves this.
	 */
	if (!of_machine_is_compatible("magcubic,hy320f") ||
	    !device_property_read_bool(dev, "allwinner,firmware-initialized") ||
	    !device_property_read_bool(dev, "allwinner,exclusive-channel"))
		return dev_err_probe(dev, -EOPNOTSUPP, "verified firmware/FIFO handoff required\n");
	if (!h726_mcu_resource(pdev, "arm", ARM_BANK) ||
	    !h726_mcu_resource(pdev, "arisc", ARISC_BANK))
		return -EINVAL;
	clk = devm_clk_get_enabled(dev, NULL);
	if (IS_ERR(clk))
		return dev_err_probe(dev, PTR_ERR(clk), "mailbox bus clock unavailable\n");
	reset = devm_reset_control_get_shared(dev, NULL);
	if (IS_ERR(reset))
		return dev_err_probe(dev, PTR_ERR(reset), "mailbox reset status unavailable\n");
	ret = reset_control_status(reset);
	if (ret)
		return dev_err_probe(dev, ret < 0 ? ret : -EOPNOTSUPP,
				     "firmware must leave mailbox out of reset\n");
	m = kzalloc(sizeof(*m), GFP_KERNEL);
	if (!m)
		return -ENOMEM;
	kref_init(&m->refs);
	mutex_init(&m->tx_lock);
	mutex_init(&m->read_lock);
	spin_lock_init(&m->rx_lock);
	init_waitqueue_head(&m->wait);
	ret = kfifo_alloc(&m->queue, 32, GFP_KERNEL);
	if (ret)
		goto put;
	m->arm = devm_platform_ioremap_resource_byname(pdev, "arm");
	if (IS_ERR(m->arm)) {
		ret = PTR_ERR(m->arm);
		goto put;
	}
	m->arisc = devm_platform_ioremap_resource_byname(pdev, "arisc");
	if (IS_ERR(m->arisc)) {
		ret = PTR_ERR(m->arisc);
		goto put;
	}
	dev_info(dev, "handoff rx-enable=%#x rx-pending=%#x rx-count=%u tx-count=%u\n",
		 readl(m->arm + READ_ENABLE), readl(m->arm + READ_STATUS),
		 readl(m->arm + FIFO_COUNT), readl(m->arisc + FIFO_COUNT));
	/* Never take over an IRQ source already enabled by another owner. */
	if ((readl(m->arm + READ_ENABLE) & FIFO_IRQ) ||
	    readl(m->arm + FIFO_COUNT) > FIFO_DEPTH) {
		ret = -EBUSY;
		goto put;
	}
	m->irq = platform_get_irq(pdev, 0);
	if (m->irq < 0) {
		ret = m->irq;
		goto put;
	}
	ret = devm_request_irq(dev, m->irq, h726_mcu_irq, IRQF_SHARED,
			       dev_name(dev), m);
	if (ret)
		goto put;
	m->misc = (struct miscdevice) {
		.minor = MISC_DYNAMIC_MINOR,
		.name = "h726-hdmi-mcu",
		.fops = &h726_mcu_fops,
		.parent = dev,
		.mode = 0600,
	};
	ret = misc_register(&m->misc);
	if (ret) {
		devm_free_irq(dev, m->irq, m);
		goto put;
	}
	platform_set_drvdata(pdev, m);
	writel(readl(m->arm + READ_ENABLE) | FIFO_IRQ, m->arm + READ_ENABLE);
	dev_info(dev, "initialized-firmware FIFO 1 adopted; tx=%u control=%u\n",
		 allow_tx, allow_control);
	return 0;
put:
	kref_put(&m->refs, h726_mcu_release);
	return ret;
}

static void h726_mcu_quiesce(struct h726_mcu *m)
{
	unsigned long flags;

	mutex_lock(&m->tx_lock);
	spin_lock_irqsave(&m->rx_lock, flags);
	WRITE_ONCE(m->dead, true);
	writel(readl(m->arm + READ_ENABLE) & ~FIFO_IRQ, m->arm + READ_ENABLE);
	spin_unlock_irqrestore(&m->rx_lock, flags);
	mutex_unlock(&m->tx_lock);
	wake_up_interruptible(&m->wait);
}

static void h726_mcu_remove(struct platform_device *pdev)
{
	struct h726_mcu *m = platform_get_drvdata(pdev);

	h726_mcu_quiesce(m);
	misc_deregister(&m->misc);
	devm_free_irq(&pdev->dev, m->irq, m);
	kref_put(&m->refs, h726_mcu_release);
}

static void h726_mcu_shutdown(struct platform_device *pdev)
{
	h726_mcu_quiesce(platform_get_drvdata(pdev));
}

static const struct of_device_id h726_mcu_match[] = {
	{ .compatible = "allwinner,sun50i-h726-hdmi-mcu-handoff" },
	{ }
};
MODULE_DEVICE_TABLE(of, h726_mcu_match);

static struct platform_driver h726_mcu_driver = {
	.probe = h726_mcu_probe,
	.remove = h726_mcu_remove,
	.shutdown = h726_mcu_shutdown,
	.driver = {
		.name = "h726-hdmi-mcu",
		.of_match_table = h726_mcu_match,
	},
};
module_platform_driver(h726_mcu_driver);
MODULE_DESCRIPTION("Experimental H726 initialized-firmware HDMI MCU transport");
MODULE_LICENSE("GPL");
