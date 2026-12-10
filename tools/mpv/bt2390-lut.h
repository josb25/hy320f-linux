/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* CPU table for mpv's static BT.2390 curve; independent of GPU/device state. */
#ifndef H726_BT2390_LUT_H
#define H726_BT2390_LUT_H
#include <math.h>
#include <stddef.h>

#define H726_BT2390_LUT_SIZE 4096

static inline double h726_pq_encode_nits(double nits)
{
    double x = pow(nits / 10000.0, 2610.0 / 16384.0);
    return pow((3424.0 / 4096.0 + 2413.0 / 128.0 * x) /
               (1.0 + 2392.0 / 128.0 * x), 2523.0 / 32.0);
}

static inline double h726_pq_decode_nits(double pq)
{
    double x = pow(pq, 32.0 / 2523.0);
    return 10000.0 * pow(fmax(x - 3424.0 / 4096.0, 0.0) /
                        (2413.0 / 128.0 - 2392.0 / 128.0 * x),
                        16384.0 / 2610.0);
}

static inline int h726_bt2390_lut(float *out, size_t count,
                                 double source_nits, double target_nits)
{
    double peak, maximum, knee;
    size_t i;

    if (!out || count != H726_BT2390_LUT_SIZE || !isfinite(source_nits) ||
        !isfinite(target_nits) || source_nits < 100 || source_nits > 10000 ||
        target_nits < 48 || target_nits >= source_nits)
        return -1;
    peak = h726_pq_encode_nits(source_nits);
    maximum = h726_pq_encode_nits(target_nits) / peak;
    knee = 1.5 * maximum - 0.5;
    for (i = 0; i < count; i++) {
        /* Square-root grid preserves dark detail without per-pixel PQ powers. */
        double u = (double)i / (count - 1);
        double input = source_nits * u * u;
        double q = h726_pq_encode_nits(input) / peak;
        if (q >= knee) {
            double t = (q - knee) / (1.0 - knee);
            double t2 = t * t, t3 = t2 * t;
            q = (2*t3 - 3*t2 + 1) * knee +
                (t3 - 2*t2 + t) * (1 - knee) +
                (-2*t3 + 3*t2) * maximum;
        }
        out[i] = h726_pq_decode_nits(q * peak) / target_nits;
    }
    return 0;
}
#endif
