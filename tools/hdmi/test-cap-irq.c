// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "h726-cap-irq.h"

struct context {
	unsigned int values[8], reads, step;
	int fail_at, verbose;
};

static int read32(void *p, rx_u32 address, rx_u32 *value)
{
	struct context *c = p;
	if ((int)c->step++ == c->fail_at) return -EIO;
	assert(c->reads < 8);
	assert(address == (c->reads ? 0x0694000cU : 0x06940100U));
	*value = c->values[c->reads++];
	if (c->verbose) printf("R %u %u\n",address,*value);
	return 0;
}

static int write32(void *p, rx_u32 address, rx_u32 value)
{
	struct context *c = p;
	if ((int)c->step++ == c->fail_at) return -EIO;
	assert(address == 0x0694000cU);
	if (c->verbose) printf("W %u %u\n",address,value);
	return 0;
}

int main(int argc, char **argv)
{
	struct context c = { .fail_at = -1 };
	struct h726_cap_irq_io io = { &c, 1, 0, read32, write32 };
	struct h726_cap_irq_result out, before;
	if (argc == 9) {
		for (unsigned int i=0;i<8;i++) c.values[i]=strtoul(argv[i+1],NULL,0);
		c.verbose=1;
		assert(!h726_cap_sample_ack(&io,&out));
		assert(c.reads==8 && c.step==11);
		printf("IDS");
		for (unsigned int i=0;i<out.count;i++) printf(" %u",out.ids[i]);
		puts("");return 0;
	}
	assert(argc==1);
	memset(&out,0xa5,sizeof(out));before=out;
	io.exclusive_owner=0;
	assert(h726_cap_sample_ack(&io,&out)==-EACCES && !c.step);
	io.exclusive_owner=2;
	assert(h726_cap_sample_ack(&io,&out)==-EINVAL && !c.step);
	io.exclusive_owner=1;io.poisoned=1;
	assert(h726_cap_sample_ack(&io,&out)==-EIO && !c.step);
	for (int i=0;i<11;i++) {
		c=(struct context){.fail_at=i};io.poisoned=0;
		assert(h726_cap_sample_ack(&io,&out)==-EIO);
		assert(c.step==(unsigned int)i+1 && io.poisoned==(i>=4));
		assert(!memcmp(&out,&before,sizeof(out)));
	}
	puts("Capture IRQ: ownership preflight, all 11 I/O faults and partial-handshake poison passed");
	return 0;
}
