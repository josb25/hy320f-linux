// SPDX-License-Identifier: GPL-2.0
/*
 * hy320f-keystone: the HY320F's four-corner keystone (docs/keystone.md).
 *
 *   hy320f-keystone get             prints the corners: 8 numbers,
 *                                   x y of top left, top right, bottom
 *                                   left, bottom right (panel pixels)
 *   hy320f-keystone set X0 Y0 .. Y3 checks and stores them
 *   hy320f-keystone reset           back to the full panel
 *   hy320f-keystone apply           loads the stored corners into the KSC (root)
 *   hy320f-keystone watch           applies them now and on every change (root;
 *                                   hy320f-keystone.service)
 *   hy320f-keystone plan FILE X0 .. Y3
 *                                   writes the LUT image to FILE and prints the
 *                                   register values, touching no hardware
 *
 * The corners live in STATE, in a directory the launcher's user owns, so
 * the launcher only stores them; the root service watches the file and
 * programs the hardware. Each corner must stay in its own quarter of the
 * panel and the four must make a convex quadrilateral the warp can map
 * (ksc_homography); `set` refuses anything else with exit 1, and the
 * service checks the file again before it applies it. `set` and `reset`
 * as root apply at once as well.
 *
 * The KSC (0x05900000) already runs in the display path, set up by the
 * stock bootloader with its frame banks and the warp off. Applying writes
 * the LUT image (ksc-lut.c) into one of two 1 MiB buffers in the no-map
 * firmware carve-out, the one the hardware isn't reading, points the
 * registers at it and commits; the hardware takes it at the next frame.
 * Full-panel corners turn the warp off instead: the picture is then
 * passed through unresampled.
 */
#define _DEFAULT_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "ksc-lut.h"
#include "../../kernel/include/uapi/linux/h726-ksc.h"

#define KSC_DEV "/dev/hy320f-ksc"

#ifndef STATE_DIR
#define STATE_DIR "/var/lib/hy320f/keystone"
#endif
#define STATE_NAME "corners"
#define ORIENT_NAME "orient"
#define AUTO_NAME "auto"
#define SURFACE_NAME "surface"
#define STATE STATE_DIR "/" STATE_NAME
#define ORIENT_STATE STATE_DIR "/" ORIENT_NAME
#define AUTO_STATE STATE_DIR "/" AUTO_NAME
#define SURFACE_STATE STATE_DIR "/" SURFACE_NAME
#define PANEL_W 1920
#define PANEL_H 1080

/* The KSC's registers, and two LUT buffers in fw@79000000 (no-map) that
 * nothing else uses: zero and unchanging under mainline. */
#define KSC_REGS 0x05900000UL
#define LUT_PHYS 0x7BC00000UL
#define LUT_BANK 0x100000UL

#define R_CTRL 0x04		/* bit 28: warp on */
#define R_COMMIT 0x10		/* bit 8: take the registers at the next frame */
#define R_UPDATE 0x14		/* bit 4: set with every update (as the vendor) */
#define R_STRIDE 0x34		/* [11:0]: grid row stride, entries */
#define R_GRID_X 0x48		/* last << 16 | first panel column of the grid */
#define R_GRID_Y 0x4c		/* likewise rows */
#define R_LUT 0x84		/* the grid */
#define R_FILTER 0x94		/* the filter tables */
#define R_LUT_TAIL 0x9c		/* the zero page after them */
#define R_PQ0 0xc0		/* resampler settings: warp on / off values */
#define R_PQ1 0xcc

#define CTRL_WARP (1u << 28)
#define COMMIT (1u << 8)
#define UPDATE (1u << 4)

static const struct ksc_corners full = {
	.x = { 0, PANEL_W - 1, 0, PANEL_W - 1 },
	.y = { 0, 0, PANEL_H - 1, PANEL_H - 1 },
};

static int is_full(const struct ksc_corners *c)
{
	return !memcmp(c, &full, sizeof(*c));
}

static int is_identity(const struct ksc_corners *c, const struct ksc_orient *o)
{
	return is_full(c) && (!o || (o->rotate == 0 && !o->flip_h && !o->flip_v));
}

static void load_orient(struct ksc_orient *o)
{
	FILE *f = fopen(ORIENT_STATE, "r");
	int rot = 0, fh = 0, fv = 0;

	memset(o, 0, sizeof(*o));
	if (!f)
		return;
	if (fscanf(f, "%d %d %d", &rot, &fh, &fv) == 3) {
		o->rotate = (rot >= 0 && rot <= 3) ? rot : 0;
		o->flip_h = fh ? 1 : 0;
		o->flip_v = fv ? 1 : 0;
	}
	fclose(f);
}

static int load_auto(void)
{
	FILE *f = fopen(AUTO_STATE, "r");
	int v = 0;

	if (!f)
		return 0;
	if (fscanf(f, "%d", &v) != 1)
		v = 0;
	fclose(f);
	return v ? 1 : 0;
}

/* 0 = auto (nearest 90 deg), 1 = wall (0/180 deg), 2 = ceiling/floor (+/-90 deg). */
static int load_surface(void)
{
	FILE *f = fopen(SURFACE_STATE, "r");
	int v = 0;

	if (!f)
		return 0;
	if (fscanf(f, "%d", &v) != 1 || v < 0 || v > 2)
		v = 0;
	fclose(f);
	return v;
}

