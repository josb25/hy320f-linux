// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "h726-rx-entry.h"

int main(int argc, char **argv)
{
	struct h726_rx_entry_sample s = { 0 };
	struct h726_rx_entry_plan p, before;
	unsigned int v[7];

	if (argc == 8) {
		for (unsigned int i = 0; i < 7; i++) {
			char *end;
			unsigned long n = strtoul(argv[i + 1], &end, 0);

			if (*end || n > 255)
				return 2;
			v[i] = n;
		}
		s.selected = v[2]; s.callback_present = v[3]; s.freq_pending = v[4];
		s.colour_format = v[5]; s.depth = v[6];
		if (h726_rx_plan_entry(v[0], v[1], &s, &p))
			return 1;
		for (unsigned int i = 0; i < p.count; i++)
			printf("%u %u\n", p.steps[i].op, p.steps[i].argument);
		return 0;
	}
	assert(argc == 1);
	memset(&p, 0x5a, sizeof(p)); before = p;
	assert(h726_rx_plan_entry(0, 0, &s, &p) == -EINVAL);
	assert(!memcmp(&p, &before, sizeof(p)));
	s.freq_pending = 2;
	assert(h726_rx_plan_entry(0, 4, &s, &p) == -EINVAL);
	assert(!memcmp(&p, &before, sizeof(p)));
	s.freq_pending = 1;
	for (unsigned int state = 1; state < H726_RX_STATE_COUNT; state++) {
		assert(!h726_rx_plan_entry(state, state, &s, &p));
		assert(!p.count);
	}
	puts("RX entry plans: invalid input preserves output and redundant transitions do nothing");
	return 0;
}
