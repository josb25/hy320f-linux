/* SPDX-License-Identifier: GPL-2.0-only */
/* Unconnected native state-entry plans. No hardware executor is supplied. */
#ifndef H726_RX_ENTRY_H
#define H726_RX_ENTRY_H
#include "h726-rx-state.h"

enum h726_rx_entry_op {
	H726_RX_ENTRY_VRR_DISABLE = 1,
	H726_RX_ENTRY_DDC_HDCP_RESET,
	H726_RX_ENTRY_IRQ,
	H726_RX_ENTRY_AEC,
	H726_RX_ENTRY_AUDIO_APLL_DOWN,
	H726_RX_ENTRY_NOTIFY_LOSS,
	H726_RX_ENTRY_STATE,
	H726_RX_ENTRY_DDC_HDCP_RELEASE,
	H726_RX_ENTRY_TMDS_RESET,
	H726_RX_ENTRY_AUDIO_PD_RESET,
	H726_RX_ENTRY_TMDS_RELEASE,
	H726_RX_ENTRY_IDCLK_TOGGLE,
	H726_RX_ENTRY_CLEAR_FREQ_PENDING,
	H726_RX_ENTRY_TMDS_FREQ_DETECT,
	H726_RX_ENTRY_SYNC_ENABLE,
	H726_RX_ENTRY_OUTPUT_CHANNEL,
	H726_RX_ENTRY_NOTIFY_SIGNAL,
};

struct h726_rx_entry_sample {
	rx_u8 selected, callback_present, freq_pending;
	rx_u32 colour_format, depth;
};

struct h726_rx_entry_step {
	rx_u8 op, argument;
};

struct h726_rx_entry_plan {
	rx_u8 count;
	struct h726_rx_entry_step steps[8];
};

static inline void h726_rx_entry_add(struct h726_rx_entry_plan *p,
				     unsigned int op, unsigned int argument)
{
	p->steps[p->count++] = (struct h726_rx_entry_step) { op, argument };
}

/* Preserves notification/state-commit order. DDC/HDCP and shared audio/reset
 * operations are explicit unresolved dependencies, never implicit no-ops.
 * Caller must preflight the WHOLE plan's ownership/support before execution.
 */
static inline int h726_rx_plan_entry(enum h726_rx_state state,
				      enum h726_rx_state next,
				      const struct h726_rx_entry_sample *s,
				      struct h726_rx_entry_plan *out)
{
	struct h726_rx_entry_plan p = { 0 };
	unsigned int channel;

	if (!s || !out || (unsigned int)state >= H726_RX_STATE_COUNT ||
	    next < H726_RX_SLEEP || next >= H726_RX_STATE_COUNT ||
	    (s->selected | s->callback_present | s->freq_pending) > 1)
		return -EINVAL;
	if (next == state)
		goto done;
	switch (next) {
	case H726_RX_SLEEP:
		h726_rx_entry_add(&p, H726_RX_ENTRY_VRR_DISABLE, 0);
		h726_rx_entry_add(&p, H726_RX_ENTRY_DDC_HDCP_RESET, 0);
		h726_rx_entry_add(&p, H726_RX_ENTRY_IRQ, 0);
		h726_rx_entry_add(&p, H726_RX_ENTRY_AEC, 0);
		if (s->selected) {
			h726_rx_entry_add(&p, H726_RX_ENTRY_AUDIO_APLL_DOWN, 0);
			if (state >= H726_RX_IDLE) {
				/* Native code clears signal status even without callback. */
				h726_rx_entry_add(&p, H726_RX_ENTRY_NOTIFY_LOSS,
						  s->callback_present);
			}
		}
		break;
	case H726_RX_IDLE:
		h726_rx_entry_add(&p, H726_RX_ENTRY_DDC_HDCP_RELEASE, 0);
		h726_rx_entry_add(&p, H726_RX_ENTRY_TMDS_RESET, 0);
		h726_rx_entry_add(&p, H726_RX_ENTRY_AEC, 1);
		if (s->selected)
			h726_rx_entry_add(&p, H726_RX_ENTRY_AUDIO_PD_RESET, 0);
		break;
	case H726_RX_ACTIVE:
		h726_rx_entry_add(&p, H726_RX_ENTRY_IRQ, 1);
		break;
	case H726_RX_RUNNING:
		h726_rx_entry_add(&p, H726_RX_ENTRY_TMDS_RELEASE, 0);
		h726_rx_entry_add(&p, H726_RX_ENTRY_IDCLK_TOGGLE, 0);
		if (s->freq_pending) {
			h726_rx_entry_add(&p, H726_RX_ENTRY_CLEAR_FREQ_PENDING, 0);
			h726_rx_entry_add(&p, H726_RX_ENTRY_TMDS_FREQ_DETECT, 0);
		}
		break;
	case H726_RX_STABLE:
		/* Stock commits state before enabling sync and notifying consumers. */
		h726_rx_entry_add(&p, H726_RX_ENTRY_STATE, next);
		h726_rx_entry_add(&p, H726_RX_ENTRY_SYNC_ENABLE, 1);
		channel = s->colour_format >= 9 && s->colour_format <= 11 &&
			  s->depth == 5;
		h726_rx_entry_add(&p, H726_RX_ENTRY_OUTPUT_CHANNEL, channel);
		if (s->callback_present)
			h726_rx_entry_add(&p, H726_RX_ENTRY_NOTIFY_SIGNAL, 0);
		goto done;
	default:
		return -EINVAL;
	}
	h726_rx_entry_add(&p, H726_RX_ENTRY_STATE, next);
done:
	*out = p;
	return 0;
}
#endif
