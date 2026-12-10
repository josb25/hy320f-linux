// SPDX-License-Identifier: GPL-2.0
/*
 * Keystone warp tables for the H726 KSC block; see ksc-lut.h.
 */
#include "ksc-lut.h"

#include <float.h>
#include <math.h>
#include <string.h>

static const double PI = 3.14159265358979323846;

/* Solves the n x n system a x = b in place (Gauss-Jordan with partial
 * pivoting); b becomes x. Returns -1 when singular. */
static int solve(int n, double a[8][8], double b[8])
{
	for (int col = 0; col < n; col++) {
		int pivot = col;

		for (int row = col + 1; row < n; row++)
			if (fabs(a[row][col]) > fabs(a[pivot][col]))
				pivot = row;
		if (fabs(a[pivot][col]) < 1e-12)
			return -1;
		if (pivot != col) {
			double t;

			for (int k = 0; k < n; k++) {
				t = a[col][k];
				a[col][k] = a[pivot][k];
				a[pivot][k] = t;
			}
			t = b[col];
			b[col] = b[pivot];
			b[pivot] = t;
		}
		for (int row = 0; row < n; row++) {
			double f;

			if (row == col)
				continue;
			f = a[row][col] / a[col][col];
			for (int k = col; k < n; k++)
				a[row][k] -= f * a[col][k];
			b[row] -= f * b[col];
		}
	}
	for (int row = 0; row < n; row++)
		b[row] /= a[row][row];
	return 0;
}

int ksc_homography_oriented(const struct ksc_corners *corners,
			    const struct ksc_orient *orient,
			    int src_w, int src_h, double m[9])
{
	/* Unit-square source coordinates for panel corners TL, TR, BL, BR
	 * under 0/90/180/270-degree clockwise rotation. */
	static const double rot_u[4][4] = {
		{ 0, 1, 0, 1 },
		{ 0, 0, 1, 1 },
		{ 1, 0, 1, 0 },
		{ 1, 1, 0, 0 },
	};
	static const double rot_v[4][4] = {
		{ 0, 0, 1, 1 },
		{ 1, 0, 1, 0 },
		{ 1, 1, 0, 0 },
		{ 0, 1, 0, 1 },
	};
	int rot = orient ? (orient->rotate & 3) : 0;
	int fh = orient && orient->flip_h;
	int fv = orient && orient->flip_v;
	double sx[4], sy[4];
	double a[8][8], b[8];

	if (src_w < 2 || src_h < 2)
		return -1;
	for (int i = 0; i < 4; i++) {
		double u = rot_u[rot][i];
		double v = rot_v[rot][i];
		if (fh)
			u = 1.0 - u;
		if (fv)
			v = 1.0 - v;
		sx[i] = u * (src_w - 1);
		sy[i] = v * (src_h - 1);
	}
	/* (x, y) on the panel to (sx, sy) in the source:
	 * sx = (h0 x + h1 y + h2) / (h6 x + h7 y + 1), likewise sy. */
	for (int i = 0; i < 4; i++) {
		double x = corners->x[i], y = corners->y[i];
		double *r = a[2 * i], *s = a[2 * i + 1];

		r[0] = x; r[1] = y; r[2] = 1; r[3] = 0; r[4] = 0; r[5] = 0;
		r[6] = -x * sx[i]; r[7] = -y * sx[i];
		b[2 * i] = sx[i];
		s[0] = 0; s[1] = 0; s[2] = 0; s[3] = x; s[4] = y; s[5] = 1;
		s[6] = -x * sy[i]; s[7] = -y * sy[i];
		b[2 * i + 1] = sy[i];
	}
	if (solve(8, a, b))
		return -1;
	memcpy(m, b, 8 * sizeof(double));
	m[8] = 1;
	return 0;
}

int ksc_homography(const struct ksc_corners *corners, int src_w, int src_h,
		   double m[9])
{
	return ksc_homography_oriented(corners, NULL, src_w, src_h, m);
}

int ksc_layout(const struct ksc_corners *corners, struct ksc_layout *layout)
{
	int min_x = corners->x[0], max_x = corners->x[0];
	int min_y = corners->y[0], max_y = corners->y[0];

	for (int i = 1; i < 4; i++) {
		min_x = corners->x[i] < min_x ? corners->x[i] : min_x;
		max_x = corners->x[i] > max_x ? corners->x[i] : max_x;
		min_y = corners->y[i] < min_y ? corners->y[i] : min_y;
		max_y = corners->y[i] > max_y ? corners->y[i] : max_y;
	}
	if (min_x < 0 || min_y < 0)
		return -1;
	layout->x0 = min_x / KSC_GRID_STEP * KSC_GRID_STEP;
	layout->y0 = min_y / KSC_GRID_STEP * KSC_GRID_STEP;
	layout->x1 = (max_x / KSC_GRID_STEP + 1) * KSC_GRID_STEP;
	layout->y1 = (max_y / KSC_GRID_STEP + 1) * KSC_GRID_STEP;
	layout->columns = (layout->x1 - layout->x0) / KSC_GRID_STEP + 1;
	layout->rows = (layout->y1 - layout->y0) / KSC_GRID_STEP + 1;
	layout->stride = (layout->columns + KSC_GRID_ALIGN - 1) /
			 KSC_GRID_ALIGN * KSC_GRID_ALIGN;
	return 0;
}

