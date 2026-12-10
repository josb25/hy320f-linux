// SPDX-License-Identifier: GPL-2.0-only
/* Arithmetic fixtures, not a claim of verified hardware register semantics. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "h726-hdmirx-core.h"
#include "fixtures/h726-2026-11-12.h"

static void be16(rx_u8 *p, unsigned int v)
{
        p[0] = v >> 8; p[1] = v;
}

static struct h726_rx_snapshot fixture(void)
{
        struct h726_rx_snapshot s = {0};
        unsigned int counter = 44132;
        s.link[1] = 0x20; s.phy_status = 4; s.link[0x37a] = 1;
        s.link[0xc9] = 15;
        for (unsigned int i = 0; i < 4; i++) s.link[0xca+i] = counter >> (8*i);
        be16(s.link+0x28,2200); be16(s.link+0x2a,1920);
        be16(s.link+0x34,1125); be16(s.link+0x36,1080);
        be16(s.link+0x30,44); be16(s.link+0x3c,5);
        be16(s.link+0x2c,192); be16(s.link+0x2e,0); be16(s.link+0x3e,36);
        s.link[0xa1]=12; s.link[0x111]=0x40;
        return s;
}

int main(void)
{
        struct h726_rx_snapshot s = fixture();
        struct h726_rx_timing t = {0};
        assert(h726_rx_decode(&s,0,&t)==0);
        assert(t.width==1920 && t.height==1080 && t.htotal==2200 && t.vtotal==1125);
        assert(t.hfront==88 && t.hsync==44 && t.hback==148);
        assert(t.vfront==4 && t.vsync==5 && t.vback==36);
        assert(t.hpositive && t.vpositive);
        assert(t.tmds_hz>148490000 && t.tmds_hz<148510000);
        assert(h726_rx_decode(&s,1,&t)==-ENOLINK);
        assert(h726_rx_decode(&s,3,&t)==-EINVAL);
        s.link[1]=0; assert(h726_rx_decode(&s,0,&t)==-ENOLINK);
        s=fixture(); s.phy_status=0; assert(h726_rx_decode(&s,0,&t)==-ENOLINK);
        s=fixture(); memset(s.link+0xca,0,4); assert(h726_rx_decode(&s,0,&t)==-ENOLINK);
        s=fixture(); s.link[0xc9]=25; assert(h726_rx_decode(&s,0,&t)==-ERANGE);
        s=fixture(); be16(s.link+0x28,1000); assert(h726_rx_decode(&s,0,&t)==-ERANGE);
        s=fixture(); be16(s.link+0x2e,193); assert(h726_rx_decode(&s,0,&t)==-ERANGE);
        s=fixture(); be16(s.link+0x3e,65535); assert(h726_rx_decode(&s,0,&t)==-ERANGE);
        s=fixture(); s.link[0xa1]|=1; assert(h726_rx_decode(&s,0,&t)==-EOPNOTSUPP);
        s=fixture(); s.link[0x111]=0x50; assert(h726_rx_decode(&s,0,&t)==-EOPNOTSUPP);
        /* Observed stock RGB12 input: status is meaningful, but the initial
         * kernel observer must not label its TMDS clock as an 8-bit pixel clock.
         */
        assert(h726_rx_present(&h726_locked_rgb12,2)==1);
        assert(h726_rx_locked(&h726_locked_rgb12));
        assert(h726_rx_decode(&h726_locked_rgb12,2,&t)==-EOPNOTSUPP);
        assert(h726_rx_decode(&h726_locked_rgb12,0,&t)==-ENOLINK);
        /* Unplugged stock fields contain stale/garbage timing measurements. */
        assert(h726_rx_present(&h726_unplugged,2)==0);
        assert(!h726_rx_locked(&h726_unplugged));
        assert(h726_rx_decode(&h726_unplugged,2,&t)==-ENOLINK);
        puts("HDMI timing arithmetic: synthetic and observed fixtures passed");
        return 0;
}
