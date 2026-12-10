/* SPDX-License-Identifier: GPL-2.0-only */
/* Contract for the fixed, captured HDR10 laboratory profile. */
#ifndef H726_HDR_REFERENCE_H
#define H726_HDR_REFERENCE_H
#include <stdint.h>

struct h726_hdr_reference_metadata {
        unsigned int pq, bt2020, bt2020_ncl, limited;
        unsigned int mastering_present, cll_present, dynamic_metadata;
        uint32_t max_cll, max_fall;
        uint32_t max_num, max_den, min_num, min_den;
};

static inline int h726_hdr_reference_supported(const struct h726_hdr_reference_metadata *m)
{
        return m && m->pq == 1 && m->bt2020 == 1 && m->bt2020_ncl == 1 && m->limited == 1 &&
               m->mastering_present == 1 && m->cll_present == 1 && !m->dynamic_metadata &&
               m->max_cll == 1000 && m->max_fall == 400 && m->max_den && m->min_den &&
               (uint64_t)m->max_num == (uint64_t)m->max_den * 1000 &&
               (uint64_t)m->min_num * 10000 == m->min_den;
}
#endif
