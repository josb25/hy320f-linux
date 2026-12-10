// SPDX-License-Identifier: GPL-2.0
/*
 * Read-only dump of the stock TV audio blocks through /dev/trid_audio
 * (snd_alsa_trid.ko ioctl 0xC0084600 = REG_Read on {u32 addr; u32 val}).
 * For stock Android over adb; reads stay inside the module's ioremaps and
 * skip the MSP DSP data ports (+0x10, +0x18), which can pop a FIFO.
 * Build: arm-linux-gnueabihf-gcc -static -O2 -o trid-dump trid-dump.c
 */
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define TRID_REG_READ 0xC0084600u

struct trid_reg {
	uint32_t addr;
	uint32_t val;
};

static const struct {
	uint32_t base, size;
} ranges[] = {
	{ 0x06400000, 0x20 },	/* MSP control */
	{ 0x06402000, 0x88 },	/* AudIf */
	{ 0x06404000, 0x394 },	/* bridge, incl. 0x390 high address */
	{ 0x06406000, 0x10 },	/* top clock */
	{ 0x02031078, 0x4 },	/* sw_reg1 */
	{ 0x02032078, 0x4 },	/* sw_reg2 */
};

int main(void)
{
	int fd = open("/dev/trid_audio", O_RDWR);
	unsigned int i, o;

	if (fd < 0) {
		perror("/dev/trid_audio");
		return 1;
	}
	for (i = 0; i < sizeof(ranges) / sizeof(ranges[0]); i++) {
		for (o = 0; o < ranges[i].size; o += 4) {
			struct trid_reg r = { ranges[i].base + o, 0 };

			if (ranges[i].base == 0x06400000 && (o == 0x10 || o == 0x18))
				continue;
			if (ioctl(fd, TRID_REG_READ, &r) < 0) {
				printf("%08x error\n", r.addr);
				continue;
			}
			printf("%08x %08x\n", r.addr, r.val);
		}
	}
	close(fd);
	return 0;
}
