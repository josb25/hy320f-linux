/* SPDX-License-Identifier: GPL-2.0-only */
/* Unconnected stock capture IRQ handshake. No IRQ request, MMIO or DMA. */
#ifndef H726_CAP_IRQ_H
#define H726_CAP_IRQ_H
#include "h726-hdmirx-core.h"

struct h726_cap_irq_result {
	rx_u32 status, enable_sample;
	rx_u8 pending, count, ids[5];
};

struct h726_cap_irq_io {
	void *context;
	rx_u8 exclusive_owner, poisoned;
	int (*read32)(void *context, rx_u32 address, rx_u32 *value);
	int (*write32)(void *context, rx_u32 address, rx_u32 value);
};

/* Reproduce vs-display.ko incap get_sub_interrupt at .text+0x38b0.
 * Ownership includes the powered capture block and every bit acknowledged
 * here. Events retain native IDs 0..4: none is a validated vb2 completion.
 * A partial handshake poisons this adapter; recovery needs an actual owner.
 */
static inline int h726_cap_sample_ack(struct h726_cap_irq_io *io,
				      struct h726_cap_irq_result *out)
{
	struct h726_cap_irq_result result = { 0 };
	rx_u32 a, b, c;
	unsigned int i;
	int ret;

	if (!io || !out || !io->read32 || !io->write32 ||
	    io->exclusive_owner > 1 || io->poisoned > 1)
		return -EINVAL;
	if (io->poisoned)
		return -EIO;
	if (!io->exclusive_owner)
		return -EACCES;
	ret = io->read32(io->context, 0x06940100, &result.status);
	if (ret)
		return ret;
	ret = io->read32(io->context, 0x0694000c, &a);
	if (ret)
		return ret;
	result.enable_sample = a;
	ret = io->read32(io->context, 0x0694000c, &b);
	if (ret)
		return ret;
	ret = io->read32(io->context, 0x0694000c, &c);
	if (ret)
		return ret;
	result.pending = result.status & (a >> 8);
	ret = io->write32(io->context, 0x0694000c,
			 (c & ~0xffU) | (b & (0xffU ^ result.pending)));
	if (ret)
		goto poison;
	ret = io->read32(io->context, 0x0694000c, &a);
	if (ret)
		goto poison;
	ret = io->read32(io->context, 0x0694000c, &b);
	if (ret)
		goto poison;
	ret = io->write32(io->context, 0x0694000c,
			 (b & ~0xffU) | (a & 0xffU) | result.pending);
	if (ret)
		goto poison;
	ret = io->read32(io->context, 0x0694000c, &a);
	if (ret)
		goto poison;
	ret = io->read32(io->context, 0x0694000c, &b);
	if (ret)
		goto poison;
	ret = io->write32(io->context, 0x0694000c,
			 (b & ~0xffU) | (a & (0xffU ^ result.pending)));
	if (ret)
		goto poison;
	for (i = 0; i < 5; i++)
		if (result.pending & (1U << i))
			result.ids[result.count++] = i;
	*out = result;
	return 0;
poison:
	io->poisoned = 1;
	return ret;
}
#endif
