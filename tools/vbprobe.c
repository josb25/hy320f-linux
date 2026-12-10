// vbprobe: timing of the AFBD frame event (0x168 bit1, the SPI 112 source)
// and of the 0x144 latch relative to it. Re-latches the buffer already on
// screen, so nothing visible changes. Note: acks 0x168 itself, so run it
// only while no driver handles SPI 112.
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/mman.h>
#include <time.h>
static volatile uint32_t *afbd;
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static double wait_ev(void) { afbd[0x168 / 4] = 2; while (!(afbd[0x168 / 4] & 2)) ; return now(); }
int main(void) {
	int m = open("/dev/mem", O_RDWR | O_SYNC); if (m < 0) { perror("mem"); return 1; }
	afbd = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, m, 0x05600000);
	double t0 = wait_ev(), t = t0, mn = 1, mx = 0;
	for (int i = 0; i < 120; i++) { double n = wait_ev(); if (n - t < mn) mn = n - t; if (n - t > mx) mx = n - t; t = n; }
	printf("frame event: %.4f Hz, interval min %.3f max %.3f ms\n", 120 / (t - t0), mn * 1e3, mx * 1e3);
	for (int i = 0; i < 10; i++) {
		double ev = wait_ev(), d = i * 1.6e-3;
		while (now() - ev < d) ;
		double ta = now(); afbd[0x144 / 4] = 1;
		/* watch for the latch clearing and the following frame events */
		afbd[0x168 / 4] = 2; double tc = 0, e1 = 0, e2 = 0;
		while (!e2) { double n = now();
			if (!tc && !(afbd[0x144 / 4] & 1)) tc = n;
			if (afbd[0x168 / 4] & 2) { afbd[0x168 / 4] = 2; if (!e1) e1 = n; else if (n - e1 > 2e-3) e2 = n; }
			if (n - ta > 0.1) break; }
		printf("latch %.2f ms after event: cleared +%.2f ms, next events +%.2f +%.2f ms\n",
		       (ta - ev) * 1e3, tc ? (tc - ta) * 1e3 : -1, (e1 - ta) * 1e3, (e2 - ta) * 1e3);
	}
	return 0;
}