static int load(struct ksc_corners *c)
{
	FILE *f = fopen(STATE, "r");
	int n = 0;

	*c = full;
	if (!f)
		return 0;
	for (int i = 0; i < 4; i++)
		n += fscanf(f, "%d %d", &c->x[i], &c->y[i]);
	fclose(f);
	if (n != 8) {
		fprintf(stderr, "%s: unreadable, using the full panel\n", STATE);
		*c = full;
	}
	return 0;
}

/* Each corner in its quarter, inside the panel, convex, mappable. */
static int valid(const struct ksc_corners *c)
{
	/* Corner order TL, TR, BL, BR; walk them around: TL TR BR BL. */
	static const int ring[4] = { 0, 1, 3, 2 };
	int sign = 0;
	double m[9];

	for (int i = 0; i < 4; i++) {
		int left = i == 0 || i == 2, top = i < 2;

		if (c->x[i] < 0 || c->x[i] >= PANEL_W || c->y[i] < 0 || c->y[i] >= PANEL_H)
			return 0;
		if (left ? c->x[i] >= PANEL_W / 2 : c->x[i] < PANEL_W / 2)
			return 0;
		if (top ? c->y[i] >= PANEL_H / 2 : c->y[i] < PANEL_H / 2)
			return 0;
	}
	for (int i = 0; i < 4; i++) {
		int a = ring[i], b = ring[(i + 1) % 4], d = ring[(i + 2) % 4];
		long cross = (long)(c->x[b] - c->x[a]) * (c->y[d] - c->y[b]) -
			     (long)(c->y[b] - c->y[a]) * (c->x[d] - c->x[b]);
		int s = cross > 0 ? 1 : cross < 0 ? -1 : 0;

		if (!s || (sign && s != sign))
			return 0;
		sign = s;
	}
	return ksc_homography(c, PANEL_W, PANEL_H, m) == 0;
}

static int store_text(const char *path, const char *text)
{
	char tmp[512];
	int fd;
	FILE *f;

	if (snprintf(tmp, sizeof(tmp), "%s.XXXXXX", path) >= (int)sizeof(tmp))
		return -1;
	fd = mkstemp(tmp);
	if (fd < 0) {
		fprintf(stderr, "%s: %s\n", path, strerror(errno));
		return -1;
	}
	f = fdopen(fd, "w");
	if (!f) {
		close(fd);
		unlink(tmp);
		return -1;
	}
	fputs(text, f);
	if (fchmod(fd, 0644) == 0 && geteuid() == 0) {
		struct stat st;
		if (stat(STATE_DIR, &st) == 0)
			if (fchown(fd, st.st_uid, st.st_gid) < 0)
				(void)0;
	}
	if (fflush(f) || fsync(fd) || fclose(f) || rename(tmp, path)) {
		fprintf(stderr, "%s: %s\n", path, strerror(errno));
		unlink(tmp);
		return -1;
	}
	return 0;
}

static int store(const struct ksc_corners *c)
{
	char buf[128];
	int off = 0;

	for (int i = 0; i < 4; i++)
		off += snprintf(buf + off, sizeof(buf) - (size_t)off, "%d %d\n", c->x[i], c->y[i]);
	return store_text(STATE, buf);
}

static int store_orient(const struct ksc_orient *o)
{
	char buf[64];

	snprintf(buf, sizeof(buf), "%d %d %d\n", o->rotate, o->flip_h, o->flip_v);
	return store_text(ORIENT_STATE, buf);
}

static int store_auto(int on)
{
	return store_text(AUTO_STATE, on ? "1\n" : "0\n");
}

static int store_surface(int mode)
{
	char buf[16];

	snprintf(buf, sizeof(buf), "%d\n", mode);
	return store_text(SURFACE_STATE, buf);
}

/* One register write of a plan. */
struct reg {
	uint32_t offset, set, clear;	/* value = (old & ~clear) | set */
};

/* The register writes for corners whose LUT image is at phys (on), or
 * for the warp off (lut NULL), in the vendor's order; the commit last. */
static int plan(const struct ksc_lut *lut, uint32_t phys, struct reg *r)
{
	int n = 0;

	if (lut) {
		const struct ksc_layout *l = &lut->layout;
		uint32_t x1 = (uint32_t)(l->x1 > PANEL_W ? PANEL_W : l->x1) - 1;
		uint32_t y1 = (uint32_t)(l->y1 > PANEL_H ? PANEL_H : l->y1) - 1;

		r[n++] = (struct reg){ R_CTRL, CTRL_WARP, 0 };
		r[n++] = (struct reg){ R_UPDATE, UPDATE, 0 };
		r[n++] = (struct reg){ R_STRIDE, (uint32_t)l->stride & 0xfff, 0xfff };
		r[n++] = (struct reg){ R_LUT, phys, ~0u };
		r[n++] = (struct reg){ R_FILTER, phys + lut->filter_offset, ~0u };
		r[n++] = (struct reg){ R_LUT_TAIL, phys + lut->filter_offset + KSC_PAGE, ~0u };
		r[n++] = (struct reg){ R_GRID_X, x1 << 16 | (uint32_t)l->x0, ~0u };
		r[n++] = (struct reg){ R_GRID_Y, y1 << 16 | (uint32_t)l->y0, ~0u };
		r[n++] = (struct reg){ R_PQ0, 0x08020000, ~0u };
		r[n++] = (struct reg){ R_PQ1, 0x01ff0200, ~0u };
	} else {
		/* The registers as the bootloader leaves them. */
		r[n++] = (struct reg){ R_CTRL, 0, CTRL_WARP };
		r[n++] = (struct reg){ R_UPDATE, UPDATE, 0 };
		r[n++] = (struct reg){ R_STRIDE, 0, 0xfff };
		r[n++] = (struct reg){ R_LUT, 0, ~0u };
		r[n++] = (struct reg){ R_FILTER, 0, ~0u };
		r[n++] = (struct reg){ R_LUT_TAIL, 0, ~0u };
		r[n++] = (struct reg){ R_GRID_X, (PANEL_W - 1) << 16, ~0u };
		r[n++] = (struct reg){ R_GRID_Y, (PANEL_H - 1) << 16, ~0u };
		r[n++] = (struct reg){ R_PQ0, 0, ~0u };
		r[n++] = (struct reg){ R_PQ1, 0x100, ~0u };
	}
	r[n++] = (struct reg){ R_COMMIT, COMMIT, 0 };
	return n;
}

