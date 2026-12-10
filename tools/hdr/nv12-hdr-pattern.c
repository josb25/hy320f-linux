// SPDX-License-Identifier: GPL-2.0-only
/* Bounded, restoring KMS pattern test for the opt-in fixed HDR reference.
 * Build: aarch64-linux-gnu-gcc -O2 -Wall -Wextra -Werror
 *   -I/usr/include/libdrm nv12-plane.c -ldrm -o nv12-plane
 * --list reads only; --run needs DRM master (leave the compositor first).
 */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <drm_fourcc.h>

#include "../svp/svp-kms.h"
#include "pq-pattern.h"
#include "kms-colors.h"

struct frame {
        uint32_t handle, fb;
        uint64_t size;
        void *map;
};
static volatile sig_atomic_t interrupted;

static void on_signal(int signo)
{
        (void)signo;
        interrupted = 1;
}

static int make_frame(int fd, struct frame *f, int kind)
{
        struct drm_mode_create_dumb create = { .width = W, .height = HP * 3 / 2,
                                               .bpp = 8 };
        struct drm_mode_map_dumb map;
        uint32_t handles[4], pitches[4], offsets[4] = { 0, W * HP, 0, 0 };
        unsigned char *y, *uv;
        unsigned int row, x;

        if (drmIoctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &create))
                return -1;
        f->handle = create.handle;
        f->size = create.size;
        if (create.pitch != W || f->size < W * HP * 3 / 2) {
                errno = EINVAL;
                return -1;
        }
        map = (struct drm_mode_map_dumb){ .handle = f->handle };
        if (drmIoctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &map))
                return -1;
        f->map = mmap(NULL, f->size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, map.offset);
        if (f->map == MAP_FAILED) {
                f->map = NULL;
                return -1;
        }
        y = f->map;
        uv = y + W * HP;
        const unsigned char (*bars)[3] = kind == 3 ? h726_pq_colors : h726_pq_gray;
        memset(y, kind == 1 ? h726_pq_gray[7][0] : 16, W * HP);
        memset(uv, 128, W * HP / 2);
        if (kind == 0 || kind == 3) {
                for (row = 0; row < H; row++)
                        for (x = 0; x < W; x++)
                                y[row * W + x] = bars[x / (W / 8)][0];
                for (row = 0; row < H / 2; row++)
                        for (x = 0; x < W; x += 2) {
                                uv[row * W + x] = bars[x / (W / 8)][1];
                                uv[row * W + x + 1] = bars[x / (W / 8)][2];
                        }
        }
        handles[0] = handles[1] = f->handle;
        handles[2] = handles[3] = 0;
        pitches[0] = pitches[1] = W;
        pitches[2] = pitches[3] = 0;
        return drmModeAddFB2(fd, W, H, DRM_FORMAT_NV12, handles, pitches,
                             offsets, &f->fb, 0);
}

static void free_frame(int fd, struct frame *f)
{
        struct drm_mode_destroy_dumb destroy = { .handle = f->handle };

        if (f->fb)
                drmModeRmFB(fd, f->fb);
        if (f->map)
                munmap(f->map, f->size);
        if (f->handle)
                drmIoctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &destroy);
}


