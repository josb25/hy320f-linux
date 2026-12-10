// SPDX-License-Identifier: GPL-2.0-only
/* Stock vs-display metadata only. No mmap, MMIO, FIFO reads, or writes.
 * Ioctl sizes/offsets are from lib_dp_reg.so dp_reg_init, 0x1e3c.
 */
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <unistd.h>

int main(void)
{
        uint32_t count[2]={8,0};
        int fd=open("/dev/vs-display",O_RDONLY|O_CLOEXEC);

        if (fd<0) { perror("vs-display");return 1; }
        if (ioctl(fd,0x80085f01U,count)) { perror("region count");close(fd);return 1; }
        if (count[1]>64) { fprintf(stderr,"invalid region count\n");close(fd);return 1; }
        printf("regions=%u\n",count[1]);
        for (uint32_t i=0;i<count[1];i++) {
                uint32_t info[6]={24,i,0,0,0,0};
                if (ioctl(fd,0x80185f02U,info)) { perror("region info");close(fd);return 1; }
                printf("region=%u physical=%08x size=%08x\n",i,info[4],info[2]);
        }
        close(fd);
        return 0;
}