#define MAX_REGS 16

static volatile uint32_t *map(int fd, unsigned long phys, size_t size)
{
	void *p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, (off_t)phys);

	return p == MAP_FAILED ? NULL : p;
}

static uint32_t rd(volatile uint32_t *regs, uint32_t offset)
{
	return regs[offset / 4];
}

static void wr(volatile uint32_t *regs, uint32_t offset, uint32_t value)
{
	regs[offset / 4] = value;
}

/* Waits up to about 100 ms (several frames) for the last commit. */
static int commit_done(volatile uint32_t *regs)
{
	struct timespec pause = { 0, 2 * 1000 * 1000 };

	for (int i = 0; i < 50; i++) {
		if (!(rd(regs, R_COMMIT) & COMMIT))
			return 1;
		nanosleep(&pause, NULL);
	}
	return 0;
}

/* Loads the corners via /dev/hy320f-ksc when the kernel driver is present.
 * Returns 0 on success, -1 on driver error, 1 if the device node is absent. */
static int apply_ksc_dev(const struct ksc_corners *c, const struct ksc_orient *o,
			 const struct ksc_lut *lut, const uint8_t *image)
{
	struct h726_ksc_apply req;
	int fd, ret;

	fd = open(KSC_DEV, O_RDWR | O_CLOEXEC);
	if (fd < 0) {
		if (errno == ENOENT)
			return 1;
		fprintf(stderr, "%s: %s\n", KSC_DEV, strerror(errno));
		return -1;
	}
	memset(&req, 0, sizeof(req));
	if (!is_identity(c, o)) {
		const struct ksc_layout *l = &lut->layout;
		uint32_t x1 = (uint32_t)(l->x1 > PANEL_W ? PANEL_W : l->x1) - 1;
		uint32_t y1 = (uint32_t)(l->y1 > PANEL_H ? PANEL_H : l->y1) - 1;

		req.enable = 1;
		req.stride = (uint32_t)l->stride;
		req.x0 = (uint32_t)l->x0;
		req.x1 = x1;
		req.y0 = (uint32_t)l->y0;
		req.y1 = y1;
		req.filter_offset = lut->filter_offset;
		req.lut_size = lut->size;
		req.lut_ptr = (uint64_t)(uintptr_t)image;
	}
	ret = ioctl(fd, H726_KSC_IOC_APPLY, &req);
	if (ret < 0)
		fprintf(stderr, "%s: ioctl failed: %s\n", KSC_DEV, strerror(errno));
	close(fd);
	return ret < 0 ? -1 : 0;
}

/* Loads the corners and orientation into the KSC. */
static int apply(const struct ksc_corners *c, const struct ksc_orient *o)
{
	static uint8_t image[KSC_LUT_MAX] __attribute__((aligned(4)));
	struct reg r[MAX_REGS];
	struct ksc_lut lut;
	volatile uint32_t *regs, *buf;
	uint32_t phys = 0;
	int fd, n, dev_ret, ret = -1;

	if (!is_identity(c, o) &&
	    (!valid(c) || ksc_lut_build_oriented(c, o, PANEL_W, PANEL_H, image, &lut))) {
		fprintf(stderr, "corners out of range or not a convex shape\n");
		return -1;
	}
	dev_ret = apply_ksc_dev(c, o, &lut, image);
	if (dev_ret <= 0)
		return dev_ret;
	fd = open("/dev/mem", O_RDWR | O_SYNC | O_CLOEXEC);
	if (fd < 0) {
		fprintf(stderr, "/dev/mem: %s\n", strerror(errno));
		return -1;
	}
	regs = map(fd, KSC_REGS, 0x1000);
	buf = map(fd, LUT_PHYS, 2 * LUT_BANK);
	if (!regs || !buf) {
		fprintf(stderr, "/dev/mem: mapping failed: %s\n", strerror(errno));
		goto out;
	}
	if (!commit_done(regs)) {
		fprintf(stderr, "KSC: the last update wasn't taken\n");
		goto out;
	}
	if (is_identity(c, o)) {
		n = plan(NULL, 0, r);
	} else {
		/* The buffer the hardware isn't reading. */
		uint32_t bank = rd(regs, R_LUT) == LUT_PHYS ? 1 : 0;
		volatile uint32_t *dst = buf + bank * LUT_BANK / 4;
		const uint32_t *src = (const uint32_t *)image;

		phys = (uint32_t)(LUT_PHYS + bank * LUT_BANK);
		/* Word stores: the mapping is uncached device memory. */
		for (uint32_t i = 0; i < lut.size / 4; i++)
			dst[i] = src[i];
		n = plan(&lut, phys, r);
	}
	for (int i = 0; i < n; i++)
		wr(regs, r[i].offset, (rd(regs, r[i].offset) & ~r[i].clear) | r[i].set);
	ret = commit_done(regs) ? 0 : -1;
	if (ret)
		fprintf(stderr, "KSC: the update wasn't taken within 100 ms\n");
out:
	if (regs)
		munmap((void *)regs, 0x1000);
	if (buf)
		munmap((void *)buf, 2 * LUT_BANK);
	close(fd);
	return ret;
}