/* A source coordinate as the grid stores it. */
static uint32_t grid_value(float v)
{
	int fixed = (int)(v * 16.0f) + KSC_GRID_BIAS;

	if (fixed < 0)
		return 0;
	if (fixed > 0xffff)
		return 0xffff;
	return (uint32_t)fixed;
}

int ksc_lut_build_oriented(const struct ksc_corners *corners,
			   const struct ksc_orient *orient,
			   int src_w, int src_h,
			   uint8_t *buf, struct ksc_lut *lut)
{
	double m[9];
	uint32_t grid_bytes;

	if (ksc_homography_oriented(corners, orient, src_w, src_h, m) ||
	    ksc_layout(corners, &lut->layout))
		return -1;
	grid_bytes = (uint32_t)lut->layout.rows * lut->layout.stride * sizeof(uint32_t);
	lut->filter_offset = (grid_bytes + KSC_PAGE - 1) / KSC_PAGE * KSC_PAGE;
	lut->size = lut->filter_offset + 2 * KSC_PAGE;
	if (lut->size > KSC_LUT_MAX)
		return -1;
	memset(buf, 0, lut->size);
	ksc_grid(m, &lut->layout, (uint32_t *)buf);
	ksc_filters(corners, src_w, src_h, (int8_t *)(buf + lut->filter_offset));
	return 0;
}

int ksc_lut_build(const struct ksc_corners *corners, int src_w, int src_h,
		  uint8_t *buf, struct ksc_lut *lut)
{
	return ksc_lut_build_oriented(corners, NULL, src_w, src_h, buf, lut);
}

static double sinc(double x)
{
	return fabs(x) < 1e-9 ? 1.0 : sin(PI * x) / (PI * x);
}

void ksc_filter(double cutoff, int8_t taps[KSC_PHASES][KSC_TAPS])
{
	for (int p = 0; p < KSC_PHASES; p++) {
		double t = (double)p / KSC_PHASES, w[KSC_TAPS], sum = 0;
		int q[KSC_TAPS], total = 0, big = 1;

		/* Taps at source pixels -1, 0, 1, 2 around the position t. */
		for (int k = 0; k < KSC_TAPS; k++) {
			double x = (k - 1 - t) * cutoff;

			w[k] = fabs(x) < 2 ? sinc(x) * sinc(x / 2) : 0;
			sum += w[k];
		}
		for (int k = 0; k < KSC_TAPS; k++) {
			q[k] = (int)lround(128 * w[k] / sum);
			total += q[k];
			if (q[k] > q[big])
				big = k;
		}
		/* Rounding leftovers go to the largest tap: the sum stays 128. */
		q[big] += 128 - total;
		for (int k = 0; k < KSC_TAPS; k++)
			taps[p][k] = (int8_t)(q[k] < -128 ? -128 : q[k] > 127 ? 127 : q[k]);
	}
}

static double clamp_shrink(double s)
{
	return s < 0.5 ? 0.5 : s > 1 ? 1 : s;
}

void ksc_shrink(const struct ksc_corners *c, int src_w, int src_h, double *lo, double *hi)
{
	/* Top, bottom, left, right edge: corner pairs and the source length. */
	static const int edge[4][2] = { { 0, 1 }, { 2, 3 }, { 0, 2 }, { 1, 3 } };

	*lo = 1;
	*hi = 0;
	for (int e = 0; e < 4; e++) {
		int a = edge[e][0], b = edge[e][1];
		double len = hypot(c->x[b] - c->x[a], c->y[b] - c->y[a]);
		double s = clamp_shrink(len / (e < 2 ? src_w - 1 : src_h - 1));

		*lo = s < *lo ? s : *lo;
		*hi = s > *hi ? s : *hi;
	}
}

void ksc_filters(const struct ksc_corners *corners, int src_w, int src_h,
		 int8_t out[KSC_FILTER_BYTES])
{
	double lo, hi, cut[KSC_FILTERS];

	ksc_shrink(corners, src_w, src_h, &lo, &hi);
	cut[0] = hi;
	cut[1] = (lo + hi) / 2;
	cut[2] = lo;
	for (int f = 0; f < KSC_FILTERS; f++)
		ksc_filter(cut[f], (int8_t (*)[KSC_TAPS])(out + f * KSC_PHASES * KSC_TAPS));
}

void ksc_grid(const double m[9], const struct ksc_layout *layout, uint32_t *grid)
{
	memset(grid, 0, (size_t)layout->rows * layout->stride * sizeof(*grid));
	for (int j = 0; j < layout->rows; j++) {
		double y = layout->y0 + j * KSC_GRID_STEP;

		for (int i = 0; i < layout->columns; i++) {
			double x = layout->x0 + i * KSC_GRID_STEP;
			double w = m[6] * x + m[7] * y + m[8];
			float sx = 0, sy = 0;

			/* As the vendor library: a point at infinity gives 0. */
			if (fabs(w) > DBL_MIN) {
				sx = (float)((m[0] * x + m[1] * y + m[2]) / w);
				sy = (float)((m[3] * x + m[4] * y + m[5]) / w);
			}
			grid[j * layout->stride + i] =
				grid_value(sx) << 16 | grid_value(sy);
		}
	}
}
