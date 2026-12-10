// flipbench: key-to-frame latency and frame rate of the HY320F desktop.
// Injects arrow keys through uinput and polls the AFBD scanout address
// (0x05600178, read-only) every 200 us; every change is a new frame.
// Usage: flipbench [presses]   (one press per second, right/left alternating)
#include <fcntl.h>
#include <linux/uinput.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

static volatile uint32_t *afbd;
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static void emit(int fd, int type, int code, int val) {
	struct input_event e = { .type = type, .code = code, .value = val };
	if (write(fd, &e, sizeof(e)) != sizeof(e)) perror("uinput write");
}
static void key(int fd, int code) {
	emit(fd, EV_KEY, code, 1); emit(fd, EV_SYN, SYN_REPORT, 0);
	emit(fd, EV_KEY, code, 0); emit(fd, EV_SYN, SYN_REPORT, 0);
}
// count frames in [t0, t0+dur); returns count, *first = time of first frame
static int watch(double dur, double *first) {
	uint32_t last = afbd[0x178 / 4]; double t0 = now(), t; int n = 0; *first = -1;
	while ((t = now()) - t0 < dur) {
		uint32_t v = afbd[0x178 / 4];
		if (v != last) { if (*first < 0) *first = t - t0; n++; last = v; }
		usleep(200);
	}
	return n;
}
static int cmp(const void *a, const void *b) { double x = *(double *)a, y = *(double *)b; return (x > y) - (x < y); }

int main(int argc, char **argv) {
	int presses = argc > 1 ? atoi(argv[1]) : 20, i, n;
	int mem = open("/dev/mem", O_RDONLY | O_SYNC);
	if (mem < 0) { perror("/dev/mem"); return 1; }
	afbd = mmap(NULL, 4096, PROT_READ, MAP_SHARED, mem, 0x05600000);
	if (afbd == MAP_FAILED) { perror("mmap"); return 1; }
	int ui = open("/dev/uinput", O_WRONLY | O_NONBLOCK);
	if (ui < 0) { perror("/dev/uinput"); return 1; }
	ioctl(ui, UI_SET_EVBIT, EV_KEY);
	ioctl(ui, UI_SET_KEYBIT, KEY_RIGHT); ioctl(ui, UI_SET_KEYBIT, KEY_LEFT);
	struct uinput_setup us = { .id = { .bustype = BUS_VIRTUAL, .vendor = 0x1234, .product = 0x5678 } };
	strcpy(us.name, "flipbench");
	ioctl(ui, UI_DEV_SETUP, &us); ioctl(ui, UI_DEV_CREATE);
	sleep(2);	// let libinput/KWin pick the device up
	double f, lat[256]; int nl = 0, frames = 0, nolat = 0;
	n = watch(5.0, &f);
	printf("idle: %d frames in 5 s (%.1f fps)\n", n, n / 5.0);
	for (i = 0; i < presses && i < 256; i++) {
		key(ui, i % 2 ? KEY_LEFT : KEY_RIGHT);
		n = watch(1.0, &f);
		frames += n;
		if (f >= 0) lat[nl++] = f * 1000; else nolat++;
	}
	qsort(lat, nl, sizeof(double), cmp);
	if (nl) printf("key->first frame: median %.0f ms, p90 %.0f ms, max %.0f ms (%d presses, %d without a new frame)\n",
		       lat[nl / 2], lat[(nl * 9) / 10 < nl ? (nl * 9) / 10 : nl - 1], lat[nl - 1], nl, nolat);
	printf("frames in the 1 s after a press: avg %.1f\n", (double)frames / presses);
	ioctl(ui, UI_DEV_DESTROY); close(ui);
	return 0;
}