int main(int argc, char **argv)
{
        struct plane primary = {0}, video = {0};
        struct frame frames[4] = {0};
        struct h726_hdr_color_state colors={0};
        drmModeRes *res = NULL;
        drmModePlaneRes *planes = NULL;
        uint32_t crtc = 0, crtc_index = 0;
        int fd, ret = 1;
        unsigned int i;
        bool run = argc == 2 && !strcmp(argv[1], "--run");
        bool changed = false;
        const int sequence[] = { 0, 3, 1, 2, 0 };
        const char *const labels[] = { "PQ gray 0/.1/1/10/100/203/400/1000 nits", "BT.2020 PQ colours", "1000-nit PQ gray", "PQ black", "PQ gray bars" };
        const int seconds[] = { 5, 5, 2, 2, 5 };

        setbuf(stdout, NULL);
        if (argc != 2 || (!run && strcmp(argv[1], "--list"))) {
                fprintf(stderr, "usage: %s --list|--run\n", argv[0]);
                return 2;
        }
        if (run && !h726_hdr_reference_enabled()) {
                fprintf(stderr,"Requires the explicitly enabled captured HDR reference kernel; no changes made\n");
                return 1;
        }
        fd = open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
        if (fd < 0) { perror("open card0"); return 1; }
        if (drmSetClientCap(fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1) ||
            drmSetClientCap(fd, DRM_CLIENT_CAP_ATOMIC, 1)) {
                perror("atomic capabilities"); goto out;
        }
        res = drmModeGetResources(fd);
        planes = drmModeGetPlaneResources(fd);
        if (!res || !planes)
                goto out;
        for (i = 0; i < (unsigned int)res->count_crtcs; i++) {
                drmModeCrtc *c = drmModeGetCrtc(fd, res->crtcs[i]);
                if (c && c->mode_valid && c->width == W && c->height == H) {
                        crtc = c->crtc_id;
                        crtc_index = i;
                }
                drmModeFreeCrtc(c);
                if (crtc)
                        break;
        }
        if (!crtc) { fprintf(stderr, "No active 1920x1080 CRTC\n"); goto out; }
        printf("CRTC %u, 1920x1080\n", crtc);
        for (i = 0; i < planes->count_planes; i++) {
                drmModePlane *p = drmModeGetPlane(fd, planes->planes[i]);
                struct plane saved = {0};
                uint64_t type;
                unsigned int j;
                bool nv12 = false;

                if (!p)
                        continue;
                if (!(p->possible_crtcs & (1U << crtc_index)) ||
                    read_plane(fd, p->plane_id, &saved, &type)) {
                        drmModeFreePlane(p); continue;
                }
                for (j = 0; j < p->count_formats; j++)
                        if (p->formats[j] == DRM_FORMAT_NV12)
                                nv12 = true;
                printf("plane %u, type %llu, fb %llu, NV12 %s\n", p->plane_id,
                       (unsigned long long)type, (unsigned long long)saved.saved[0],
                       nv12 ? "yes" : "no");
                if (type == DRM_PLANE_TYPE_PRIMARY)
                        primary = saved;
                if (type == DRM_PLANE_TYPE_OVERLAY && nv12)
                        video = saved;
                drmModeFreePlane(p);
        }
        if (!run) { ret = 0; goto out; }
        if (!primary.id || !video.id || !primary.saved[0] || video.saved[0]) {
                fprintf(stderr, "Need active UI and inactive NV12 planes; use SVP=1 kernel\n");
                goto out;
        }
        if (drmSetMaster(fd)) {
                perror("DRM master (stop the compositor first)"); goto out;
        }
        signal(SIGINT, on_signal);
        signal(SIGTERM, on_signal);
        signal(SIGHUP, on_signal);
        if (h726_hdr_read_colors(fd,video.id,&colors) ||
            h726_hdr_set_colors(fd,video.id,&colors,false,DRM_MODE_ATOMIC_TEST_ONLY) ||
            h726_hdr_set_colors(fd,video.id,&colors,false,0)) {
                fprintf(stderr,"BT.2020 limited property setup failed\n");goto out;
        }
        colors.changed=true;
        for (i = 0; i < 4; i++)
                if (make_frame(fd, &frames[i], i)) { perror("NV12 frame"); goto out; }
        if (commit(fd, &primary, &video, crtc, frames[0].fb, false,
                   DRM_MODE_ATOMIC_TEST_ONLY, 0)) {
                fprintf(stderr, "Valid NV12 TEST_ONLY was rejected\n"); goto out;
        }
        for (i = 1; i <= 2; i++) {
                int error = commit(fd, &primary, &video, crtc, frames[0].fb,
                                   false, DRM_MODE_ATOMIC_TEST_ONLY, i);
                int expected = i == 1 ? -ERANGE : -EINVAL;
                if (error != expected) {
                        fprintf(stderr, "Invalid test %u: expected %d, got %d\n", i, expected, error);
                        goto out;
                }
        }
        puts("TEST_ONLY: fixed HDR reference NV12 accepted; scaling and blending rejected");
        for (i = 0; i < 5 && !interrupted; i++) {
                int ticks;
                int error = commit(fd, &primary, &video, crtc,
                                   frames[sequence[i]].fb, false, 0, 0);
                if (error) {
                        fprintf(stderr, "NV12 commit failed: %s\n", strerror(-error));
                        goto out;
                }
                changed = true;
                printf("%s (%d s)\n", labels[i], seconds[i]);
                for (ticks = 0; ticks < seconds[i] * 10 && !interrupted; ticks++)
                        usleep(100000);
        }
        ret = 0;
out:
        if (changed) {
                int error = commit(fd, &primary, &video, crtc, 0, true, 0, 0);
                if (error) {
                        fprintf(stderr, "RESTORE FAILED: %s\n", strerror(-error));
                        ret = 1;
                } else {
                        puts("Original UI plane restored");
                }
        }
        if (colors.changed && h726_hdr_set_colors(fd,video.id,&colors,true,0)) {
                fprintf(stderr,"Colour-property restore failed\n");ret=1;
        }
        for (i = 0; i < 4; i++)
                free_frame(fd, &frames[i]);
        if (planes)
                drmModeFreePlaneResources(planes);
        if (res)
                drmModeFreeResources(res);
        close(fd);
        return ret;
}
