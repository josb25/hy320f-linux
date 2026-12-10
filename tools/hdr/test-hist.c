// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "h726-hdr-hist.h"

struct fake {
	hdr_u32 control, bins[256], peak, scene;
	unsigned int calls;
	int fail_at, fail_second, partial_write;
};
static struct fake fake;
static struct h726_hdr_histogram sample, before;

static int begin(struct fake *f)
{
	int call = f->calls++;

	return call == f->fail_at || call == f->fail_second ? -EIO : 0;
}

static int read32(void *context, hdr_u32 address, hdr_u32 *value)
{
	struct fake *f = context;
	int ret = begin(f);

	if (ret)
		return ret;
	switch (address) {
	case H726_HDR_METER_CONTROL: *value = f->control; return 0;
	case 0x0504011c: *value = 1088U << 16; return 0;
	case 0x05040120: *value = 1920U << 16; return 0;
	case 0x05040180: *value = f->peak; return 0;
	case 0x050401c0: *value = f->scene; return 0;
	default:
		if (address < 0x05080000 || address >= 0x05080400 || (address & 3))
			return -EINVAL;
		*value = f->bins[(address - 0x05080000) / 4];
		return 0;
	}
}

static int update32(void *context, hdr_u32 address, hdr_u32 mask, hdr_u32 value)
{
	struct fake *f = context;
	int ret = begin(f);

	if (ret && !f->partial_write)
		return ret;
	assert(address == H726_HDR_METER_CONTROL && mask == H726_HDR_HIST_FREEZE);
	f->control = (f->control & ~mask) | value;
	return ret;
}

static hdr_u32 next(hdr_u32 *state)
{
	*state = *state * 1664525U + 1013904223U;
	return *state;
}

int main(int argc, char **argv)
{
	struct h726_hdr_hist_reader io = { &fake, 1, 1, 0, read32, update32 };
	unsigned int calls;

	fake.fail_at = fake.fail_second = -1;
	if (argc == 2) {
		char *end;
		unsigned long value = strtoul(argv[1], &end, 0);
		hdr_u32 seed;

		if (*end || value > 0xffffffffUL)
			return 2;
		seed = value;
		fake.control = next(&seed) & ~H726_HDR_HIST_FREEZE;
		fake.peak = next(&seed);
		fake.scene = next(&seed);
		for (unsigned int i = 0; i < 256; i++)
			fake.bins[i] = next(&seed);
		if (h726_hdr_read_histogram(&io, &sample))
			return 1;
		printf("%u %u %u %u %u %u", sample.height, sample.y_start,
		       sample.width, sample.x_start, sample.max_code, sample.scene_change);
		for (unsigned int i = 0; i < 256; i++)
			printf(" %u", sample.bins[i]);
		printf(" %u\n", fake.control);
		return 0;
	}
	assert(argc == 1);
	io.meter_owned = 0;
	assert(h726_hdr_read_histogram(&io, &sample) == -EACCES && !fake.calls);
	io.meter_owned = 1;
	fake.control = H726_HDR_HIST_FREEZE;
	assert(h726_hdr_read_histogram(&io, &sample) == -EBUSY && fake.calls == 1);
	fake.control = 0;
	fake.calls = 0;
	for (unsigned int i = 0; i < 256; i++)
		fake.bins[i] = 8160;
	assert(!h726_hdr_read_histogram(&io, &sample));
	assert(!h726_hdr_qualify_histogram(&sample, 1920, 1088));
	calls = fake.calls;
	for (unsigned int i = 0; i < calls; i++) {
		fake.calls = 0;
		fake.control = 0;
		fake.fail_at = i;
		io.poisoned = 0;
		memset(&sample, 0x5a, sizeof(sample));
		before = sample;
		assert(h726_hdr_read_histogram(&io, &sample) == -EIO);
		assert(!memcmp(&sample, &before, sizeof(sample)));
		if (i == calls - 1) {
			unsigned int previous = fake.calls;

			assert(io.poisoned);
			assert(h726_hdr_read_histogram(&io, &sample) == -EIO);
			assert(fake.calls == previous);
		} else {
			assert(!io.poisoned);
			assert(!(fake.control & H726_HDR_HIST_FREEZE));
		}
	}
	fake.calls = 0;
	fake.control = 0;
	fake.fail_at = 1;
	fake.fail_second = -1;
	fake.partial_write = 1;
	io.poisoned = 0;
	before = sample;
	assert(h726_hdr_read_histogram(&io, &sample) == -EIO);
	assert(!io.poisoned && !(fake.control & H726_HDR_HIST_FREEZE));
	assert(!memcmp(&sample, &before, sizeof(sample)));
	fake.calls = 0;
	fake.control = 0;
	fake.partial_write = 0;
	fake.fail_second = 2;
	io.poisoned = 0;
	assert(h726_hdr_read_histogram(&io, &sample) == -EIO && io.poisoned);
	memset(&sample, 0, sizeof(sample));
	sample.width = 1920;
	sample.height = 1088;
	assert(h726_hdr_qualify_histogram(&sample, 1920, 1088) == -EAGAIN);
	sample.bins[0] = 0x800000;
	assert(h726_hdr_qualify_histogram(&sample, 1920, 1088) == -EINVAL);
	printf("HDR histogram: ownership, qualification and cleanup/error stop across %u I/O steps passed\n", calls);
	return 0;
}
