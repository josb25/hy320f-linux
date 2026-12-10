/* SPDX-License-Identifier: GPL-2.0-only */
/* Experimental HY320F 1080p SDR video path. Included by h726-afbd.c. */

#define H726_SVP_BASE 0x05000000
#define H726_SVP_STORE_SIZE SZ_16M
#define H726_VIDEO_WIDTH 1920
#define H726_VIDEO_HEIGHT 1080
#define H726_VIDEO_PADDED_HEIGHT 1088

struct h726_svp_reg {
	u32 offset;
	u32 value;
	bool dma;
};

#include "h726-svp-sdr.h"
#include "h726-svp-hdr-reference.h"

/* Save only controls we write; never copy AFBD status/interrupt registers. */
static const u16 h726_video_regs[] = {
	0x000, 0x010, 0x034, 0x040, 0x044, 0x048, 0x04c,
	0x060, 0x064, 0x068, 0x070,
	0x074, 0x078, 0x07c, 0x080, 0x084, 0x088, 0x08c, 0x090,
	0x094, 0x098, 0x09c, 0x0a0, 0x0a4, 0x0a8, 0x0ac, 0x0b0,
	0x0b4, 0x0b8,
};

static const struct {
	u16 offset;
	u32 mask;
} h726_svp_clocks[] = {
	{ 0xdb0, BIT(31) }, { 0xd74, BIT(31) },
	{ 0xd88, BIT(0) }, { 0xdb8, BIT(30) },
};

struct h726_svp {
	void __iomem *regs;
	void __iomem *ccu;
	void *stores;
	dma_addr_t stores_dma;
	u32 *saved;
	u32 clocks[ARRAY_SIZE(h726_svp_clocks)];
	u32 afbd[ARRAY_SIZE(h726_video_regs)];
	struct mutex lock;
	bool active;
	bool histogram_poisoned;
};