/*
 * SC7A20 3-axis accelerometer reader for auto-keystone.
 * Uses mainline IIO sysfs (/sys/bus/iio/devices/iio:device0) when available,
 * otherwise falls back to direct TWI1 (0x02502400, PH2/PH3 mux 5, addr 0x18).
 */
#define PIO_BASE	0x02000000UL
#define CCU_BASE	0x02001000UL
#define TWI1_PAGE	0x02502000UL
#define TWI1_OFF	0x400U
#define SC7A20_ADDR	0x18U
#define SC7A20_WHOAMI	0x11U

static int read_iio_int(const char *path, double *out)
{
	FILE *f = fopen(path, "r");
	int ok = 0;

	if (!f)
		return -1;
	ok = fscanf(f, "%lf", out) == 1;
	fclose(f);
	return ok ? 0 : -1;
}

static int read_accel_iio(double *gx, double *gy, double *gz)
{
	double rx, ry, rz, scale = 0.0;

	if (read_iio_int("/sys/bus/iio/devices/iio:device0/in_accel_x_raw", &rx) ||
	    read_iio_int("/sys/bus/iio/devices/iio:device0/in_accel_y_raw", &ry) ||
	    read_iio_int("/sys/bus/iio/devices/iio:device0/in_accel_z_raw", &rz))
		return -1;
	if (read_iio_int("/sys/bus/iio/devices/iio:device0/in_accel_scale", &scale) == 0 &&
	    scale > 0.0) {
		*gx = rx * scale / 9.80665;
		*gy = ry * scale / 9.80665;
		*gz = rz * scale / 9.80665;
	} else {
		*gx = rx / 16384.0;
		*gy = ry / 16384.0;
		*gz = rz / 16384.0;
	}
	return 0;
}

static void sleep_us(long us)
{
	struct timespec ts = { us / 1000000L, (us % 1000000L) * 1000L };

	nanosleep(&ts, NULL);
}

static int twi1_wait(volatile uint32_t *twi)
{
	for (int i = 0; i < 1000; i++) {
		if (rd(twi, TWI1_OFF + 0x0c) & 0x08u)
			return (int)(rd(twi, TWI1_OFF + 0x10) & 0xffu);
		sleep_us(100);
	}
	return -1;
}

static int twi1_write_reg(volatile uint32_t *twi, uint8_t reg, uint8_t val)
{
	wr(twi, TWI1_OFF + 0x18, 1);
	sleep_us(1500);
	wr(twi, TWI1_OFF + 0x14, 0x2a);
	wr(twi, TWI1_OFF + 0x0c, 0x60);
	if (twi1_wait(twi) != 0x08)
		return -1;
	wr(twi, TWI1_OFF + 0x08, (uint32_t)(SC7A20_ADDR << 1));
	wr(twi, TWI1_OFF + 0x0c, 0x48);
	if (twi1_wait(twi) != 0x18) {
		wr(twi, TWI1_OFF + 0x0c, 0x58);
		return -1;
	}
	wr(twi, TWI1_OFF + 0x08, reg);
	wr(twi, TWI1_OFF + 0x0c, 0x48);
	if (twi1_wait(twi) != 0x28) {
		wr(twi, TWI1_OFF + 0x0c, 0x58);
		return -1;
	}
	wr(twi, TWI1_OFF + 0x08, val);
	wr(twi, TWI1_OFF + 0x0c, 0x48);
	if (twi1_wait(twi) != 0x28) {
		wr(twi, TWI1_OFF + 0x0c, 0x58);
		return -1;
	}
	wr(twi, TWI1_OFF + 0x0c, 0x58);
	sleep_us(1000);
	return 0;
}

static int twi1_read_reg(volatile uint32_t *twi, uint8_t reg, uint8_t *out)
{
	wr(twi, TWI1_OFF + 0x18, 1);
	sleep_us(1500);
	wr(twi, TWI1_OFF + 0x14, 0x2a);
	wr(twi, TWI1_OFF + 0x0c, 0x60);
	if (twi1_wait(twi) != 0x08)
		return -1;
	wr(twi, TWI1_OFF + 0x08, (uint32_t)(SC7A20_ADDR << 1));
	wr(twi, TWI1_OFF + 0x0c, 0x48);
	if (twi1_wait(twi) != 0x18) {
		wr(twi, TWI1_OFF + 0x0c, 0x58);
		return -1;
	}
	wr(twi, TWI1_OFF + 0x08, reg);
	wr(twi, TWI1_OFF + 0x0c, 0x48);
	if (twi1_wait(twi) != 0x28) {
		wr(twi, TWI1_OFF + 0x0c, 0x58);
		return -1;
	}
	wr(twi, TWI1_OFF + 0x0c, 0x68);
	if (twi1_wait(twi) != 0x10) {
		wr(twi, TWI1_OFF + 0x0c, 0x58);
		return -1;
	}
	wr(twi, TWI1_OFF + 0x08, (uint32_t)((SC7A20_ADDR << 1) | 1u));
	wr(twi, TWI1_OFF + 0x0c, 0x48);
	if (twi1_wait(twi) != 0x40) {
		wr(twi, TWI1_OFF + 0x0c, 0x58);
		return -1;
	}
	wr(twi, TWI1_OFF + 0x0c, 0x48);
	if (twi1_wait(twi) != 0x58) {
		wr(twi, TWI1_OFF + 0x0c, 0x58);
		return -1;
	}
	*out = (uint8_t)(rd(twi, TWI1_OFF + 0x08) & 0xffu);
	wr(twi, TWI1_OFF + 0x0c, 0x58);
	sleep_us(500);
	return 0;
}

