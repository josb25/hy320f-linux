/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2020, allwinnertech.
 * Copyright (c) 2020-2021, The Linux Foundation.
 * Wire layout verified against stock sunxi_arisc_rpm_send and Allwinner BSP.
 * Pure framing only: no MMIO, allocation, locks, or firmware side effects.
 */
#ifndef H726_RPM_H
#define H726_RPM_H
#ifdef __KERNEL__
#include <linux/types.h>
#include <linux/errno.h>
typedef u8 rpm_u8;
typedef u32 rpm_u32;
#else
#include <stdint.h>
#include <errno.h>
typedef uint8_t rpm_u8;
typedef uint32_t rpm_u32;
#endif

#define H726_RPM_MAX_PAYLOAD 128
#define H726_RPM_MAX_WORDS ((8 + H726_RPM_MAX_PAYLOAD) / 4)
#define H726_RPM_MAGIC 0xa5

struct h726_rpm_message {
	rpm_u8 sequence;
	rpm_u8 type;
	rpm_u8 length;
	rpm_u8 payload[H726_RPM_MAX_PAYLOAD];
};

enum h726_rpm_phase {
	H726_RPM_IDLE,
	H726_RPM_RESERVED,
	H726_RPM_PAYLOAD,
	H726_RPM_DROP,
};

struct h726_rpm_rx {
	struct h726_rpm_message message;
	enum h726_rpm_phase phase;
	unsigned int received;
	unsigned int drop_words;
};

static inline void h726_rpm_reset(struct h726_rpm_rx *rx)
{
	rx->phase = H726_RPM_IDLE;
	rx->received = 0;
	rx->drop_words = 0;
}

/* Return 1 for a complete message, 0 for more data, or a negative error.
 * Invalid lengths consume their bounded advertised frame before resync,
 * so an A5 byte inside rejected payload cannot become a new header.
 * The caller copies a completed message before the next word arrives.
 */
static inline int h726_rpm_receive(struct h726_rpm_rx *rx, rpm_u32 word)
{
	unsigned int i;

	switch (rx->phase) {
	case H726_RPM_IDLE:
		if ((word & 0xff) != H726_RPM_MAGIC)
			return -EBADMSG;
		rx->message.sequence = (word >> 8) & 0xff;
		rx->message.type = (word >> 16) & 0xff;
		rx->message.length = word >> 24;
		rx->received = 0;
		rx->phase = H726_RPM_RESERVED;
		return rx->message.length > H726_RPM_MAX_PAYLOAD ? -EMSGSIZE : 0;
	case H726_RPM_RESERVED:
		if (rx->message.length > H726_RPM_MAX_PAYLOAD) {
			rx->drop_words = (rx->message.length + 3) / 4;
			rx->phase = H726_RPM_DROP;
			return 0;
		}
		if (!rx->message.length) {
			h726_rpm_reset(rx);
			return 1;
		}
		rx->phase = H726_RPM_PAYLOAD;
		return 0;
	case H726_RPM_PAYLOAD:
		for (i = 0; i < 4 && rx->received < rx->message.length; i++)
			rx->message.payload[rx->received++] = word >> (8 * i);
		if (rx->received == rx->message.length) {
			h726_rpm_reset(rx);
			return 1;
		}
		return 0;
	case H726_RPM_DROP:
		if (!--rx->drop_words)
			h726_rpm_reset(rx);
		return 0;
	}
	h726_rpm_reset(rx);
	return -EBADMSG;
}

/* HDMI command subset only. No power, GPIO, CEC or general MCU commands. */
static inline int h726_hdmi_command(const rpm_u8 *data, unsigned int length,
				   int controls)
{
	unsigned int command;

	if (length < 2 || length > H726_RPM_MAX_PAYLOAD)
		return -EINVAL;
	command = data[0] | ((unsigned int)data[1] << 8);
	if (command == 0x0315)
		return length == 3 && data[2] <= 2 ? 0 : -EINVAL;
	if (!controls)
		return -EPERM;
	if (command == 0x0211)
		return length == 4 && data[2] <= 2 && data[3] <= 1 ? 0 : -EINVAL;
	if (command == 0x0111)
		return length == 67 && data[2] < 12 ? 0 : -EINVAL;
	return -EOPNOTSUPP;
}

/* Zero-padded little-endian FIFO words. Capacity includes both header words. */
static inline int h726_rpm_encode(rpm_u8 sequence, rpm_u8 type,
				 const rpm_u8 *data, unsigned int length,
				 rpm_u32 *words, unsigned int capacity)
{
	unsigned int count = 2 + (length + 3) / 4;
	unsigned int i;

	if (length > H726_RPM_MAX_PAYLOAD || (!data && length))
		return -EMSGSIZE;
	if (capacity < count)
		return -ENOSPC;
	for (i = 0; i < count; i++)
		words[i] = 0;
	words[0] = H726_RPM_MAGIC | ((rpm_u32)sequence << 8) |
		   ((rpm_u32)type << 16) | ((rpm_u32)length << 24);
	for (i = 0; i < length; i++)
		words[2 + i / 4] |= (rpm_u32)data[i] << (8 * (i % 4));
	return count;
}
#endif
