/* VE bring-up probe: request the engine through /dev/cedar_dev (clocks,
 * reset, power domain on), then dump CCU / PCK-600 / SYS_CFG state via
 * /dev/mem. Touches VE registers only with "ve" as argv[1]. */
#include <fcntl.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

static int mem;
static uint32_t rd(uint32_t pa)
{
	volatile uint32_t *p = mmap(NULL, 4096, PROT_READ, MAP_SHARED, mem, pa & ~0xfffu);
	if (p == MAP_FAILED) { perror("mmap"); exit(1); }
	uint32_t v = p[(pa & 0xfff) / 4];
	munmap((void *)p, 4096);
	return v;
}
#define P(name, pa) do { printf("%-22s %08x = %08x\n", name, (unsigned)(pa), rd(pa)); fflush(stdout); } while (0)

static void dump(const char *tag)
{
	printf("--- %s\n", tag);
	P("pll-ve 0x058", 0x2001058);
	P("ve 0x690", 0x2001690);
	P("bus-ve 0x69c", 0x200169c);
	P("ahb-sw 0x5c0", 0x20015c0);
	P("mbus-sw 0x5e0", 0x20015e0);
	P("mbus-gate 0x804", 0x2001804);
	P("sys_cfg 0x0", 0x3000000);
	P("sys_cfg 0x4", 0x3000004);
	P("pck600 pd1 PWPR", 0x7061000);
	P("pck600 pd1 PWSR", 0x7061008);
	P("pck600 pd0 PWSR", 0x7060008);
	P("iommu enable 0x20", 0x2010020);
	P("iommu bypass 0x30", 0x2010030);
}

int main(int argc, char **argv)
{
	mem = open("/dev/mem", O_RDONLY | O_SYNC);
	if (mem < 0) { perror("/dev/mem"); return 1; }
	dump("before open");
	int fd = open("/dev/cedar_dev", O_RDWR);
	if (fd < 0) { perror("cedar_dev"); return 1; }
	printf("ENGINE_REQ -> %d\n", ioctl(fd, 0x206, 0)); fflush(stdout);
	usleep(100000);
	dump("after ENGINE_REQ");
	if (argc > 1 && !strcmp(argv[1], "ve")) {
		volatile uint32_t *ve = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
		printf("mapped %p\n", (void *)ve); fflush(stdout); sync(); sleep(1);
		static const unsigned off[] = { 0x0, 0x4, 0xe0, 0xe4, 0xf0 };
		for (unsigned i = 0; i < 5; i++) {
			printf("reading ve+%03x ...\n", off[i]); fflush(stdout); sleep(1);
			printf("  ve+%03x = %08x\n", off[i], ve[off[i] / 4]); fflush(stdout);
		}
	}
	printf("ENGINE_REL -> %d\n", ioctl(fd, 0x207, 0));
	close(fd);
	dump("after release");
	return 0;
}
