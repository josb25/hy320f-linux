/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Unconnected HDR histogram reader, recovered from stock set_histogram_data.
 * Callbacks must provide powered, serialized ownership of meter and histogram.
 * No real MMIO implementation, clock control or adaptive tone mapper here.
 */
#ifndef H726_HDR_HIST_H
#define H726_HDR_HIST_H
#ifdef __KERNEL__
#include <linux/types.h>
#include <linux/errno.h>
typedef u8 hdr_u8;
typedef u16 hdr_u16;
typedef u32 hdr_u32;
typedef u64 hdr_u64;
#else
#include <stdint.h>
#include <errno.h>
typedef uint8_t hdr_u8;
typedef uint16_t hdr_u16;
typedef uint32_t hdr_u32;
typedef uint64_t hdr_u64;
#endif

struct h726_hdr_histogram {
	hdr_u16 height, y_start, width, x_start, max_code;
	hdr_u8 scene_change;
	hdr_u32 bins[256];
};

struct h726_hdr_hist_reader {
	void *context;
	hdr_u8 meter_owned, histogram_owned, poisoned;
	int (*read32)(void *context, hdr_u32 address, hdr_u32 *value);
	int (*update32)(void *context, hdr_u32 address, hdr_u32 mask, hdr_u32 value);
};

#define H726_HDR_METER_CONTROL 0x05040014U
#define H726_HDR_HIST_FREEZE 0x8000U

static inline int h726_hdr_read_histogram(struct h726_hdr_hist_reader *io,
					 struct h726_hdr_histogram *out)
{
	struct h726_hdr_histogram sample = { 0 };
	hdr_u32 value;
	unsigned int i;
	int ret, release;

	if (!io || !out || !io->read32 || !io->update32 ||
	    io->meter_owned > 1 || io->histogram_owned > 1 || io->poisoned > 1)
		return -EINVAL;
	if (io->poisoned)
		return -EIO;
	if (!io->meter_owned || !io->histogram_owned)
		return -EACCES;
	ret = io->read32(io->context, H726_HDR_METER_CONTROL, &value);
	if (ret)
		return ret;
	/* An already-frozen meter may belong to another reader. */
	if (value & H726_HDR_HIST_FREEZE)
		return -EBUSY;
	ret = io->update32(io->context, H726_HDR_METER_CONTROL,
			   H726_HDR_HIST_FREEZE, H726_HDR_HIST_FREEZE);
	if (ret)
		goto release;
	ret = io->read32(io->context, 0x0504011c, &value);
	if (ret)
		goto release;
	sample.height = value >> 16;
	ret = io->read32(io->context, 0x0504011c, &value);
	if (ret)
		goto release;
	sample.y_start = value;
	ret = io->read32(io->context, 0x05040120, &value);
	if (ret)
		goto release;
	sample.width = value >> 16;
	ret = io->read32(io->context, 0x05040120, &value);
	if (ret)
		goto release;
	sample.x_start = value;
	ret = io->read32(io->context, 0x05040180, &value);
	if (ret)
		goto release;
	sample.max_code = (value >> 16) & 0x3ff;
	ret = io->read32(io->context, 0x050401c0, &value);
	if (ret)
		goto release;
	sample.scene_change = (value >> 13) & 1;
	for (i = 0; i < 256; i++) {
		ret = io->read32(io->context, 0x05080000 + 4 * i, &value);
		if (ret)
			goto release;
		sample.bins[i] = value & 0x7fffff;
	}
release:
	/* A failed write may have taken effect: attempt release even then. */
	release = io->update32(io->context, H726_HDR_METER_CONTROL,
			       H726_HDR_HIST_FREEZE, 0);
	if (release) {
		io->poisoned = 1;
		return release;
	}
	if (ret)
		return ret;
	*out = sample;
	return 0;
}

/* Conservative qualification for future adaptive processing. The actual
 * meter sampling/count relationship still needs a coherent hardware capture.
 */
static inline int h726_hdr_qualify_histogram(const struct h726_hdr_histogram *h,
					    unsigned int width,
					    unsigned int height)
{
	hdr_u64 total = 0;
	unsigned int i;

	if (!h || !width || !height || width > 8192 || height > 8192)
		return -EINVAL;
	if (h->width != width || h->height != height || h->scene_change > 1)
		return -EAGAIN;
	for (i = 0; i < 256; i++) {
		if (h->bins[i] > 0x7fffff)
			return -EINVAL;
		total += h->bins[i];
	}
	return total && total == (hdr_u64)width * height ? 0 : -EAGAIN;
}

#endif
