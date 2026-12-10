// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "h726-cap-plan.h"

static unsigned int next(unsigned int *s)
{
	*s = *s * 1664525U + 1013904223U;
	return *s;
}

int main(int argc, char **argv)
{
	struct h726_cap_buffers b = { .count = 3 };
	struct h726_cap_plan p, before;
	unsigned int seed, count;

	if (argc == 3) {
		seed = strtoul(argv[1], NULL, 0);count = strtoul(argv[2], NULL, 0);
		b.count = count;
		for (unsigned int i = 0; i < 9; i++) {
			b.y[i] = next(&seed) & ~15U;
			b.uv[i] = next(&seed) & ~15U;
		}
		if (h726_cap_plan_addresses(&b, &p))
			return 1;
	} else if (argc == 4) {
		if (h726_cap_plan_command(strtoul(argv[1], NULL, 0),
					  strtoul(argv[2], NULL, 0),
					  strtoul(argv[3], NULL, 0), &p))
			return 1;
	} else {
		assert(argc == 1);
		memset(&p, 0x5a, sizeof(p));before = p;
		b.count = 0;
		assert(h726_cap_plan_addresses(&b, &p) == -EINVAL);
		b.count = 10;
		assert(h726_cap_plan_addresses(&b, &p) == -EINVAL);
		b.count = 3;b.uv[2] = 1;
		assert(h726_cap_plan_addresses(&b, &p) == -EINVAL);
		b.uv[2] = 1ULL << 32;
		assert(h726_cap_plan_addresses(&b, &p) == -ERANGE);
		assert(h726_cap_plan_command(4, 0, 0, &p) == -EINVAL);
		assert(h726_cap_plan_command(0, 16, 0, &p) == -EINVAL);
		assert(h726_cap_plan_command(0, 0, 16, &p) == -EINVAL);
		assert(!memcmp(&p, &before, sizeof(p)));
		puts("Capture plans: zero/oversized ring, alignment, address-width and command bounds rejected before output");
		return 0;
	}
	for (unsigned int i = 0; i < p.count; i++)
		printf("%u %u %u\n", p.ops[i].address, p.ops[i].mask, p.ops[i].value);
	return 0;
}
