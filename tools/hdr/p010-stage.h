/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef H726_P010_STAGE_H
#define H726_P010_STAGE_H
#include <errno.h>
#include <stddef.h>
#include <stdint.h>

/* Subtraction/division avoids overflowing offset + pitch * rows. */
static inline int h726_linear_plane_fits(uint64_t object_bytes, uint64_t offset,
                                        uint64_t pitch, uint64_t row_bytes,
                                        uint64_t rows)
{
        if (!rows || !row_bytes || pitch < row_bytes || offset > object_bytes ||
            row_bytes > object_bytes-offset) return 0;
        return rows-1 <= (object_bytes-offset-row_bytes)/pitch;
}

/* P010LE stores ten significant bits in bits 15..6 of each little-endian
 * word. Taking the high byte deliberately reduces PQ precision to eight
 * bits for the existing NV12-only experimental scanout path. No tone mapping
 * or transfer conversion occurs here. Source and destination must not alias.
 */
static inline int h726_p010_row_to_nv12(unsigned char *dst, size_t dst_bytes,
                                       const unsigned char *src, size_t src_bytes,
                                       size_t pixels)
{
        size_t x;
        if ((!dst || !src) && pixels) return -EINVAL;
        if (pixels>dst_bytes || pixels>src_bytes/2) return -EINVAL;
        for (x=0;x<pixels;x++) dst[x]=src[2*x+1];
        return 0;
}
#endif
