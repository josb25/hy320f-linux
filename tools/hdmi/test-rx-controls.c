// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "h726-rx-controls.h"

struct fake {
	unsigned char memory[3][0x2000];
	unsigned char touched[3][0x2000];
	unsigned int calls;
	int fail_at;
	int print;
};
static struct fake fake;

static int update(void *context, unsigned int bank, unsigned int offset,
		  rx_u8 mask, rx_u8 value)
{
	struct fake *f = context;

	if ((int)f->calls++ == f->fail_at)
		return -EIO;
	if (f->print)
		printf("O %u %x %x %x\n", bank, offset, mask, value);
	f->memory[bank][offset] = (f->memory[bank][offset] & ~mask) | value;
	if (f->print)
		printf("W %u %x %x\n", bank, offset, f->memory[bank][offset]);
	f->touched[bank][offset] = 1;
	return 0;
}

int main(int argc, char **argv)
{
	static const unsigned int max_argument[] = { 2, 0, 1, 1, 0, 0, 0, 1, 1, 1, 1, 0 };
	struct h726_rx_setup_io io = { &fake, H726_RX_OWN_ALL, update };

	fake.fail_at = -1;
	if (argc == 4) {
		unsigned long v[3];

		for (unsigned int i = 0; i < 3; i++) {
			char *end;

			v[i] = strtoul(argv[i + 1], &end, 0);
			if (*end || v[i] > 255)
				return 2;
		}
		memset(fake.memory, v[2], sizeof(fake.memory));
		fake.print = 1;
		if (h726_rx_apply_control(&io, v[0], v[1]))
			return 1;
		for (unsigned int b = 0; b < 3; b++)
			for (unsigned int o = 0; o < 0x2000; o++)
				if (fake.touched[b][o])
					printf("B %u %x %x\n", b, o, fake.memory[b][o]);
		return 0;
	}
	assert(argc == 1);
	assert(!fake.calls);
	assert(h726_rx_apply_control(&io, -1, 0) == -EINVAL && !fake.calls);
	assert(h726_rx_apply_control(&io, H726_RX_CONTROL_COUNT, 0) == -EINVAL && !fake.calls);
	assert(h726_rx_apply_control(&io, H726_RX_CONTROL_PORT_SELECT, 3) == -EINVAL && !fake.calls);
	io.owned_banks = 1 << H726_RX_LINK;
	assert(h726_rx_apply_control(&io, H726_RX_CONTROL_ICG, 1) == -EACCES && !fake.calls);
	io.owned_banks = H726_RX_OWN_ALL;
	for (unsigned int command = 0; command < H726_RX_CONTROL_COUNT; command++)
		for (unsigned int argument = 0; argument < 3; argument++) {
			int ret;

			fake.calls = 0;
			ret = h726_rx_apply_control(&io, command, argument);
			if (argument <= max_argument[command])
				assert(!ret && fake.calls && fake.calls <= 16);
			else
				assert(ret == -EINVAL && !fake.calls);
		}
	fake.calls = 0;
	fake.fail_at = 2;
	assert(h726_rx_apply_control(&io, H726_RX_CONTROL_ICG, 1) == -EIO && fake.calls == 3);
	puts("Receiver controls: argument bounds, all-bank preflight and error stop passed");
	return 0;
}
