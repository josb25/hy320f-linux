// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <stdio.h>
#include "hdr-reference.h"

int main(void)
{
        const struct h726_hdr_reference_metadata valid={1,1,1,1,1,1,0,1000,400,1000,1,1,10000};
        struct h726_hdr_reference_metadata m=valid;
        assert(h726_hdr_reference_supported(&valid));
        assert(!h726_hdr_reference_supported(NULL));
        m.pq=0;assert(!h726_hdr_reference_supported(&m));m=valid;
        m.bt2020=0;assert(!h726_hdr_reference_supported(&m));m=valid;
        m.bt2020_ncl=0;assert(!h726_hdr_reference_supported(&m));m=valid;
        m.limited=0;assert(!h726_hdr_reference_supported(&m));m=valid;
        m.mastering_present=0;assert(!h726_hdr_reference_supported(&m));m=valid;
        m.cll_present=0;assert(!h726_hdr_reference_supported(&m));m=valid;
        m.dynamic_metadata=1;assert(!h726_hdr_reference_supported(&m));m=valid;
        m.max_cll=4000;assert(!h726_hdr_reference_supported(&m));m=valid;
        m.max_fall=1000;assert(!h726_hdr_reference_supported(&m));m=valid;
        m.max_den=0;assert(!h726_hdr_reference_supported(&m));m=valid;
        m.min_den=0;assert(!h726_hdr_reference_supported(&m));m=valid;
        m.max_num=999;assert(!h726_hdr_reference_supported(&m));m=valid;
        m.min_num=0;assert(!h726_hdr_reference_supported(&m));m=valid;
        m.max_num=2000;m.max_den=2;m.min_num=2;m.min_den=20000;
        assert(h726_hdr_reference_supported(&m));
        puts("HDR reference metadata: exact profile, equivalent rationals and unsupported/missing metadata checks passed");
        return 0;
}
