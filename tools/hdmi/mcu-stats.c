// SPDX-License-Identifier: GPL-2.0-only
/* Read cached transport statistics only. No MCU messages or MMIO accesses. */
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <linux/h726-hdmi-mcu.h>

int main(int argc, char **argv)
{
        struct h726_hdmi_mcu_stats stats = {0};
        int fd;

        if (argc != 1) {
                fprintf(stderr,"usage: %s (statistics only; no messages sent)\n",argv[0]);
                return 2;
        }
        fd=open("/dev/h726-hdmi-mcu",O_RDONLY|O_NONBLOCK|O_CLOEXEC);
        if (fd<0) { perror("MCU device unavailable"); return 1; }
        if (ioctl(fd,H726_HDMI_MCU_STATS,&stats)) {
                perror("MCU statistics"); close(fd); return 1;
        }
        close(fd);
        printf("{\"flags\":%u,\"rx_frames\":%"PRIu64",\"rx_dropped\":%"PRIu64
               ",\"rx_bad\":%"PRIu64",\"rx_expired\":%"PRIu64
               ",\"tx_frames\":%"PRIu64",\"tx_errors\":%"PRIu64"}\n",
               stats.flags,(uint64_t)stats.rx_frames,(uint64_t)stats.rx_dropped,
               (uint64_t)stats.rx_bad,(uint64_t)stats.rx_expired,
               (uint64_t)stats.tx_frames,(uint64_t)stats.tx_errors);
        return 0;
}
