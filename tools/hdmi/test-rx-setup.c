// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "h726-rx-setup.h"

struct fake {
        unsigned char memory[3][0x2000];
        unsigned char touched[3][0x2000];
        unsigned int calls;
        int fail_at;
        int print;
};
static struct fake fake;

static int update(void *context,unsigned int bank,unsigned int offset,rx_u8 mask,rx_u8 value)
{
        struct fake *f=context;
        if ((int)f->calls++==f->fail_at) return -EIO;
        if (f->print) printf("O %u %x %x %x\n",bank,offset,mask,value);
        f->memory[bank][offset]=(f->memory[bank][offset]&~mask)|value;
        if (f->print) printf("W %u %x %x\n",bank,offset,f->memory[bank][offset]);
        f->touched[bank][offset]=1;
        return 0;
}

int main(int argc,char **argv)
{
        struct h726_rx_setup_io io={&fake,H726_RX_OWN_ALL,update};
        struct h726_rx_setup_op invalid[]={{0,0,255,1},{0x2000,1,255,1}};
        rx_u16 coefficient[4]={0,876,36,42};
        fake.fail_at=-1;
        if (argc==8 && !strcmp(argv[1],"eq")) {
                unsigned int auto_eq=strtoul(argv[2],NULL,0),seed=strtoul(argv[3],NULL,0);
                if (auto_eq>1 || seed>255) return 2;
                for (unsigned int i=0;i<4;i++) {
                        unsigned long v=strtoul(argv[4+i],NULL,0);
                        if (v>1023) return 2;
                        coefficient[i]=v;
                }
                memset(fake.memory,seed,sizeof(fake.memory));fake.print=1;
                if (h726_rx_apply_eq_setup(&io,coefficient,auto_eq)) return 1;
                for (unsigned int b=0;b<3;b++)
                        for (unsigned int o=0;o<0x2000;o++)
                                if (fake.touched[b][o]) printf("B %u %x %x\n",b,o,fake.memory[b][o]);
                return 0;
        }
        if (argc==4) {
                unsigned int mode=strtoul(argv[1],NULL,0),average=strtoul(argv[2],NULL,0);
                unsigned int seed=strtoul(argv[3],NULL,0);
                if (mode>3 || average>63 || seed>255) return 2;
                memset(fake.memory,seed,sizeof(fake.memory));fake.print=1;
                if (h726_rx_apply_static_setup(&io,mode,average)) return 1;
                for (unsigned int b=0;b<3;b++)
                        for (unsigned int o=0;o<0x2000;o++)
                                if (fake.touched[b][o]) printf("B %u %x %x\n",b,o,fake.memory[b][o]);
                return 0;
        }
        assert(argc==1);
        io.owned_banks=(1<<H726_RX_PHY)|(1<<H726_RX_LINK);
        assert(h726_rx_apply_static_setup(&io,2,50)==-EACCES && !fake.calls);
        io.owned_banks=H726_RX_OWN_ALL;
        assert(h726_rx_apply_ops(&io,invalid,2)==-ERANGE && !fake.calls);
        invalid[1].bank=3;
        assert(h726_rx_apply_ops(&io,invalid,2)==-EINVAL && !fake.calls);
        assert(h726_rx_apply_static_setup(&io,4,50)==-EINVAL && !fake.calls);
        assert(h726_rx_apply_static_setup(&io,2,64)==-EINVAL && !fake.calls);
        assert(h726_rx_apply_ops(NULL,invalid,2)==-EINVAL && !fake.calls);
        assert(h726_rx_apply_ops(&io,NULL,1)==-EINVAL && !fake.calls);
        assert(h726_rx_apply_ops(&io,invalid,257)==-EINVAL && !fake.calls);
        invalid[1]=(struct h726_rx_setup_op){0,0,1,2};
        assert(h726_rx_apply_ops(&io,invalid,2)==-EINVAL && !fake.calls);
        invalid[1]=(struct h726_rx_setup_op){0,0,0,0};
        assert(h726_rx_apply_ops(&io,invalid,2)==-EINVAL && !fake.calls);
        invalid[1]=(struct h726_rx_setup_op){0x100,H726_RX_APLL,255,0};
        assert(h726_rx_apply_ops(&io,invalid,2)==-ERANGE && !fake.calls);
        fake.fail_at=5;
        assert(h726_rx_apply_static_setup(&io,2,50)==-EIO && fake.calls==6);
        fake.calls=0;fake.fail_at=-1;
        assert(h726_rx_apply_static_setup(&io,2,50)==0 && fake.calls==H726_RX_STATIC_COUNT);
        fake.calls=0;
        io.owned_banks=0;
        assert(h726_rx_apply_eq_setup(&io,coefficient,1)==-EACCES && !fake.calls);
        io.owned_banks=1<<H726_RX_PHY;
        coefficient[3]=1024;
        assert(h726_rx_apply_eq_setup(&io,coefficient,1)==-ERANGE && !fake.calls);
        coefficient[3]=42;
        assert(h726_rx_apply_eq_setup(&io,coefficient,2)==-EINVAL && !fake.calls);
        assert(h726_rx_apply_eq_setup(&io,NULL,1)==-EINVAL && !fake.calls);
        assert(h726_rx_apply_eq_setup(&io,coefficient,1)==0 && fake.calls==39);
        fake.calls=0;fake.fail_at=7;
        assert(h726_rx_apply_eq_setup(&io,coefficient,1)==-EIO && fake.calls==8);
        fake.calls=0;fake.fail_at=-1;
        assert(h726_rx_apply_eq_setup(&io,coefficient,0)==0 && fake.calls==36);
        puts("Static/EQ setup: all-bank preflight, bounds, phase limits and callback failure passed");
        return 0;
}
