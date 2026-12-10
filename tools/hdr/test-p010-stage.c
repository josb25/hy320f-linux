// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "p010-stage.h"

int main(void)
{
        unsigned char src[2048],dst[1026];
        for (unsigned int value=0;value<1024;value++) {
                unsigned int word=(value<<6)|0x3f;
                src[2*value]=word&255;src[2*value+1]=word>>8;
        }
        memset(dst,0x5a,sizeof(dst));
        assert(!h726_p010_row_to_nv12(dst+1,1024,src,sizeof(src),1024));
        for (unsigned int value=0;value<1024;value++) assert(dst[value+1]==value/4);
        assert(dst[0]==0x5a && dst[1025]==0x5a);
        memset(dst,0x5a,sizeof(dst));
        assert(h726_p010_row_to_nv12(dst,1023,src,sizeof(src),1024)==-EINVAL);
        assert(h726_p010_row_to_nv12(dst,1024,src,2047,1024)==-EINVAL);
        assert(h726_p010_row_to_nv12(NULL,1024,src,sizeof(src),1024)==-EINVAL);
        for (unsigned int i=0;i<sizeof(dst);i++) assert(dst[i]==0x5a);
        assert(!h726_p010_row_to_nv12(NULL,0,NULL,0,0));
        assert(h726_linear_plane_fits(100,0,10,10,10));
        assert(h726_linear_plane_fits(100,1,10,9,10));
        assert(!h726_linear_plane_fits(100,1,10,10,10));
        assert(!h726_linear_plane_fits(100,101,10,10,1));
        assert(!h726_linear_plane_fits(UINT64_MAX,1,UINT64_MAX,1,2));
        assert(h726_linear_plane_fits(UINT64_MAX,0,UINT64_MAX,UINT64_MAX,1));
        assert(!h726_linear_plane_fits(100,0,0,1,1));
        assert(!h726_linear_plane_fits(100,0,1,1,0));
        puts("P010 staging: all 1024 input codes, padding bits, bounds and no-write failures passed");
        return 0;
}