static int read_accel_twi1(double *gx, double *gy, double *gz)
{
	int lfd = open("/run/hy320f-twi1.lock", O_CREAT | O_RDWR | O_CLOEXEC, 0600);
	int fd = -1;
	volatile uint32_t *pio = NULL, *ccu = NULL, *twi = NULL;
	uint8_t id = 0, ctrl1 = 0;
	double sx = 0, sy = 0, sz = 0;
	int ret = -1;

	if (lfd >= 0)
		flock(lfd, LOCK_EX);
	fd = open("/dev/mem", O_RDWR | O_SYNC | O_CLOEXEC);
	if (fd < 0)
		goto out;
	pio = map(fd, PIO_BASE, 0x1000);
	ccu = map(fd, CCU_BASE, 0x1000);
	twi = map(fd, TWI1_PAGE, 0x1000);
	if (!pio || !ccu || !twi)
		goto out;

	/* Enable TWI1 clock + deassert reset; mux PH2/PH3 to function 5 with pull-up. */
	wr(ccu, 0x91c, rd(ccu, 0x91c) | (1u << 1) | (1u << 17));
	wr(pio, 0x174, (rd(pio, 0x174) & ~0xf0u) | 0x50u);
	wr(pio, 0x150, (rd(pio, 0x150) & ~0xff00u) | (5u << 8) | (5u << 12));
	sleep_us(5000);

	if (twi1_read_reg(twi, 0x0f, &id) || id != SC7A20_WHOAMI)
		goto out;
	if (twi1_read_reg(twi, 0x20, &ctrl1) || ctrl1 != 0x57) {
		if (twi1_write_reg(twi, 0x20, 0x57) || twi1_write_reg(twi, 0x23, 0x88))
			goto out;
		sleep_us(25000);
	}

	for (int s = 0; s < 4; s++) {
		uint8_t b[6];
		int16_t rx, ry, rz;

		for (int i = 0; i < 6; i++)
			if (twi1_read_reg(twi, (uint8_t)(0x28 + i), &b[i]))
				goto out;
		rx = (int16_t)((uint16_t)b[0] | ((uint16_t)b[1] << 8));
		ry = (int16_t)((uint16_t)b[2] | ((uint16_t)b[3] << 8));
		rz = (int16_t)((uint16_t)b[4] | ((uint16_t)b[5] << 8));
		sx += rx / 16384.0;
		sy += ry / 16384.0;
		sz += rz / 16384.0;
		if (s < 3)
			sleep_us(10000);
	}
	*gx = sx / 4.0;
	*gy = sy / 4.0;
	*gz = sz / 4.0;
	ret = 0;
out:
	if (pio)
		munmap((void *)pio, 0x1000);
	if (ccu)
		munmap((void *)ccu, 0x1000);
	if (twi)
		munmap((void *)twi, 0x1000);
	if (fd >= 0)
		close(fd);
	if (lfd >= 0)
		close(lfd);
	return ret;
}

static int read_accel_g(double *gx, double *gy, double *gz)
{
	double mag;

	if (read_accel_iio(gx, gy, gz) != 0 && read_accel_twi1(gx, gy, gz) != 0)
		return -1;
	mag = sqrt((*gx) * (*gx) + (*gy) * (*gy) + (*gz) * (*gz));
	if (mag < 0.7 || mag > 1.3)
		return -1;
	return 0;
}

/*
 * Computes the effective keystone pitch relative to the selected projection
 * surface:
 *   surface == 0 (Auto): nearest 90-deg cardinal surface
 *   surface == 1 (Wall): 0 deg (or +/-180 deg if inverted)
 *   surface == 2 (Ceiling/Floor): +90 deg (ceiling) or -90 deg (floor)
 */
static void pitch_from_accel(double gx, double gz, int surface,
			     double *raw_pitch, double *eff_pitch)
{
	double raw = atan2(gx, gz) * (180.0 / 3.14159265358979323846);
	double eff;

	if (surface == 1) {
		if (raw > 90.0)
			eff = raw - 180.0;
		else if (raw < -90.0)
			eff = raw + 180.0;
		else
			eff = raw;
	} else if (surface == 2) {
		eff = raw >= 0.0 ? raw - 90.0 : raw + 90.0;
	} else {
		eff = raw - round(raw / 90.0) * 90.0;
	}
	if (raw_pitch)
		*raw_pitch = raw;
	*eff_pitch = eff;
}

