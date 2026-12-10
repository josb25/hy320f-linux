/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Unconnected receiver IRQ sampler. No MMIO implementation or IRQ request.
 * Status reads and acknowledgement writes preserve stock helper ordering.
 * Returned event bits retain native numeric values; consumers are incomplete.
 */
#ifndef H726_RX_IRQ_H
#define H726_RX_IRQ_H
#include "h726-rx-setup.h"

struct h726_rx_irq_io {
	void *context;
	unsigned int owned_banks;
	rx_u8 exclusive_irq;
	int (*read8)(void *context, unsigned int offset, rx_u8 *value);
	int (*write8)(void *context, unsigned int offset, rx_u8 value);
	int (*update8)(void *context, unsigned int offset, rx_u8 mask, rx_u8 value);
};

static inline int h726_rx_sample_irq(const struct h726_rx_irq_io *io,
				     rx_u32 *events)
{
	rx_u32 result = 0;
	rx_u8 summary, a, b, c, unused;
	int ret;

	if (!io || !events || !io->read8 || !io->write8 || !io->update8 ||
	    (io->owned_banks & ~H726_RX_OWN_ALL) || io->exclusive_irq > 1)
		return -EINVAL;
	if (!(io->owned_banks & (1U << H726_RX_LINK)) || !io->exclusive_irq)
		return -EACCES;
	ret = io->read8(io->context, 0x005, &summary);
	if (ret)
		return ret;
	if (summary & 0x80) {
		ret = io->read8(io->context, 0x017, &a);
		if (ret)
			return ret;
		ret = io->write8(io->context, 0x017, a);
		if (ret)
			return ret;
		if (a & 1) {
			ret = io->update8(io->context, 0x016, 1, 0);
			if (ret)
				return ret;
			result |= 1U << 4;
		}
	}
	if (summary & 1) {
		ret = io->read8(io->context, 0x007, &a);
		if (ret)
			return ret;
		ret = io->write8(io->context, 0x007, a);
		if (ret)
			return ret;
		/* The native routine performs this read even though it discards it. */
		ret = io->read8(io->context, 0x0a9, &unused);
		if (ret)
			return ret;
		result |= ((a >> 3) & 4) | (a & 8) | ((a & 2) << 5) |
			  ((a & 4) << 3);
	}
	if (summary & 4) {
		ret = io->read8(io->context, 0x019, &a);
		if (ret)
			return ret;
		ret = io->write8(io->context, 0x019, a);
		if (ret)
			return ret;
		ret = io->read8(io->context, 0x00e, &b);
		if (ret)
			return ret;
		ret = io->write8(io->context, 0x00e, b);
		if (ret)
			return ret;
		ret = io->read8(io->context, 0x00f, &c);
		if (ret)
			return ret;
		ret = io->write8(io->context, 0x00f, c);
		if (ret)
			return ret;
		result |= ((a & 0x20) << 3) | ((b & 1) << 9) |
			  ((b & 0x80) << 9) | ((c & 5) << 9) |
			  ((c & 2) << 11) | ((c & 8) << 10);
	}
	if (summary & 8) {
		ret = io->read8(io->context, 0x011, &a);
		if (ret)
			return ret;
		ret = io->write8(io->context, 0x011, a);
		if (ret)
			return ret;
		result |= ((a & 0x40) << 11) | ((a & 0x0c) << 16) |
			  ((a & 1) << 23);
	}
	if (summary & 0x10) {
		ret = io->read8(io->context, 0x013, &a);
		if (ret)
			return ret;
		ret = io->write8(io->context, 0x013, 0x16);
		if (ret)
			return ret;
		ret = io->read8(io->context, 0x013, &b);
		if (ret)
			return ret;
		ret = io->write8(io->context, 0x013, 0x21);
		if (ret)
			return ret;
		result |= ((rx_u32)(a & 6) << 19) | ((rx_u32)(a & 0x10) << 18) |
			  ((rx_u32)(b & 0x20) << 21);
		ret = io->read8(io->context, 0x422, &c);
		if (ret)
			return ret;
		if (!(c & 1)) {
			ret = io->read8(io->context, 0x013, &a);
			if (ret)
				return ret;
			ret = io->write8(io->context, 0x013, 1);
			if (ret)
				return ret;
			result |= (rx_u32)(a & 1) << 27;
		}
	}
	/* Errors may follow acknowledgement writes; no rollback is implied. */
	*events = result;
	return 0;
}

#endif
