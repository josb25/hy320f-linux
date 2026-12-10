// regsample: sample a 32-bit register block fast (read-only) to spot
// counters. Usage: regsample <phys base> <words> <samples> <usleep>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
int main(int c, char **v) {
	unsigned long base = strtoul(v[1], 0, 0); int n = atoi(v[2]), s = atoi(v[3]), us = atoi(v[4]);
	int m = open("/dev/mem", O_RDONLY | O_SYNC);
	volatile uint32_t *p = mmap(0, 4096, PROT_READ, MAP_SHARED, m, base & ~0xfffUL);
	p += (base & 0xfff) / 4;
	struct timespec t0, t; clock_gettime(CLOCK_MONOTONIC, &t0);
	for (int i = 0; i < s; i++) {
		clock_gettime(CLOCK_MONOTONIC, &t);
		printf("%8.3f", (t.tv_sec - t0.tv_sec) * 1e3 + (t.tv_nsec - t0.tv_nsec) / 1e6);
		for (int j = 0; j < n; j++) printf(" %08x", p[j]);
		printf("\n"); if (us) usleep(us);
	}
	return 0;
}