static void corners_from_pitch(double eff_pitch, struct ksc_corners *c)
{
	/*
	 * Exact 3D ray-plane projection for a 16:9 panel (throw ratio ~1.25:1,
	 * tan(theta_h) = 0.40, tan(theta_v) = 0.225). Computes the largest
	 * inscribed 16:9 rectangle on the tilted projection surface so the
	 * picture stays both rectangular and true 16:9 (not vertically stretched).
	 */
	const double pi = 3.14159265358979323846;
	const double tan_h = 0.40;
	const double tan_v = 0.225;
	double a = fabs(eff_pitch);
	double sa, ca, x_max, y_half, y_bot, y_top, y_far, z_far, u_far, v_far;
	int dx, dy;

	*c = full;
	if (a < 1.5)
		return;
	if (a > 35.0)
		a = 35.0;
	a = a * pi / 180.0;
	sa = sin(a);
	ca = cos(a);

	/* Narrowest half-width on the wall is at the closer edge (v = -1). */
	x_max = tan_h / (ca + tan_v * sa);
	y_half = (9.0 / 16.0) * x_max;
	y_bot = (-tan_v * ca + sa) / (ca + tan_v * sa);
	y_top = (tan_v * ca + sa) / (ca - tan_v * sa);
	y_far = y_bot + 2.0 * y_half;
	if (y_far > y_top)
		y_far = y_top;

	/* Map the farther edge (X = +/-x_max, Y = y_far) back to panel (u, v). */
	z_far = y_far * sa + ca;
	u_far = x_max / (z_far * tan_h);
	v_far = (y_far * ca - sa) / (z_far * tan_v);
	if (u_far > 1.0)
		u_far = 1.0;
	if (u_far < 0.2)
		u_far = 0.2;
	if (v_far > 1.0)
		v_far = 1.0;
	if (v_far < 0.2)
		v_far = 0.2;

	dx = (int)lround((1.0 - u_far) * (PANEL_W / 2.0));
	dy = (int)lround((1.0 - v_far) * (PANEL_H / 2.0));
	if (dx < 0)
		dx = 0;
	if (dx > PANEL_W / 2 - 16)
		dx = PANEL_W / 2 - 16;
	if (dy < 0)
		dy = 0;
	if (dy > PANEL_H / 2 - 16)
		dy = PANEL_H / 2 - 16;

	if (eff_pitch > 0.0) {
		c->x[0] = dx;
		c->y[0] = dy;
		c->x[1] = PANEL_W - 1 - dx;
		c->y[1] = dy;
	} else {
		c->x[2] = dx;
		c->y[2] = PANEL_H - 1 - dy;
		c->x[3] = PANEL_W - 1 - dx;
		c->y[3] = PANEL_H - 1 - dy;
	}
}

/* Applies the stored corners and orientation now and whenever either file is replaced,
 * and polls the SC7A20 accelerometer while auto-keystone is enabled. */
