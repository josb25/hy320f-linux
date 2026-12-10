// SPDX-License-Identifier: GPL-2.0-only
/* One EDID read request. Does not publish EDID, change HPD, or send CEC.
 * Saves received records for offline correlation; does not claim readback.
 */
#include <endian.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include <linux/h726-hdmi-mcu.h>

static double now(void)
{
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC,&ts);
        return ts.tv_sec+ts.tv_nsec/1e9;
}

int main(int argc,char **argv)
{
        struct h726_hdmi_mcu_stats stats;
        struct h726_hdmi_mcu_recent recent;
        struct h726_hdmi_mcu_frame frame={0};
        char *end;
        long port;
        int fd,result=1;
        FILE *out;
        unsigned int received=0;
        int queue_empty=0;
        double deadline;

        setbuf(stdout,NULL);
        if (argc!=3) { fprintf(stderr,"usage: %s port[0..2] NEW-output.records\n",argv[0]);return 2; }
        errno=0;port=strtol(argv[1],&end,10);
        if (errno || end==argv[1] || *end || port<0 || port>2) return 2;
        fd=open("/dev/h726-hdmi-mcu",O_RDWR|O_NONBLOCK|O_CLOEXEC);
        if (fd<0) { perror("MCU device unavailable");return 1; }
        if (ioctl(fd,H726_HDMI_MCU_STATS,&stats)) { perror("statistics");goto close_device; }
        if (!(stats.flags&H726_MCU_TX_ALLOWED) ||
            (stats.flags&(H726_MCU_DEAD|H726_MCU_TX_POISONED|H726_MCU_RX_FAULT|H726_MCU_CONTROL_ALLOWED))) {
                fprintf(stderr,"Transport not ready: flags=%x; no request sent\n",stats.flags);
                goto close_device;
        }
        /* Refuse older drivers that silently discard nonzero wire types. */
        if (ioctl(fd,H726_HDMI_MCU_RECENT,&recent)) { perror("wire-history ABI");goto close_device; }
        /* Exclude stale queued events from this request's evidence. */
        for (unsigned int i=0;i<32;i++) {
                ssize_t n=read(fd,&frame,sizeof(frame));
                if (n<0 && errno==EAGAIN) { queue_empty=1;break; }
                if (n!=(ssize_t)sizeof(frame)) { perror("initial queue");goto close_device; }
        }
        if (!queue_empty) {
                fprintf(stderr,"Initial queue remained busy; no request sent\n");
                goto close_device;
        }
        out=fopen(argv[2],"wbx");
        if (!out) { perror("new output file");goto close_device; }
        memset(&frame,0,sizeof(frame));
        frame.length=htole32(3);
        frame.payload[0]=0x15;frame.payload[1]=0x03;frame.payload[2]=port;
        if (ioctl(fd,H726_HDMI_MCU_SEND,&frame)) { perror("EDID request");goto close_output; }
        puts("One EDID read request queued; waiting up to 3 seconds for records");
        deadline=now()+3;
        while (received<16 && now()<deadline) {
                struct pollfd p={.fd=fd,.events=POLLIN};
                int ready=poll(&p,1,100);
                ssize_t n;
                if (ready<0 && errno==EINTR) continue;
                if (ready<0) { perror("poll");goto close_output; }
                if (p.revents&(POLLERR|POLLHUP|POLLNVAL)) { fprintf(stderr,"Transport stopped\n");goto close_output; }
                if (!(p.revents&POLLIN)) continue;
                n=read(fd,&frame,sizeof(frame));
                if (n<0 && errno==EAGAIN) continue;
                if (n!=(ssize_t)sizeof(frame) || le32toh(frame.length)>128) {
                        fprintf(stderr,"Invalid received record\n");goto close_output;
                }
                if (fwrite(&frame,sizeof(frame),1,out)!=1) { perror("save record");goto close_output; }
                printf("record %u length=%u command=%02x%02x\n",++received,
                       le32toh(frame.length),frame.payload[1],frame.payload[0]);
        }
        printf("records=%u; correlation/reassembly still required\n",received);
        result=received ? 0 : 1;
close_output:
        if (fclose(out)) result=1;
close_device:
        close(fd);
        return result;
}
