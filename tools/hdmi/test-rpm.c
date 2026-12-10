// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include "h726-rpm.h"
#include "h726-hdmi-mcu.h"
#include "h726-mcu-history.h"

static void round_trip(unsigned int length, unsigned int type)
{
        struct h726_rpm_rx rx = {0};
        unsigned char payload[128];
        unsigned int words[34];
        int count, ret = 0;

        for (unsigned int i=0;i<sizeof(payload);i++) payload[i]=(i*31)^0xa5;
        count=h726_rpm_encode(255,type,payload,length,words,34);
        assert(count==2+(int)((length+3)/4));
        assert(words[0]==(0xa5U|(255U<<8)|(length<<24)|(type<<16)));
        assert(words[1]==0);
        for (int i=0;i<count;i++) {
                ret=h726_rpm_receive(&rx,words[i]);
                assert(ret==(i==count-1));
        }
        assert(rx.phase==H726_RPM_IDLE);
        assert(rx.message.sequence==255 && rx.message.type==type);
        assert(rx.message.length==length);
        assert(!memcmp(rx.message.payload,payload,length));
        if (length%4) assert(!(words[count-1]>>(8*(length%4))));
}

int main(void)
{
        struct h726_rpm_rx rx = {0};
        unsigned int words[34];
        unsigned char hpd[]={0x11,0x02,0x02,0x01};

        _Static_assert(sizeof(struct h726_hdmi_mcu_frame)==132,"ioctl ABI");
        _Static_assert(sizeof(struct h726_hdmi_mcu_stats)==56,"stats ABI");
        _Static_assert(H726_HDMI_MCU_SEND==0xc0845f01U,"stock ioctl command");
        _Static_assert(sizeof(struct h726_hdmi_mcu_record)==132,"wire record ABI");
        _Static_assert(sizeof(struct h726_hdmi_mcu_recent)==2120,"history ABI");
        for (unsigned int t=0;t<256;t++)
                for (unsigned int n=0;n<=128;n++) round_trip(n,t);
        {
                struct h726_mcu_history h={0},old;
                struct h726_hdmi_mcu_recent out;
                struct h726_rpm_message m={0};
                memset(&out,0xa5,sizeof(out));
                h726_mcu_history_snapshot(&h,&out);
                for (unsigned int i=0;i<sizeof(out);i++) assert(!((unsigned char *)&out)[i]);
                for (unsigned int i=0;i<100;i++) {
                        memset(m.payload,0xa5,sizeof(m.payload));
                        m.sequence=i;m.type=255-i;m.length=i%129;
                        assert(h726_mcu_history_add(&h,&m)==0);
                        h726_mcu_history_snapshot(&h,&out);
                        assert(out.count==(i<16?i+1:16));
                        assert(out.overwritten==(i<16?0:i-15));
                        for (unsigned int j=0;j<out.count;j++) {
                                const struct h726_hdmi_mcu_record *p=&out.records[j];
                                unsigned int seq=i+1-out.count+j;
                                assert(p->sequence==seq && p->type==255-seq && p->length==seq%129 && !p->reserved);
                                for (unsigned int k=0;k<128;k++) assert(p->payload[k]==(k<p->length?0xa5:0));
                        }
                }
                old=h;m.length=129;
                assert(h726_mcu_history_add(&h,&m)==-EINVAL && !memcmp(&old,&h,sizeof(h)));
                h.overwritten=~0U;m.length=0;
                assert(h726_mcu_history_add(&h,&m)==0 && h.overwritten==~0U);
        }
        assert(h726_rpm_encode(7,0,hpd,4,words,34)==3);
        assert(words[0]==0x040007a5 && words[1]==0 && words[2]==0x01020211);
        assert(h726_rpm_encode(0,0,hpd,129,words,34)==-EMSGSIZE);
        assert(h726_rpm_encode(0,0,NULL,1,words,34)==-EMSGSIZE);
        assert(h726_rpm_encode(0,0,NULL,0,words,1)==-ENOSPC);
        assert(h726_rpm_encode(0,0,NULL,UINT_MAX,words,34)==-EMSGSIZE);
        assert(h726_rpm_receive(&rx,0x12345678)==-EBADMSG);
        /* Oversized message: consume reserved and all 64 payload words;
         * embedded A5 patterns must not be accepted as a new frame.
         */
        assert(h726_rpm_receive(&rx,0xff0000a5)==-EMSGSIZE);
        assert(h726_rpm_receive(&rx,0)==0);
        for (int i=0;i<64;i++) assert(h726_rpm_receive(&rx,0x000000a5)==0);
        assert(rx.phase==H726_RPM_IDLE);
        assert(h726_rpm_receive(&rx,0x000000a5)==0);
        assert(h726_rpm_receive(&rx,0)==1);
        /* A timeout/reset discards partial state without synthesizing data. */
        assert(h726_rpm_receive(&rx,0x7f0000a5)==0);
        h726_rpm_reset(&rx);
        assert(h726_rpm_receive(&rx,0x000000a5)==0);
        assert(h726_rpm_receive(&rx,0)==1);
        {
                unsigned char command[128]={0x15,0x03,2};
                assert(h726_hdmi_command(command,3,0)==0);
                command[2]=3; assert(h726_hdmi_command(command,3,0)==-EINVAL);
                command[0]=0x11;command[1]=0x02;command[2]=2;command[3]=1;
                assert(h726_hdmi_command(command,4,0)==-EPERM);
                assert(h726_hdmi_command(command,4,1)==0);
                command[3]=2;assert(h726_hdmi_command(command,4,1)==-EINVAL);
                command[1]=0x01;command[2]=11;
                assert(h726_hdmi_command(command,67,1)==0);
                command[2]=12;assert(h726_hdmi_command(command,67,1)==-EINVAL);
                command[0]=5;command[1]=0;
                assert(h726_hdmi_command(command,4,1)==-EOPNOTSUPP);
        }
        puts("RPM framing: lengths 0..128, overflow/drop, reset and ioctl ABI passed");
        return 0;
}
