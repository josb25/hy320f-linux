// SPDX-License-Identifier: GPL-2.0
/*
 * ksc-grid SRC_W SRC_H X0 Y0 X1 Y1 X2 Y2 X3 Y3
 *
 * Prints the grid's layout (x0 y0 x1 y1 columns rows stride) on stderr
 * and writes the KSC coordinate grid (ksc-lut.h) for these corners (top
 * left, top right, bottom left, bottom right, panel pixels) to stdout,
 * little-endian. For checks against the vendor library; host only.
 */
#include <stdio.h>
#include <stdlib.h>

#include "ksc-lut.h"

int main(int argc, char **argv)
{
	struct ksc_corners corners;
	struct ksc_layout layout;
	int v[10];
	double m[9];
	uint32_t *grid;
	size_t words;

	if (argc != 11) {
		fprintf(stderr, "usage: %s SRC_W SRC_H X0 Y0 X1 Y1 X2 Y2 X3 Y3\n", argv[0]);
		return 2;
	}
	for (int i = 0; i < 10; i++)
		v[i] = atoi(argv[i + 1]);
	for (int i = 0; i < 4; i++) {
		corners.x[i] = v[2 + 2 * i];
		corners.y[i] = v[3 + 2 * i];
	}
	if (ksc_homography(&corners, v[0], v[1], m) || ksc_layout(&corners, &layout)) {
		fprintf(stderr, "no quadrilateral\n");
		return 1;
	}
	fprintf(stderr, "%d %d %d %d %d %d %d\n", layout.x0, layout.y0, layout.x1, layout.y1,
		layout.columns, layout.rows, layout.stride);
	words = (size_t)layout.rows * layout.stride;
	grid = calloc(words, sizeof(*grid));
	if (!grid)
		return 1;
	ksc_grid(m, &layout, grid);
	/* The host is little-endian like the SoC (x86-64, arm64). */
	if (fwrite(grid, sizeof(*grid), words, stdout) != words)
		return 1;
	free(grid);
	return 0;
}
