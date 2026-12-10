// SPDX-License-Identifier: GPL-2.0-only
/* Cached wire history only. Never drains hardware or transmits a request. */
#include <fcntl.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <linux/h726-hdmi-mcu.h>
int main(int argc, char **argv)
{
        struct h726_hdmi_mcu_recent recent={0};
        int fd;
        FILE *out;
        if (argc!=2) { fprintf(stderr,"usage: %s NEW-output.recent\n",argv[0]);return 2; }
        fd=open("/dev/h726-hdmi-mcu",O_RDONLY|O_NONBLOCK|O_CLOEXEC);
        if (fd<0) { perror("MCU device");return 1; }
        if (ioctl(fd,H726_HDMI_MCU_RECENT,&recent)) { perror("cached history");close(fd);return 1; }
        close(fd);
        if (recent.count>H726_MCU_RECENT_COUNT) return 1;
        out=fopen(argv[1],"wbx");
        if (!out) { perror("new output file");return 1; }
        int failed=fwrite(&recent,sizeof(recent),1,out)!=1;
        if (fclose(out)) failed=1;
        printf("cached_count=%u overwritten=%u; no request sent\n",recent.count,recent.overwritten);
        for (unsigned int i=0;i<recent.count;i++) {
                const struct h726_hdmi_mcu_record *p=&recent.records[i];
                printf("sequence=%u type=%u length=%u\n",p->sequence,p->type,p->length);
        }
        return failed;
}
