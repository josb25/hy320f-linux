/* SPDX-License-Identifier: GPL-2.0-only */
/* Unconnected capture-ring programming model. Does not allocate or start DMA. */
#ifndef H726_CAP_PLAN_H
#define H726_CAP_PLAN_H
#include "h726-hdmirx-core.h"

struct h726_cap_update {
	rx_u32 address, mask, value;
};

struct h726_cap_plan {
	rx_u8 count;
	struct h726_cap_update ops[18];
};

struct h726_cap_buffers {
	unsigned int count;
	rx_u64 y[9], uv[9];
};

/* Input is caller-owned device address, NOT a stock Android IOVA. The caller
 * must separately prove allocation size, pitch, format, IOMMU domain, power,
 * quiescence and retirement. This pure model proves none of those properties.
 */
static inline int h726_cap_plan_addresses(const struct h726_cap_buffers *b,
					  struct h726_cap_plan *out)
{
	static const rx_u16 slots[] = {
		0x8f0, 0x8f4, 0x8f8, 0x8fc, 0x900, 0x904, 0x92c, 0x918, 0x91c,
	};
	struct h726_cap_plan p = { 0 };
	unsigned int i, index;

	if (!b || !out || !b->count || b->count > 9)
		return -EINVAL;
	for (i = 0; i < b->count; i++) {
		if ((b->y[i] | b->uv[i]) & 15)
			return -EINVAL;
		if ((b->y[i] | b->uv[i]) >> 32)
			return -ERANGE;
	}
	for (i = 0; i < 9; i++) {
		index = i < b->count ? i : b->count - 1;
		p.ops[p.count++] = (struct h726_cap_update) {
			0x06940000 + slots[i], 0x0fffffff, b->y[index] >> 4
		};
		p.ops[p.count++] = (struct h726_cap_update) {
			0x06940040 + slots[i], 0x0fffffff, b->uv[index] >> 4
		};
	}
	*out = p;
	return 0;
}

/* Native command fields only: semantic mode/count/slot contracts have not
 * been proven on hardware. In particular this supplies no pin or completion.
 */
static inline int h726_cap_plan_command(unsigned int mode, unsigned int depth,
					unsigned int index,
					struct h726_cap_plan *out)
{
	struct h726_cap_plan p = { .count = 4, .ops = {
		{ 0x069408d0, 0x00000003, mode },
		{ 0x069408d0, 0x00000f00, depth << 8 },
		{ 0x069408d0, 0x0000f000, 0 },
		{ 0x069408d0, 0x000000f0, index << 4 },
	} };

	if (!out || mode > 3 || depth > 15 || index > 15)
		return -EINVAL;
	*out = p;
	return 0;
}
#endif
