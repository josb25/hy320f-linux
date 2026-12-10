// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "h726-rx-irq.h"

struct fake {
	rx_u8 input[12];
	rx_u8 memory[0x2000];
	unsigned int read13, calls;
	int fail_at, print;
};
static struct fake fake;

static int begin(struct fake *f)
{
	return (int)f->calls++ == f->fail_at ? -EIO : 0;
}

static int read8(void *context, unsigned int offset, rx_u8 *value)
{
	struct fake *f = context;
	unsigned int index;
	int ret = begin(f);

	if (ret)
		return ret;
	switch (offset) {
	case 0x005: index = 0; break;
	case 0x017: index = 1; break;
	case 0x007: index = 2; break;
	case 0x0a9: index = 3; break;
	case 0x019: index = 4; break;
	case 0x00e: index = 5; break;
	case 0x00f: index = 6; break;
	case 0x011: index = 7; break;
	case 0x013:
		if (f->read13 >= 3)
			return -EIO;
		index = f->read13 == 2 ? 11 : 8 + f->read13;
		f->read13++;
		break;
	case 0x422: index = 10; break;
	default: return -EINVAL;
	}
	*value = f->input[index];
	f->memory[offset] = *value;
	if (f->print)
		printf("R 1 %x %x\n", offset, *value);
	return 0;
}

static int write8(void *context, unsigned int offset, rx_u8 value)
{
	struct fake *f = context;
	int ret = begin(f);

	if (ret)
		return ret;
	assert(offset < sizeof(f->memory));
	if (f->print)
		printf("W 1 %x ff %x\n", offset, value);
	f->memory[offset] = value;
	if (f->print)
		printf("D %x %x\n", offset, value);
	return 0;
}

static int update8(void *context, unsigned int offset, rx_u8 mask, rx_u8 value)
{
	struct fake *f = context;
	int ret = begin(f);

	if (ret)
		return ret;
	assert(offset < sizeof(f->memory));
	if (f->print)
		printf("U 1 %x %x %x\n", offset, mask, value);
	f->memory[offset] = (f->memory[offset] & ~mask) | value;
	if (f->print)
		printf("D %x %x\n", offset, f->memory[offset]);
	return 0;
}

int main(int argc, char **argv)
{
	struct h726_rx_irq_io io = { &fake, 1U << H726_RX_LINK, 1, read8, write8, update8 };
	rx_u32 events = 0xdeadbeef;
	unsigned int calls;

	fake.fail_at = -1;
	if (argc == 14) {
		for (unsigned int i = 0; i < 13; i++) {
			char *end;
			unsigned long value = strtoul(argv[i + 1], &end, 0);

			if (*end || value > 255)
				return 2;
			if (i < 12)
				fake.input[i] = value;
			else
				memset(fake.memory, value, sizeof(fake.memory));
		}
		fake.print = 1;
		if (h726_rx_sample_irq(&io, &events))
			return 1;
		printf("E %x\n", events);
		return 0;
	}
	assert(argc == 1);
	io.exclusive_irq = 0;
	assert(h726_rx_sample_irq(&io, &events) == -EACCES && !fake.calls);
	io.exclusive_irq = 1;
	io.owned_banks = 0;
	assert(h726_rx_sample_irq(&io, &events) == -EACCES && !fake.calls);
	io.owned_banks = H726_RX_OWN_ALL;
	assert(h726_rx_sample_irq(NULL, &events) == -EINVAL && !fake.calls);
	assert(h726_rx_sample_irq(&io, NULL) == -EINVAL && !fake.calls);
	io.exclusive_irq = 2;
	assert(h726_rx_sample_irq(&io, &events) == -EINVAL && !fake.calls);
	io.exclusive_irq = 1;
	memset(fake.input, 0xff, sizeof(fake.input));
	/* Force all groups and the third status read to cover every callback. */
	fake.input[10] = 0;
	assert(!h726_rx_sample_irq(&io, &events));
	assert(fake.read13 == 3);
	calls = fake.calls;
	for (unsigned int i = 0; i < calls; i++) {
		fake.calls = 0;
		fake.read13 = 0;
		fake.fail_at = i;
		events = 0xdeadbeef;
		assert(h726_rx_sample_irq(&io, &events) == -EIO);
		assert(fake.calls == i + 1 && events == 0xdeadbeef);
	}
	printf("Receiver IRQ sampler: ownership preflight and error stop at all %u I/O steps passed\n", calls);
	return 0;
}
