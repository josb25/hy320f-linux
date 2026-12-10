/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Keystone warp tables for the H726 KSC block (docs/keystone.md).
 *
 * The KSC resamples the picture through a coordinate grid: for every
 * 8th panel pixel in x and y within the corners' bounding box it holds
 * the source position, in 1/16 pixels. The grid comes from a projective
 * map (homography) that takes the four corners the picture should have
 * on the panel to the corners of the source picture.
 *
 * Reimplemented from the behaviour of Android's libksc.so and checked
 * against it (tools/ksc/check-ksc-native.py); no vendor code.
 */
#ifndef HY320F_KSC_LUT_H
#define HY320F_KSC_LUT_H

#include <stdint.h>

/* Grid spacing, in panel pixels. */
#define KSC_GRID_STEP 8
/* Grid rows are padded to a multiple of this many entries. */
#define KSC_GRID_ALIGN 16
/* Source coordinates are stored with this offset, in 1/16 pixels. */
#define KSC_GRID_BIAS 0x200

/* Where the source picture's corners go on the panel, in pixels:
 * top left, top right, bottom left, bottom right. */
struct ksc_corners {
	int x[4];
	int y[4];
};

/* Display orientation applied on top of keystone:
 * rotate: 0 = 0 deg, 1 = 90 deg, 2 = 180 deg, 3 = 270 deg clockwise
 * flip_h / flip_v: 0 or 1 (applied after rotation). */
struct ksc_orient {
	int rotate;
	int flip_h;
	int flip_v;
};

/*
 * The map from panel pixels to source pixels, row-major 3x3:
 * src = (m0 x + m1 y + m2, m3 x + m4 y + m5) / (m6 x + m7 y + m8).
 * Corner i goes to the source corner i of a src_w x src_h picture.
 * Returns 0, or -1 when the corners don't make a quadrilateral.
 */
int ksc_homography(const struct ksc_corners *corners, int src_w, int src_h,
		   double m[9]);

/* Same as ksc_homography, with rotation and horizontal/vertical flip. */
int ksc_homography_oriented(const struct ksc_corners *corners,
			    const struct ksc_orient *orient,
			    int src_w, int src_h, double m[9]);

/* Where the grid lies on the panel: the corners' bounding box, x0 and
 * y0 rounded down to KSC_GRID_STEP, x1 and y1 the next step after the
 * largest coordinate. */
struct ksc_layout {
	int x0, y0, x1, y1;
	int columns;	/* used entries per row: (x1 - x0) / step + 1 */
	int rows;	/* (y1 - y0) / step + 1 */
	int stride;	/* entries per row in memory */
};

/* The grid's layout for these corners (all at or right of and below 0).
 * Returns -1 for a negative coordinate. */
int ksc_layout(const struct ksc_corners *corners, struct ksc_layout *layout);

/*
 * Fills the grid: layout->rows rows of layout->stride words,
 * (x << 16 | y) with x and y the source position in 1/16 pixels plus
 * KSC_GRID_BIAS, clamped to 0..0xffff; the padding of each row is 0.
 */
void ksc_grid(const double m[9], const struct ksc_layout *layout, uint32_t *grid);

/*
 * The interpolation filters the KSC resamples with: KSC_FILTERS tables,
 * sharpest first, of KSC_PHASES sub-pixel phases of KSC_TAPS signed taps
 * that sum to 128. They sit on the 4 KiB page after the grid.
 *
 * Our own design, not the vendor's: a Lanczos-2 kernel stretched by
 * 1 / cutoff, so a shrunk picture is low-pass filtered first. The vendor
 * tables have the same shape and differ by a few 1/128.
 */
#define KSC_PHASES 16
#define KSC_TAPS 4
#define KSC_FILTERS 3
#define KSC_FILTER_BYTES (KSC_FILTERS * KSC_PHASES * KSC_TAPS)

/* One table for a cutoff in (0, 1]: 1 passes everything, 0.5 halves the
 * bandwidth (a picture shrunk to half). */
void ksc_filter(double cutoff, int8_t taps[KSC_PHASES][KSC_TAPS]);

/* How much the corners shrink the picture: the shortest and the longest
 * edge relative to the source's, each clamped to [0.5, 1]. */
void ksc_shrink(const struct ksc_corners *corners, int src_w, int src_h,
		double *lo, double *hi);

/* All KSC_FILTERS tables for these corners: cutoffs hi, (lo + hi) / 2, lo. */
void ksc_filters(const struct ksc_corners *corners, int src_w, int src_h,
		 int8_t out[KSC_FILTER_BYTES]);

/*
 * The LUT image the KSC reads: the grid, then the filters on the next
 * 4 KiB page, then a zero page (the vendor points a register at it).
 */
#define KSC_PAGE 4096
#define KSC_LUT_MAX (256 * 1024)

struct ksc_lut {
	struct ksc_layout layout;
	uint32_t filter_offset;	/* bytes from the start of the image */
	uint32_t size;		/* bytes in use, including the zero page */
};

/* Builds the image for corners on a src_w x src_h source into buf
 * (KSC_LUT_MAX bytes). Returns 0, or -1 for corners it can't map. */
int ksc_lut_build(const struct ksc_corners *corners, int src_w, int src_h,
		  uint8_t *buf, struct ksc_lut *lut);

/* Same as ksc_lut_build, with rotation and horizontal/vertical flip. */
int ksc_lut_build_oriented(const struct ksc_corners *corners,
			   const struct ksc_orient *orient,
			   int src_w, int src_h,
			   uint8_t *buf, struct ksc_lut *lut);

#endif
