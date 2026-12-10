// flipint: intervals between scanout buffer changes (AFBD 0x178, read-only)
// and frame events seen in /proc/interrupts, over N seconds.
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
int main(int argc, char **argv) {
	double dur = argc > 1 ? atof(argv[1]) : 5;
	int m = open("/dev/mem", O_RDONLY | O_SYNC); if (m < 0) { perror("mem"); return 1; }
	volatile uint32_t *a = mmap(0, 4096, PROT_READ, MAP_SHARED, m, 0x05600000);
	uint32_t last = a[0x178 / 4]; double t0 = now(), tl = t0; int hist[12] = {0}, n = 0;
	while (now() - t0 < dur) {
		uint32_t s = a[0x178 / 4];
		if (s != last) { double t = now(); int f = (int)((t - tl) / 0.016625 + 0.5); if (f > 11) f = 11; hist[f]++; n++;
			if (n <= 40) printf("%.1f ", (t - tl) * 1e3); tl = t; last = s; }
		usleep(200);
	}
	printf("\n%d flips; interval in frames:", n);
	for (int i = 0; i < 12; i++) if (hist[i]) printf(" %d%s:%d", i, i == 11 ? "+" : "", hist[i]);
	printf("\n");
	return 0;
}
