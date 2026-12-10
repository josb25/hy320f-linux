/* SPDX-License-Identifier: GPL-2.0-only */
/* Bounded completed-message cache; caller serializes all access. No MMIO. */
#ifndef H726_MCU_HISTORY_H
#define H726_MCU_HISTORY_H
#include "h726-rpm.h"
#ifdef __KERNEL__
#include <uapi/linux/h726-hdmi-mcu.h>
#else
#include "h726-hdmi-mcu.h"
#endif
struct h726_mcu_history {
	rpm_u32 count, next, overwritten;
	struct h726_hdmi_mcu_record records[H726_MCU_RECENT_COUNT];
};

static inline int h726_mcu_history_add(struct h726_mcu_history *h,
				       const struct h726_rpm_message *m)
{
	struct h726_hdmi_mcu_record record = { 0 };
	unsigned int i;

	if (!h || !m || m->length > H726_RPM_MAX_PAYLOAD)
		return -EINVAL;
	record.sequence = m->sequence;
	record.type = m->type;
	record.length = m->length;
	for (i = 0; i < m->length; i++)
		record.payload[i] = m->payload[i];
	h->records[h->next] = record;
	h->next = (h->next + 1) % H726_MCU_RECENT_COUNT;
	if (h->count < H726_MCU_RECENT_COUNT)
		h->count++;
	else if (h->overwritten != (rpm_u32)~0U)
		h->overwritten++;
	return 0;
}

static inline void h726_mcu_history_snapshot(const struct h726_mcu_history *h,
					     struct h726_hdmi_mcu_recent *out)
{
	unsigned int i, start;

	out->count = h->count;
	out->overwritten = h->overwritten;
	start = (h->next + H726_MCU_RECENT_COUNT - h->count) % H726_MCU_RECENT_COUNT;
	for (i = 0; i < H726_MCU_RECENT_COUNT; i++) {
		struct h726_hdmi_mcu_record zero = { 0 };

		out->records[i] = i < h->count ?
			h->records[(start + i) % H726_MCU_RECENT_COUNT] : zero;
	}
}
#endif
