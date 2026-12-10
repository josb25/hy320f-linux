// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "h726-rx-state.h"

int main(int argc, char **argv)
{
	struct h726_rx_state_sample s = { 1, 1, 1, 1, 1 };
	struct h726_rx_state_plan p;

	if (argc == 5 && !strcmp(argv[1], "stable")) {
		unsigned long value[3];

		for (unsigned int i = 0; i < 3; i++) {
			char *end;

			value[i] = strtoul(argv[i + 2], &end, 0);
			if (*end || value[i] > (i == 2 ? 1UL : 0xffffffffUL))
				return 2;
		}
		printf("%d\n", h726_rx_timing_stable(value[0], value[1], value[2]));
		return 0;
	}
	if (argc == 7) {
		unsigned long value[6];

		for (unsigned int i = 0; i < 6; i++) {
			char *end;

			value[i] = strtoul(argv[i + 1], &end, 0);
			if (*end || value[i] > (i ? 1 : 5))
				return 2;
		}
		s = (struct h726_rx_state_sample) {
			value[1], value[2], value[3], value[4], value[5]
		};
		if (h726_rx_model_state(value[0], &s, &p))
			return 1;
		printf("%u", p.next);
		for (unsigned int i = 0; i < p.count; i++)
			printf(" %u", p.action[i]);
		puts("");
		return 0;
	}
	assert(argc == 1);
	memset(&p, 0x5a, sizeof(p));
	assert(h726_rx_model_state(-1, &s, &p) == -EINVAL);
	assert(p.count == 0x5a);
	assert(h726_rx_model_state(H726_RX_STATE_COUNT, &s, &p) == -EINVAL);
	assert(h726_rx_model_state(H726_RX_SLEEP, NULL, &p) == -EINVAL);
	assert(h726_rx_model_state(H726_RX_SLEEP, &s, NULL) == -EINVAL);
	s.stable = 2;
	assert(h726_rx_model_state(H726_RX_STABLE, &s, &p) == -EINVAL);
	s.stable = 1;
	assert(!h726_rx_plan_link(H726_RX_RUNNING, &s, &p));
	assert(p.next == H726_RX_RUNNING && p.count == 2);
	assert(p.action[0] == H726_RX_PROCESS_IRQ && p.action[1] == H726_RX_CHECK_STABILITY);
	assert(!h726_rx_plan_after_irq(H726_RX_RUNNING, 0, &p));
	assert(p.next == H726_RX_RUNNING && !p.count);
	assert(!h726_rx_plan_after_irq(H726_RX_RUNNING, 1, &p));
	assert(p.next == H726_RX_STABLE && p.count == 1);
	assert(h726_rx_plan_after_irq(H726_RX_INITIAL, 1, &p) == -EINVAL);
	assert(h726_rx_plan_after_irq(H726_RX_RUNNING, 2, &p) == -EINVAL);
	assert(h726_rx_plan_after_irq(H726_RX_RUNNING, 1, NULL) == -EINVAL);
	/* Exhaustive valid inputs also prove the bounded plan's capacity. */
	for (unsigned int state = 0; state < H726_RX_STATE_COUNT; state++)
		for (unsigned int bits = 0; bits < 32; bits++) {
			s = (struct h726_rx_state_sample) {
				bits & 1, (bits >> 1) & 1, (bits >> 2) & 1,
				(bits >> 3) & 1, (bits >> 4) & 1
			};
			assert(!h726_rx_model_state(state, &s, &p));
			assert(p.count <= sizeof(p.action));
			if (!s.selected)
				assert(!p.count && p.next == state);
		}
	assert(!h726_rx_timing_stable(299, 2, 0));
	assert(h726_rx_timing_stable(300, 2, 0));
	assert(!h726_rx_timing_stable(300, 1, 0));
	assert(!h726_rx_timing_stable(300, 2, 1));
	assert(h726_rx_timing_stable(0x7fffffffU, 2, 0));
	assert(!h726_rx_timing_stable(0x80000000U, 2, 0));
	assert(!h726_rx_timing_stable(0xffffffffU, 2, 0));
	puts("Receiver decisions: 192 bounded plans, invalid inputs and stability boundaries passed");
	return 0;
}
