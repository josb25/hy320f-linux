/* SPDX-License-Identifier: GPL-2.0-only */
/* H726/TV303 receiver status, decoded from this unit's lib_dp_hdmirx.
 * No register access or writes here. Status/geometry were compared with
 * stock RGB12 snapshots on 2026-11-12. Live 8-bit observer remains untested;
 * fixtures verify arithmetic and reject unsupported/no-signal captures.
 */
#ifndef H726_HDMIRX_CORE_H
#define H726_HDMIRX_CORE_H

#ifdef __KERNEL__
#include <linux/types.h>
#include <linux/errno.h>
typedef u8 rx_u8;
typedef u16 rx_u16;
typedef u32 rx_u32;
typedef u64 rx_u64;
#else
#include <stdint.h>
#include <errno.h>
typedef uint8_t rx_u8;
typedef uint16_t rx_u16;
typedef uint32_t rx_u32;
typedef uint64_t rx_u64;
#endif

#define H726_RX_LINK_SIZE 0x400
#define H726_RX_PHY_STATUS 0x9ab

struct h726_rx_snapshot {
	rx_u8 link[H726_RX_LINK_SIZE];
	rx_u8 phy_status;
};

struct h726_rx_timing {
	rx_u64 tmds_hz;
	rx_u16 htotal, vtotal, width, height;
	rx_u16 hsync, vsync, hde_start, vde_start;
	rx_u16 hfront, hback, vfront, vback;
	rx_u8 interlaced, hpositive, vpositive, deep_color;
};

static inline rx_u16 h726_rx_be16(const rx_u8 *v)
{
	return ((rx_u16)v[0] << 8) | v[1];
}

static inline rx_u32 h726_rx_le32(const rx_u8 *v)
{
	return (rx_u32)v[0] | ((rx_u32)v[1] << 8) |
	       ((rx_u32)v[2] << 16) | ((rx_u32)v[3] << 24);
}

static inline int h726_rx_present(const struct h726_rx_snapshot *s,
				 unsigned int port)
{
	if (port > 2)
		return -EINVAL;
	return !!(s->link[0x37a] & (1U << port));
}

static inline int h726_rx_locked(const struct h726_rx_snapshot *s)
{
	/* Stock helper 0xed90: LINK[1].5 && PHY[0x9ab].2. */
	return !!(s->link[1] & 0x20) && !!(s->phy_status & 4);
}

static inline int h726_rx_decode(const struct h726_rx_snapshot *s,
				unsigned int port, struct h726_rx_timing *t)
{
	rx_u32 counter = h726_rx_le32(s->link + 0xca);
	unsigned int exponent = s->link[0xc9] & 0x1f;
	rx_u16 hde_end;
	int present = h726_rx_present(s, port);

	if (present < 0)
		return present;
	if (!present || !h726_rx_locked(s) || !counter)
		return -ENOLINK;
	/* The stock routine uses a 32-bit 200 << exponent before its 64-bit
	 * multiply. Reject the overflowing encodings instead of wrapping.
	 */
	if (exponent > 24)
		return -ERANGE;
	t->tmds_hz = (((rx_u64)200 << exponent) * 1000000) / counter;
	t->htotal = h726_rx_be16(s->link + 0x28);
	t->width = h726_rx_be16(s->link + 0x2a);
	t->vtotal = h726_rx_be16(s->link + 0x34);
	t->height = h726_rx_be16(s->link + 0x36);
	t->hsync = h726_rx_be16(s->link + 0x30);
	t->vsync = h726_rx_be16(s->link + 0x3c);
	t->interlaced = s->link[0xa1] & 1;
	t->hpositive = !!(s->link[0xa1] & 4);
	t->vpositive = !!(s->link[0xa1] & 8);
	t->deep_color = (s->link[0x111] >> 4) & 0xf;
	/* No second-field timing or deep-colour pixel/TMDS conversion is
	 * inferred. These modes need an actual stock capture first.
	 */
	if (t->interlaced || (t->deep_color >= 5 && t->deep_color <= 7))
		return -EOPNOTSUPP;
	if (t->tmds_hz < 10000000 || t->tmds_hz > 600000000 ||
	    !t->width || !t->height || t->htotal <= t->width ||
	    t->vtotal <= t->height || !t->hsync || !t->vsync)
		return -ERANGE;
	hde_end = h726_rx_be16(s->link + 0x2e);
	t->hde_start = h726_rx_be16(s->link + 0x2c);
	if (t->hde_start < hde_end)
		return -ERANGE;
	t->hde_start -= hde_end;
	t->vde_start = h726_rx_be16(s->link + 0x3e);
	if ((rx_u32)t->vde_start + t->vsync > 0xffff)
		return -ERANGE;
	t->vde_start += t->vsync;
	if (t->hde_start < t->hsync || t->vde_start < t->vsync ||
	    (rx_u32)t->hde_start + t->width >= t->htotal ||
	    (rx_u32)t->vde_start + t->height >= t->vtotal)
		return -ERANGE;
	t->hback = t->hde_start - t->hsync;
	t->hfront = t->htotal - t->hde_start - t->width;
	t->vback = t->vde_start - t->vsync;
	t->vfront = t->vtotal - t->vde_start - t->height;
	return 0;
}

#endif
