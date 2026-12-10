// latchprobe: exact refresh rate from the LVDS line counter and the scan
// line at which an AFBD latch (0x144 bit0) takes effect. Re-latches the
// buffer that is already on screen, so nothing visible changes.
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
static volatile uint32_t *afbd, *lvds;
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static unsigned line(void) { return (lvds[0] >> 16) & 0xfff; }
int main(void) {
	int m = open("/dev/mem", O_RDWR | O_SYNC); if (m < 0) { perror("mem"); return 1; }
	afbd = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, m, 0x05600000);
	lvds = mmap(0, 4096, PROT_READ, MAP_SHARED, m, 0x05880000);
	unsigned l, last = line(), maxl = 0, wraps = 0; double t0 = 0, t1 = 0;
	// refresh: time 300 wraps of the line counter
	while (wraps < 301) { l = line(); if (l > maxl) maxl = l;
		if (l < last && last - l > 100) { if (!wraps) t0 = now(); wraps++; t1 = now(); }
		last = l; }
	printf("line counter max %u, %.4f Hz (300 frames in %.4f s)\n", maxl, 300 / (t1 - t0), t1 - t0);
	for (int i = 0; i < 8; i++) {
		// arm at different points of the frame
		unsigned target = (i * 150) % (maxl + 1);
		while (line() != target) ;
		unsigned la = line(); afbd[0x144 / 4] = 1; double ta = now();
		unsigned lc; while ((afbd[0x144 / 4] & 1)) ; lc = line(); double tc = now();
		printf("latch at line %4u -> applied at line %4u after %.2f ms\n", la, lc, (tc - ta) * 1e3);
	}
	return 0;
}
