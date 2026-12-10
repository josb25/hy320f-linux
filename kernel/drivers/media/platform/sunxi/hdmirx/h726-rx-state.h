/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Unconnected receiver decision policy recovered from the saved stock task.
 * No MMIO, clocks, scheduling, callbacks or output enable implementation.
 * State-entry bodies, IRQ handling and audio/metadata actions remain external.
 */
#ifndef H726_RX_STATE_H
#define H726_RX_STATE_H
#include "h726-hdmirx-core.h"

enum h726_rx_state {
	H726_RX_INITIAL,
	H726_RX_SLEEP,
	H726_RX_IDLE,
	H726_RX_ACTIVE,
	H726_RX_RUNNING,
	H726_RX_STABLE,
	H726_RX_STATE_COUNT,
};

/* Entry actions 1..5 share their destination state's numeric value. */
enum h726_rx_action {
	H726_RX_ENTER_SLEEP = H726_RX_SLEEP,
	H726_RX_ENTER_IDLE = H726_RX_IDLE,
	H726_RX_ENTER_ACTIVE = H726_RX_ACTIVE,
	H726_RX_ENTER_RUNNING = H726_RX_RUNNING,
	H726_RX_ENTER_STABLE = H726_RX_STABLE,
	H726_RX_RESET_AUDIO,
	H726_RX_PROCESS_IRQ,
	H726_RX_MONITOR_AUDIO,
	H726_RX_MONITOR_METADATA,
	H726_RX_NOTIFY_LOSS,
	H726_RX_SCDC_RESET,
	H726_RX_CHECK_STABILITY,
};

struct h726_rx_state_sample {
	rx_u8 selected;
	rx_u8 present;
	rx_u8 signal;
	rx_u8 cdr;
	rx_u8 stable;
};

struct h726_rx_state_plan {
	enum h726_rx_state next;
	rx_u8 count;
	rx_u8 action[4];
};

static inline void h726_rx_plan_enter(struct h726_rx_state_plan *plan,
				     enum h726_rx_state next)
{
	plan->next = next;
	plan->action[plan->count++] = next;
}

/* Evaluate only after a valid, owned receiver sample. A plan does not execute
 * actions or commit state. The caller must handle failures and retirement.
 */
static inline int h726_rx_plan_link(enum h726_rx_state state,
				     const struct h726_rx_state_sample *s,
				     struct h726_rx_state_plan *out)
{
	struct h726_rx_state_plan p = { .next = state };

	if (!s || !out || (unsigned int)state >= H726_RX_STATE_COUNT ||
	    (s->selected | s->present | s->signal | s->cdr | s->stable) > 1)
		return -EINVAL;
	if (!s->selected)
		goto done;
	if (!s->present)
		p.action[p.count++] = H726_RX_SCDC_RESET;
	switch (state) {
	case H726_RX_INITIAL:
		h726_rx_plan_enter(&p, H726_RX_SLEEP);
		break;
	case H726_RX_SLEEP:
		if (s->present)
			h726_rx_plan_enter(&p, H726_RX_IDLE);
		break;
	case H726_RX_IDLE:
		if (!s->present)
			h726_rx_plan_enter(&p, H726_RX_SLEEP);
		else if (s->signal)
			h726_rx_plan_enter(&p, H726_RX_ACTIVE);
		break;
	case H726_RX_ACTIVE:
		if (!s->present)
			h726_rx_plan_enter(&p, H726_RX_SLEEP);
		else if (!s->signal)
			h726_rx_plan_enter(&p, H726_RX_IDLE);
		else if (s->cdr)
			h726_rx_plan_enter(&p, H726_RX_RUNNING);
		break;
	case H726_RX_RUNNING:
	case H726_RX_STABLE:
		if (!s->present) {
			p.action[p.count++] = H726_RX_RESET_AUDIO;
			h726_rx_plan_enter(&p, H726_RX_SLEEP);
		} else if (!s->signal) {
			p.action[p.count++] = H726_RX_RESET_AUDIO;
			h726_rx_plan_enter(&p, H726_RX_IDLE);
			p.action[p.count++] = H726_RX_NOTIFY_LOSS;
		} else if (!s->cdr) {
			p.action[p.count++] = H726_RX_RESET_AUDIO;
			h726_rx_plan_enter(&p, H726_RX_ACTIVE);
		} else {
			p.action[p.count++] = H726_RX_PROCESS_IRQ;
			p.action[p.count++] = H726_RX_CHECK_STABILITY;
		}
		break;
	default:
		return -EINVAL;
	}
done:
	*out = p;
	return 0;
}

/* IRQ processing may alter the metadata used by the stability check. Call
 * this only after processing IRQs and obtaining a fresh stability result.
 * This split avoids deciding from stale pre-IRQ metadata.
 */
static inline int h726_rx_plan_after_irq(enum h726_rx_state state,
				       rx_u8 stable,
				       struct h726_rx_state_plan *out)
{
	struct h726_rx_state_plan p = { .next = state };

	if (!out || stable > 1 ||
	    (state != H726_RX_RUNNING && state != H726_RX_STABLE))
		return -EINVAL;
	if (state == H726_RX_RUNNING && stable)
		h726_rx_plan_enter(&p, H726_RX_STABLE);
	else if (state == H726_RX_STABLE && !stable)
		h726_rx_plan_enter(&p, H726_RX_RUNNING);
	else if (state == H726_RX_STABLE) {
		p.action[p.count++] = H726_RX_MONITOR_AUDIO;
		p.action[p.count++] = H726_RX_MONITOR_METADATA;
	}
	*out = p;
	return 0;
}

/* Offline reference composition for native-code comparison. A hardware
 * dispatcher must use the split functions and resample after IRQ handling.
 */
static inline int h726_rx_model_state(enum h726_rx_state state,
				      const struct h726_rx_state_sample *s,
				      struct h726_rx_state_plan *out)
{
	struct h726_rx_state_plan link, after;
	unsigned int i;
	int ret;

	if (!out)
		return -EINVAL;
	ret = h726_rx_plan_link(state, s, &link);
	if (ret)
		return ret;
	if (link.count && link.action[link.count - 1] == H726_RX_CHECK_STABILITY) {
		link.count--;
		ret = h726_rx_plan_after_irq(state, s->stable, &after);
		if (ret)
			return ret;
		for (i = 0; i < after.count; i++)
			link.action[link.count++] = after.action[i];
		link.next = after.next;
	}
	*out = link;
	return 0;
}

/* Native code compares a signed 32-bit millisecond delta with 300. Express
 * this with unsigned arithmetic to avoid implementation-defined conversion.
 * The caller supplies elapsed time since the last timing/metadata change.
 */
static inline int h726_rx_timing_stable(rx_u32 elapsed_ms, rx_u32 status,
				       rx_u8 changed)
{
	return !changed && status >= 2 && elapsed_ms >= 300 &&
	       elapsed_ms <= 0x7fffffffU;
}

#endif
