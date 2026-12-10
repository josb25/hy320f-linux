/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Unconnected MAC/PHY/phase/EQ setup fragments. No MMIO implementation is supplied.
 * All bank ownership must be checked before the first callback. In particular,
 * PHY init touches the separate/shared audio PLL bank in byte-write order.
 * This does not provide complete receiver bring-up or prove safe ownership.
 */
#ifndef H726_RX_SETUP_H
#define H726_RX_SETUP_H
#include "h726-hdmirx-core.h"
#ifdef __KERNEL__
#include <linux/array_size.h>
#else
#ifndef ARRAY_SIZE
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#endif
#endif

enum h726_rx_bank {
	H726_RX_PHY,
	H726_RX_LINK,
	H726_RX_APLL,
	H726_RX_BANKS,
};
#define H726_RX_OWN_ALL 7U

struct h726_rx_setup_op {
	rx_u16 offset;
	rx_u8 bank;
	rx_u8 mask;
	rx_u8 value;
};

struct h726_rx_setup_io {
	void *context;
	unsigned int owned_banks;
	int (*update8)(void *context, unsigned int bank, unsigned int offset,
		       rx_u8 mask, rx_u8 value);
};

#include "h726-rx-setup-data.h"
#define H726_RX_MAC_COUNT ARRAY_SIZE(h726_rx_mac_ops)
#define H726_RX_PHY_COUNT ARRAY_SIZE(h726_rx_phy_ops)
#define H726_RX_STATIC_COUNT (H726_RX_MAC_COUNT + H726_RX_PHY_COUNT + 2)
_Static_assert(H726_RX_STATIC_COUNT <= 64, "receiver fragment count limit");

static inline int h726_rx_apply_ops(const struct h726_rx_setup_io *io,
				    const struct h726_rx_setup_op *ops,
				    unsigned int count)
{
	unsigned int i, limit;
	int ret;

	if (!io || !io->update8 || (!ops && count) || count > 256 ||
	    (io->owned_banks & ~H726_RX_OWN_ALL))
		return -EINVAL;
	/* Validate the complete operation list before any externally visible I/O. */
	for (i = 0; i < count; i++) {
		if (ops[i].bank >= H726_RX_BANKS || !ops[i].mask ||
		    (ops[i].value & ~ops[i].mask))
			return -EINVAL;
		limit = ops[i].bank == H726_RX_APLL ? 0x100 : 0x2000;
		if (ops[i].offset >= limit)
			return -ERANGE;
		if (!(io->owned_banks & (1U << ops[i].bank)))
			return -EACCES;
	}
	for (i = 0; i < count; i++) {
		ret = io->update8(io->context, ops[i].bank, ops[i].offset,
				  ops[i].mask, ops[i].value);
		if (ret)
			return ret;
	}
	return 0;
}

static inline int h726_rx_apply_static_setup(const struct h726_rx_setup_io *io,
					    unsigned int mode, unsigned int average)
{
	struct h726_rx_setup_op ops[H726_RX_STATIC_COUNT];
	unsigned int n = 0, i;

	if (mode > 3 || average > 63)
		return -EINVAL;
	for (i = 0; i < H726_RX_MAC_COUNT; i++)
		ops[n++] = h726_rx_mac_ops[i];
	for (i = 0; i < H726_RX_PHY_COUNT; i++)
		ops[n++] = h726_rx_phy_ops[i];
	ops[n++] = (struct h726_rx_setup_op) { 0x9b8, H726_RX_PHY, 7, mode };
	ops[n++] = (struct h726_rx_setup_op) { 0x9b7, H726_RX_PHY, 255, average };
	return h726_rx_apply_ops(io, ops, n);
}

/*
 * Four 10-bit coefficients, in the caller's selected profile order. No board
 * AB/C profile is selected here. This preserves the native latch pulses and
 * optional auto-EQ setup, but supplies no runtime calibration/state machine.
 */
static inline int h726_rx_apply_eq_setup(const struct h726_rx_setup_io *io,
					const rx_u16 coefficient[4],
					unsigned int auto_eq)
{
	static const struct h726_rx_setup_op prefix[] = {
		{ 0x8fc, H726_RX_PHY, 0x20, 0x20 },
		{ 0x9b5, H726_RX_PHY, 0x73, 0x63 },
		{ 0x9b4, H726_RX_PHY, 0xb4, 0xb4 },
		{ 0x9b1, H726_RX_PHY, 0x03, 0x02 },
		{ 0x9b1, H726_RX_PHY, 0x1c, 0x00 },
	};
	static const struct h726_rx_setup_op suffix[] = {
		{ 0x9bb, H726_RX_PHY, 0xff, 0xff },
		{ 0x8f2, H726_RX_PHY, 0x3c, 0x28 },
		{ 0x9b1, H726_RX_PHY, 0x60, 0x60 },
		{ 0x9b2, H726_RX_PHY, 0x78, 0x20 },
		{ 0x9b1, H726_RX_PHY, 0x1c, 0x00 },
		{ 0x9b5, H726_RX_PHY, 0x10, 0x00 },
		{ 0x9b1, H726_RX_PHY, 0x1c, 0x08 },
		{ 0x8f2, H726_RX_PHY, 0x01, 0x00 },
		{ 0x8f2, H726_RX_PHY, 0x01, 0x01 },
	};
	struct h726_rx_setup_op ops[ARRAY_SIZE(prefix) + ARRAY_SIZE(suffix) + 25];
	unsigned int n = 0, i;

	if (!coefficient || auto_eq > 1)
		return -EINVAL;
	for (i = 0; i < 4; i++)
		if (coefficient[i] > 1023)
			return -ERANGE;
	for (i = 0; i < ARRAY_SIZE(prefix); i++)
		ops[n++] = prefix[i];
	for (i = 0; i < 4; i++) {
		ops[n++] = (struct h726_rx_setup_op) { 0x9b2, H726_RX_PHY, 0x78, i << 5 };
		ops[n++] = (struct h726_rx_setup_op) {
			0x9b3, H726_RX_PHY, 0xff, coefficient[i] & 0xff
		};
		ops[n++] = (struct h726_rx_setup_op) {
			0x9b4, H726_RX_PHY, 0x03, coefficient[i] >> 8
		};
		ops[n++] = (struct h726_rx_setup_op) { 0x9b1, H726_RX_PHY, 0x1c, 0x0c };
		ops[n++] = (struct h726_rx_setup_op) { 0x9b1, H726_RX_PHY, 0x1c, 0x00 };
	}
	for (i = 0; i < ARRAY_SIZE(suffix); i++)
		ops[n++] = suffix[i];
	if (auto_eq) {
		ops[n++] = (struct h726_rx_setup_op) { 0x9b5, H726_RX_PHY, 0x10, 0x10 };
		ops[n++] = (struct h726_rx_setup_op) { 0x9b1, H726_RX_PHY, 0x1c, 0x00 };
		ops[n++] = (struct h726_rx_setup_op) { 0x9b1, H726_RX_PHY, 0x1c, 0x04 };
	}
	ops[n++] = (struct h726_rx_setup_op) { 0x8fc, H726_RX_PHY, 0x10, 0x00 };
	ops[n++] = (struct h726_rx_setup_op) { 0x8fc, H726_RX_PHY, 0x10, 0x10 };
	return h726_rx_apply_ops(io, ops, n);
}

#endif