static int watch(void)
{
	char events[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
	struct ksc_corners c;
	struct ksc_orient o;
	struct pollfd pfd;
	int fd = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
	int auto_on = 0, surface = 0, have_applied = 0, have_prev = 0;
	double applied_pitch = 0.0, prev_pitch = 0.0;

	if (fd < 0 || inotify_add_watch(fd, STATE_DIR, IN_CLOSE_WRITE | IN_MOVED_TO) < 0) {
		fprintf(stderr, "%s: %s\n", STATE_DIR, strerror(errno));
		return 1;
	}
	pfd.fd = fd;
	pfd.events = POLLIN;

	load(&c);
	load_orient(&o);
	auto_on = load_auto();
	surface = load_surface();
	if (auto_on) {
		double gx, gy, gz, eff;
		if (read_accel_g(&gx, &gy, &gz) == 0) {
			pitch_from_accel(gx, gz, surface, NULL, &eff);
			corners_from_pitch(eff, &c);
			store(&c);
			applied_pitch = eff;
			prev_pitch = eff;
			have_applied = 1;
			have_prev = 1;
		}
	}
	if (apply(&c, &o))
		fprintf(stderr, "not applied: %d %d %d %d %d %d %d %d (rot=%d fh=%d fv=%d)\n",
			c.x[0], c.y[0], c.x[1], c.y[1], c.x[2], c.y[2], c.x[3], c.y[3],
			o.rotate, o.flip_h, o.flip_v);

	for (;;) {
		int pr = poll(&pfd, 1, auto_on ? 300 : -1);
		int changed_manual = 0, changed_auto = 0;

		if (pr < 0) {
			if (errno == EINTR)
				continue;
			fprintf(stderr, "poll: %s\n", strerror(errno));
			return 1;
		}
		if (pr > 0) {
			for (;;) {
				ssize_t len = read(fd, events, sizeof(events));

				if (len < 0) {
					if (errno == EAGAIN || errno == EWOULDBLOCK)
						break;
					if (errno == EINTR)
						continue;
					fprintf(stderr, "inotify: %s\n", strerror(errno));
					return 1;
				}
				if (len == 0)
					break;
				for (char *p = events; p < events + len;) {
					const struct inotify_event *e = (const struct inotify_event *)p;

					if (e->len) {
						if (!strcmp(e->name, STATE_NAME) ||
						    !strcmp(e->name, ORIENT_NAME))
							changed_manual = 1;
						else if (!strcmp(e->name, AUTO_NAME) ||
							 !strcmp(e->name, SURFACE_NAME))
							changed_auto = 1;
					}
					p += sizeof(*e) + e->len;
				}
			}
		}

		if (changed_auto) {
			int now_auto = load_auto();
			int now_surface = load_surface();
			if ((now_auto && !auto_on) || now_surface != surface) {
				have_applied = 0;
				have_prev = 0;
			}
			auto_on = now_auto;
			surface = now_surface;
		}
		if (changed_manual) {
			load(&c);
			load_orient(&o);
			if (apply(&c, &o))
				fprintf(stderr, "not applied: %d %d %d %d %d %d %d %d (rot=%d fh=%d fv=%d)\n",
					c.x[0], c.y[0], c.x[1], c.y[1], c.x[2], c.y[2], c.x[3], c.y[3],
					o.rotate, o.flip_h, o.flip_v);
		}
		if (auto_on) {
			double gx, gy, gz, eff;

			if (read_accel_g(&gx, &gy, &gz) == 0) {
				pitch_from_accel(gx, gz, surface, NULL, &eff);
				int steady = !have_applied || (have_prev && fabs(eff - prev_pitch) < 0.7);
				prev_pitch = eff;
				have_prev = 1;
				if (steady && (!have_applied || fabs(eff - applied_pitch) >= 1.5)) {
					struct ksc_corners nc;
					corners_from_pitch(eff, &nc);
					load_orient(&o);
					if (memcmp(&nc, &c, sizeof(nc)) != 0 || !have_applied) {
						c = nc;
						store(&c);
						if (apply(&c, &o))
							fprintf(stderr, "auto-keystone apply failed\n");
					}
					applied_pitch = eff;
					have_applied = 1;
				}
			}
		}
	}
}

/*
 * Maps between physical panel corners (used by KSC and stored in STATE) and
 * visual/logical corners (shown in RustTV's full-screen keystone editor).
 * With rotation or flip active, RustTV draws corner 0 at source (0,0), which
 * KSC projects to a different physical corner; these transforms ensure the
 * highlighted corner and D-pad directions always match what is on the wall.
 */
static void map_point_fwd(double pu, double pv, const struct ksc_orient *o,
			  double *u, double *v)
{
	int rot = o ? (o->rotate & 3) : 0;
	double u0, v0;

	switch (rot) {
	case 1:  u0 = pv;       v0 = 1.0 - pu; break;
	case 2:  u0 = 1.0 - pu; v0 = 1.0 - pv; break;
	case 3:  u0 = 1.0 - pv; v0 = pu;       break;
	default: u0 = pu;       v0 = pv;       break;
	}
	*u = (o && o->flip_h) ? (1.0 - u0) : u0;
	*v = (o && o->flip_v) ? (1.0 - v0) : v0;
}

static void map_point_inv(double u, double v, const struct ksc_orient *o,
			  double *pu, double *pv)
{
	int rot = o ? (o->rotate & 3) : 0;
	double u0 = (o && o->flip_h) ? (1.0 - u) : u;
	double v0 = (o && o->flip_v) ? (1.0 - v) : v;

	switch (rot) {
	case 1:  *pu = 1.0 - v0; *pv = u0;       break;
	case 2:  *pu = 1.0 - u0; *pv = 1.0 - v0; break;
	case 3:  *pu = v0;       *pv = 1.0 - u0; break;
	default: *pu = u0;       *pv = v0;       break;
	}
}

static void physical_to_visual(const struct ksc_corners *p, const struct ksc_orient *o,
			       struct ksc_corners *v)
{
	for (int i = 0; i < 4; i++) {
		double cu = (i & 1) ? 1.0 : 0.0;
		double cv = (i & 2) ? 1.0 : 0.0;
		double u_c, v_c, u, vv;
		int j;

		map_point_fwd(cu, cv, o, &u_c, &v_c);
		j = (v_c > 0.5 ? 2 : 0) | (u_c > 0.5 ? 1 : 0);
		map_point_fwd((double)p->x[i] / (PANEL_W - 1),
			      (double)p->y[i] / (PANEL_H - 1), o, &u, &vv);
		v->x[j] = (int)lround(u * (PANEL_W - 1));
		v->y[j] = (int)lround(vv * (PANEL_H - 1));
	}
}

static void visual_to_physical(const struct ksc_corners *v, const struct ksc_orient *o,
			       struct ksc_corners *p)
{
	for (int j = 0; j < 4; j++) {
		double cu = (j & 1) ? 1.0 : 0.0;
		double cv = (j & 2) ? 1.0 : 0.0;
		double pu_c, pv_c, pu, pv;
		int i;

		map_point_inv(cu, cv, o, &pu_c, &pv_c);
		i = (pv_c > 0.5 ? 2 : 0) | (pu_c > 0.5 ? 1 : 0);
		map_point_inv((double)v->x[j] / (PANEL_W - 1),
			      (double)v->y[j] / (PANEL_H - 1), o, &pu, &pv);
		p->x[i] = (int)lround(pu * (PANEL_W - 1));
		p->y[i] = (int)lround(pv * (PANEL_H - 1));
	}
}

static int print(const struct ksc_corners *c)
{
	for (int i = 0; i < 4; i++)
		printf("%s%d %d", i ? " " : "", c->x[i], c->y[i]);
	printf("\n");
	return 0;
}

static int parse(char **argv, struct ksc_corners *c)
{
	for (int i = 0; i < 4; i++) {
		char *end1, *end2;

		c->x[i] = (int)strtol(argv[2 * i], &end1, 10);
		c->y[i] = (int)strtol(argv[1 + 2 * i], &end2, 10);
		if (*end1 || *end2) {
			fprintf(stderr, "not a number\n");
			return -1;
		}
	}
	return 0;
}

/* The LUT image to a file and the register writes to stdout, for checks
 * against the vendor code (tools/ksc/check-ksc-apply.py). */
static int plan_to(const char *path, const struct ksc_corners *c)
{
	static uint8_t image[KSC_LUT_MAX];
	struct reg r[MAX_REGS];
	struct ksc_lut lut;
	FILE *f;
	int n;

	if (is_full(c)) {
		n = plan(NULL, 0, r);
	} else {
		if (!valid(c) || ksc_lut_build(c, PANEL_W, PANEL_H, image, &lut)) {
			fprintf(stderr, "corners out of range or not a convex shape\n");
			return 1;
		}
		f = fopen(path, "wb");
		if (!f || fwrite(image, 1, lut.size, f) != lut.size || fclose(f)) {
			fprintf(stderr, "%s: %s\n", path, strerror(errno));
			return 1;
		}
		n = plan(&lut, (uint32_t)LUT_PHYS, r);
	}
	for (int i = 0; i < n; i++)
		printf("%03x %08x %08x\n", r[i].offset, r[i].set, r[i].clear);
	return 0;
}

static int parse_int_range(const char *s, int min, int max, int *out)
{
	char *end = NULL;
	long v = strtol(s, &end, 10);

	if (!*s || *end || v < min || v > max)
		return -1;
	*out = (int)v;
	return 0;
}

int main(int argc, char **argv)
{
	struct ksc_corners c;
	struct ksc_orient o;

	if (argc == 2 && !strcmp(argv[1], "get")) {
		struct ksc_corners vis;

		load(&c);
		load_orient(&o);
		physical_to_visual(&c, &o, &vis);
		return print(&vis);
	}
	if (argc == 2 && !strcmp(argv[1], "apply")) {
		load(&c);
		load_orient(&o);
		return apply(&c, &o) ? 1 : 0;
	}
	if (argc == 2 && !strcmp(argv[1], "watch"))
		return watch();
	if (argc == 11 && !strcmp(argv[1], "plan"))
		return parse(argv + 3, &c) ? 2 : plan_to(argv[2], &c);
	if (argc == 2 && !strcmp(argv[1], "reset")) {
		c = full;
		if (store(&c))
			return 1;
		load_orient(&o);
		return geteuid() == 0 && apply(&c, &o) ? 1 : 0;
	}
	if (argc == 10 && !strcmp(argv[1], "set")) {
		struct ksc_corners vis;

		if (parse(argv + 2, &vis))
			return 2;
		load_orient(&o);
		visual_to_physical(&vis, &o, &c);
		if (!valid(&c)) {
			fprintf(stderr, "corners out of range or not a convex shape\n");
			return 1;
		}
		if (store(&c))
			return 1;
		return geteuid() == 0 && apply(&c, &o) ? 1 : 0;
	}
	if (argc == 3 && !strcmp(argv[1], "flip-h")) {
		load_orient(&o);
		if (!strcmp(argv[2], "get")) {
			printf("%d\n", o.flip_h);
			return 0;
		}
		if (parse_int_range(argv[2], 0, 1, &o.flip_h))
			return 2;
		if (store_orient(&o))
			return 1;
		load(&c);
		return geteuid() == 0 && apply(&c, &o) ? 1 : 0;
	}
	if (argc == 3 && !strcmp(argv[1], "flip-v")) {
		load_orient(&o);
		if (!strcmp(argv[2], "get")) {
			printf("%d\n", o.flip_v);
			return 0;
		}
		if (parse_int_range(argv[2], 0, 1, &o.flip_v))
			return 2;
		if (store_orient(&o))
			return 1;
		load(&c);
		return geteuid() == 0 && apply(&c, &o) ? 1 : 0;
	}
	if (argc == 3 && !strcmp(argv[1], "rotate")) {
		load_orient(&o);
		if (!strcmp(argv[2], "get")) {
			printf("%d\n", o.rotate);
			return 0;
		}
		if (parse_int_range(argv[2], 0, 3, &o.rotate))
			return 2;
		if (store_orient(&o))
			return 1;
		load(&c);
		return geteuid() == 0 && apply(&c, &o) ? 1 : 0;
	}
	if (argc == 3 && !strcmp(argv[1], "auto")) {
		int v = 0;

		if (!strcmp(argv[2], "get")) {
			printf("%d\n", load_auto());
			return 0;
		}
		if (parse_int_range(argv[2], 0, 1, &v))
			return 2;
		return store_auto(v) ? 1 : 0;
	}
	if (argc == 3 && !strcmp(argv[1], "surface")) {
		int v = 0;

		if (!strcmp(argv[2], "get")) {
			printf("%d\n", load_surface());
			return 0;
		}
		if (parse_int_range(argv[2], 0, 2, &v))
			return 2;
		return store_surface(v) ? 1 : 0;
	}
	if (argc == 2 && !strcmp(argv[1], "tilt")) {
		double gx, gy, gz, raw, eff;
		int surface = load_surface();

		if (read_accel_g(&gx, &gy, &gz)) {
			fprintf(stderr, "tilt sensor unavailable\n");
			return 1;
		}
		pitch_from_accel(gx, gz, surface, &raw, &eff);
		corners_from_pitch(eff, &c);
		printf("g=(%+.3f, %+.3f, %+.3f) surface=%d raw=%.1f deg eff=%.1f deg corners=%d %d %d %d %d %d %d %d\n",
		       gx, gy, gz, surface, raw, eff,
		       c.x[0], c.y[0], c.x[1], c.y[1], c.x[2], c.y[2], c.x[3], c.y[3]);
		return 0;
	}
	fprintf(stderr, "usage: %s get | set X0 Y0 .. Y3 | reset | apply | watch"
		" | flip-h [get|0|1] | flip-v [get|0|1] | rotate [get|0..3]"
		" | auto [get|0|1] | plan FILE X0 .. Y3\n", argv[0]);
	return 2;
}
