// SPDX-License-Identifier: GPL-2.0-only
/* Bounded Cedrus -> NV12 -> KMS test. --prepare never changes scanout.
 * --direct imports decoder DMA-BUFs; --copy explicitly stages NV12 via CPU.
 */
#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <inttypes.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_drm.h>
#include <libavutil/pixdesc.h>
#include <libavutil/md5.h>
#include <libavutil/mem.h>
#include "svp-kms.h"
#include <libavutil/mastering_display_metadata.h>
#include "../hdr/hdr-reference.h"
#include "../hdr/p010-stage.h"
#include "../hdr/kms-colors.h"

struct scanout {
        uint32_t handle, fb;
        uint64_t size;
        unsigned char *map;
        AVFrame *owner;
};
struct player {
        int fd;
        uint32_t crtc;
        struct plane primary, video;
        struct scanout staging[3], previous;
        bool play, copy, changed, hdr_reference;
        struct h726_hdr_color_state colors;
        unsigned int frames;
        unsigned int max_frames;
        double start, pts_start;
        AVRational timebase, rate;
        uint64_t checksum;
};
static volatile sig_atomic_t stop;

static void on_signal(int signo)
{
        (void)signo;
        stop = 1;
}

static double seconds(clockid_t clock)
{
        struct timespec ts;
        clock_gettime(clock, &ts);
        return ts.tv_sec + ts.tv_nsec / 1e9;
}

static enum AVPixelFormat hardware_format(AVCodecContext *ctx,
                                          const enum AVPixelFormat *formats)
{
        (void)ctx;
        for (; *formats != AV_PIX_FMT_NONE; formats++)
                if (*formats == AV_PIX_FMT_DRM_PRIME)
                        return *formats;
        return AV_PIX_FMT_NONE;
}

static void release_scanout(struct player *p, struct scanout *s)
{
        if (s->fb)
                drmModeRmFB(p->fd, s->fb);
        if (s->map)
                munmap(s->map, s->size);
        if (s->handle) {
                if (s->owner) {
                        struct drm_gem_close c = { .handle = s->handle };
                        drmIoctl(p->fd, DRM_IOCTL_GEM_CLOSE, &c);
                } else {
                        struct drm_mode_destroy_dumb d = { .handle = s->handle };
                        drmIoctl(p->fd, DRM_IOCTL_MODE_DESTROY_DUMB, &d);
                }
        }
        av_frame_free(&s->owner);
        memset(s, 0, sizeof(*s));
}

static int create_staging(struct player *p, struct scanout *s)
{
        struct drm_mode_create_dumb create = { .width = W, .height = HP * 3 / 2,
                                               .bpp = 8 };
        struct drm_mode_map_dumb map;
        uint32_t handles[4] = {0}, pitches[4] = {W,W}, offsets[4] = {0,W*HP};

        if (drmIoctl(p->fd, DRM_IOCTL_MODE_CREATE_DUMB, &create))
                return AVERROR(errno);
        s->handle = create.handle;
        s->size = create.size;
        if (create.pitch != W || s->size < W * HP * 3 / 2)
                return AVERROR(EINVAL);
        map = (struct drm_mode_map_dumb){ .handle = s->handle };
        if (drmIoctl(p->fd, DRM_IOCTL_MODE_MAP_DUMB, &map))
                return AVERROR(errno);
        s->map = mmap(NULL, s->size, PROT_READ | PROT_WRITE, MAP_SHARED, p->fd, map.offset);
        if (s->map == MAP_FAILED) {
                s->map = NULL;
                return AVERROR(errno);
        }
        memset(s->map, 16, W * HP);
        memset(s->map + W * HP, 128, W * HP / 2);
        handles[0] = handles[1] = s->handle;
        if (drmModeAddFB2(p->fd, W, H, DRM_FORMAT_NV12, handles, pitches, offsets, &s->fb, 0))
                return AVERROR(errno);
        return 0;
}

static int import_frame(struct player *p, const AVFrame *frame, struct scanout *s)
{
        const AVDRMFrameDescriptor *d = (const AVDRMFrameDescriptor *)frame->data[0];
        const AVDRMLayerDescriptor *l;
        uint32_t handles[4] = {0}, pitches[4] = {0}, offsets[4] = {0};
        unsigned int i;

        if (!d || d->nb_objects != 1 || d->nb_layers != 1 ||
            d->objects[0].format_modifier != DRM_FORMAT_MOD_LINEAR)
                return AVERROR(ENOTSUP);
        l = &d->layers[0];
        if (l->format != DRM_FORMAT_NV12 || l->nb_planes != 2)
                return AVERROR(ENOTSUP);
        for (i = 0; i < 2; i++) {
                uint64_t need = (uint64_t)W * (HP >> i);
                if (l->planes[i].object_index || l->planes[i].offset < 0 ||
                    l->planes[i].pitch != W ||
                    (uint64_t)l->planes[i].offset > UINT32_MAX ||
                    (uint64_t)l->planes[i].offset + need > d->objects[0].size)
                        return AVERROR(EINVAL);
                pitches[i] = W;
                offsets[i] = l->planes[i].offset;
        }
        /* Keep the decoded frame alive until the next blocking flip or UI
         * restore completes, so Cedrus cannot overwrite active scanout. */
        s->owner = av_frame_clone(frame);
        if (!s->owner)
                return AVERROR(ENOMEM);
        if (drmPrimeFDToHandle(p->fd, d->objects[0].fd, &s->handle))
                return AVERROR(errno);
        handles[0] = handles[1] = s->handle;
        if (drmModeAddFB2(p->fd, W, H, DRM_FORMAT_NV12, handles, pitches, offsets, &s->fb, 0))
                return AVERROR(errno);
        return 0;
}

static int copy_frame(struct player *p, const AVFrame *frame, struct scanout *s)
{
        AVFrame *mapped = av_frame_alloc();
        int error;

        if (!mapped)
                return AVERROR(ENOMEM);
        const AVDRMFrameDescriptor *desc=(const AVDRMFrameDescriptor *)frame->data[0];
        if (!desc || desc->nb_layers<1 || desc->nb_objects<1) {
                error=AVERROR(EINVAL);goto out;
        }
        bool p010=p->hdr_reference && desc->nb_layers==1 && desc->layers[0].format==DRM_FORMAT_P010;
        if (desc->nb_layers!=1 || desc->nb_objects!=1 || desc->layers[0].nb_planes!=2 ||
            desc->objects[0].format_modifier!=DRM_FORMAT_MOD_LINEAR ||
            (desc->layers[0].format!=DRM_FORMAT_NV12 && !p010)) {
                error=AVERROR(ENOTSUP);goto out;
        }
        for (unsigned int i=0;i<2;i++) {
                const AVDRMPlaneDescriptor *plane=&desc->layers[0].planes[i];
                if (plane->object_index || plane->offset<0 || plane->pitch<0 ||
                    !h726_linear_plane_fits(desc->objects[0].size,plane->offset,plane->pitch,
                                           W*(p010?2:1),H>>i)) {
                        error=AVERROR(EINVAL);goto out;
                }
        }
        mapped->format = p010 ? AV_PIX_FMT_P010LE : AV_PIX_FMT_NV12;
        error = av_hwframe_map(mapped, frame, AV_HWFRAME_MAP_READ);
        if (error < 0)
                goto out;
        if (mapped->format!=(p010 ? AV_PIX_FMT_P010LE : AV_PIX_FMT_NV12) ||
            !mapped->data[0] || !mapped->data[1] ||
            mapped->linesize[0] < W*(p010?2:1) || mapped->linesize[1] < W*(p010?2:1)) {
                error = AVERROR(EINVAL);
                goto out;
        }
        for (unsigned int i = 0; i < 2; i++) {
                unsigned char *dst = s->map + (i ? W * HP : 0);
                if (p->hdr_reference)
                        memset(dst+(H>>i)*W,i?128:16,(HP-H)*W/(1U<<i));
                for (unsigned int y = 0; y < (unsigned int)(H >> i); y++) {
                        const unsigned char *src=mapped->data[i]+y*mapped->linesize[i];
                        if (p010) {
                                error=h726_p010_row_to_nv12(dst+y*W,W,src,mapped->linesize[i],W);
                                if (error) goto out;
                        } else memcpy(dst+y*W,src,W);
                }
        }
        if (p010 && !p->frames)
                puts("HDR staging: P010LE reduced to 8-bit PQ NV12; hardware profile performs tone mapping");
        /* A small deterministic sample detects a static/empty stream
         * without doing an expensive full-frame checksum every frame. */
        for (unsigned int y = 0; y < H; y += 37)
                for (unsigned int x = 0; x < W; x += 31)
                        p->checksum = (p->checksum * 33) ^ s->map[y * W + x];
out:
        av_frame_free(&mapped);
        return error;
}

static int hdr_reference_frame(const AVFrame *frame)
{
        AVFrameSideData *master=av_frame_get_side_data(frame,AV_FRAME_DATA_MASTERING_DISPLAY_METADATA);
        AVFrameSideData *cll=av_frame_get_side_data(frame,AV_FRAME_DATA_CONTENT_LIGHT_LEVEL);
        struct h726_hdr_reference_metadata m={
                .pq=frame->color_trc==AVCOL_TRC_SMPTE2084,
                .bt2020=frame->color_primaries==AVCOL_PRI_BT2020,
                .bt2020_ncl=frame->colorspace==AVCOL_SPC_BT2020_NCL,
                .limited=frame->color_range==AVCOL_RANGE_MPEG,
                .dynamic_metadata=av_frame_get_side_data(frame,AV_FRAME_DATA_DYNAMIC_HDR_PLUS)!=NULL ||
                                  av_frame_get_side_data(frame,AV_FRAME_DATA_DOVI_METADATA)!=NULL,
        };
        if (master && master->size>=sizeof(AVMasteringDisplayMetadata)) {
                const AVMasteringDisplayMetadata *v=(const AVMasteringDisplayMetadata *)master->data;
                if (v->has_luminance && v->max_luminance.num>=0 && v->max_luminance.den>0 &&
                    v->min_luminance.num>=0 && v->min_luminance.den>0) {
                        m.mastering_present=1;m.max_num=v->max_luminance.num;m.max_den=v->max_luminance.den;
                        m.min_num=v->min_luminance.num;m.min_den=v->min_luminance.den;
                }
        }
        if (cll && cll->size>=sizeof(AVContentLightMetadata)) {
                const AVContentLightMetadata *v=(const AVContentLightMetadata *)cll->data;
                m.cll_present=1;m.max_cll=v->MaxCLL;m.max_fall=v->MaxFALL;
        }
        return h726_hdr_reference_supported(&m);
}

static int display_frame(struct player *p, const AVFrame *frame)
{
        struct scanout imported = {0};
        struct scanout *next = p->copy ? &p->staging[p->frames % 3] : &imported;
        double pts, target;
        int error;

        if (frame->format != AV_PIX_FMT_DRM_PRIME || frame->width != W || frame->height != H)
                return AVERROR(ENOTSUP);
        if (p->hdr_reference && !hdr_reference_frame(frame)) {
                fprintf(stderr,"Fixed HDR reference requires PQ/BT.2020 NCL limited, mastering 1000/.0001 nits, MaxCLL 1000/FALL 400 and no dynamic metadata\n");
                return AVERROR(ENOTSUP);
        }
        if (p->play && !p->hdr_reference && (frame->color_range != AVCOL_RANGE_MPEG ||
            frame->colorspace != AVCOL_SPC_BT709 ||
            frame->color_primaries != AVCOL_PRI_BT709 ||
            frame->color_trc != AVCOL_TRC_BT709)) {
                fprintf(stderr,"Playback requires explicit BT.709 limited SDR metadata\n");
                return AVERROR(ENOTSUP);
        }
        error = p->copy ? copy_frame(p, frame, next) : import_frame(p, frame, next);
        if (error < 0)
                goto out;
        if (p->frames == 0 && p->copy) {
                struct AVMD5 *md5 = av_md5_alloc();
                unsigned char digest[16];
                if (!md5) { error = AVERROR(ENOMEM); goto out; }
                av_md5_init(md5);
                for (unsigned int i = 0; i < 2; i++) {
                        unsigned char *src = next->map + (i ? W * HP : 0);
                        for (unsigned int row = 0; row < (unsigned int)(H >> i); row++)
                                av_md5_update(md5, src + row * W, W);
                }
                av_md5_final(md5, digest);
                av_free(md5);
                printf("first staged visible NV12 md5=");
                for (unsigned int i = 0; i < 16; i++) printf("%02x", digest[i]);
                puts("");
        }
        if (p->frames == 0) {
                const AVDRMFrameDescriptor *d = (const AVDRMFrameDescriptor *)frame->data[0];
                uint32_t fourcc=d->layers[0].format;
                printf("DRM format=%c%c%c%c modifier=0x%016" PRIx64 " trc=%d primaries=%d colorspace=%d range=%d\n",
                       fourcc&255,(fourcc>>8)&255,(fourcc>>16)&255,(fourcc>>24)&255,
                       d->objects[0].format_modifier,frame->color_trc,frame->color_primaries,
                       frame->colorspace,frame->color_range);
                printf("hardware frame: %dx%d DRM PRIME, object bytes=%zu, pitch=%td, UV offset=%td\n",
                       W, H, d->objects[0].size, d->layers[0].planes[0].pitch,
                       d->layers[0].planes[1].offset);
                if (p->play) {
                        if (p->hdr_reference &&
                            (h726_hdr_read_colors(p->fd,p->video.id,&p->colors) ||
                             h726_hdr_set_colors(p->fd,p->video.id,&p->colors,false,DRM_MODE_ATOMIC_TEST_ONLY) ||
                             h726_hdr_set_colors(p->fd,p->video.id,&p->colors,false,0))) {
                                error=AVERROR(ENOTSUP);goto out;
                        }
                        if (p->hdr_reference) p->colors.changed=true;
                        error = commit(p->fd, &p->primary, &p->video, p->crtc,
                                       next->fb, false, DRM_MODE_ATOMIC_TEST_ONLY, 0);
                        if (error < 0)
                                goto out;
                }
                p->start = seconds(CLOCK_MONOTONIC);
                p->pts_start = frame->best_effort_timestamp == AV_NOPTS_VALUE ? 0 :
                               frame->best_effort_timestamp * av_q2d(p->timebase);
        }
        if (p->play) {
                pts = frame->best_effort_timestamp == AV_NOPTS_VALUE ?
                      p->pts_start + p->frames / av_q2d(p->rate) :
                      frame->best_effort_timestamp * av_q2d(p->timebase);
                target = p->start + pts - p->pts_start;
                while (!stop && seconds(CLOCK_MONOTONIC) + 0.001 < target)
                        usleep(1000);
                if (stop)
                        goto out;
                error = commit(p->fd, &p->primary, &p->video, p->crtc,
                               next->fb, false, 0, 0);
                if (error < 0)
                        goto out;
                p->changed = true;
        }
        if (!p->copy) {
                release_scanout(p, &p->previous);
                p->previous = imported;
                memset(&imported, 0, sizeof(imported));
        }
        p->frames++;
        if (p->frames % 25 == 0)
                printf("frames=%u elapsed=%.3f s\n", p->frames, seconds(CLOCK_MONOTONIC) - p->start);
out:
        release_scanout(p, &imported);
        return error;
}

static int open_kms(struct player *p)
{
        drmModeRes *res = NULL;
        drmModePlaneRes *planes = NULL;
        unsigned int index = 0;
        int error = AVERROR(ENODEV);

        p->fd = open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
        if (p->fd < 0)
                return AVERROR(errno);
        if (drmSetClientCap(p->fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1) ||
            drmSetClientCap(p->fd, DRM_CLIENT_CAP_ATOMIC, 1))
                return AVERROR(errno);
        if (!p->play)
                return 0; /* Off-screen preparation does not need an active CRTC. */
        res = drmModeGetResources(p->fd);
        planes = drmModeGetPlaneResources(p->fd);
        if (!res || !planes)
                goto out;
        for (int i = 0; i < res->count_crtcs; i++) {
                drmModeCrtc *c = drmModeGetCrtc(p->fd, res->crtcs[i]);
                if (c && c->mode_valid && c->width == W && c->height == H) {
                        p->crtc = c->crtc_id;
                        index = i;
                }
                drmModeFreeCrtc(c);
                if (p->crtc)
                        break;
        }
        if (!p->crtc)
                goto out;
        for (unsigned int i = 0; i < planes->count_planes; i++) {
                drmModePlane *plane = drmModeGetPlane(p->fd, planes->planes[i]);
                struct plane saved = {0};
                uint64_t type;
                if (!plane)
                        continue;
                if ((plane->possible_crtcs & (1U << index)) &&
                    !read_plane(p->fd, plane->plane_id, &saved, &type)) {
                        if (type == DRM_PLANE_TYPE_PRIMARY)
                                p->primary = saved;
                        for (unsigned int j = 0; j < plane->count_formats; j++)
                                if (type == DRM_PLANE_TYPE_OVERLAY && plane->formats[j] == DRM_FORMAT_NV12)
                                        p->video = saved;
                }
                drmModeFreePlane(plane);
        }
        if (!p->primary.id || !p->video.id || !p->primary.saved[0] || p->video.saved[0])
                goto out;
        error = p->play && drmSetMaster(p->fd) ? AVERROR(errno) : 0;
out:
        drmModeFreePlaneResources(planes);
        drmModeFreeResources(res);
        return error;
}

/* Prepared buffered HDMI fallback. The native low-latency target is the
 * receiver -> SVP path; this consumer additionally needs a capture driver.
 */
static int capture_qbuf(int fd, unsigned int index, int *dma_fds, struct player *p)
{
        struct v4l2_buffer b = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
                                .memory = V4L2_MEMORY_DMABUF, .index = index,
                                .m.fd = dma_fds[index], .length = p->staging[index].size };
        return ioctl(fd, VIDIOC_QBUF, &b) ? AVERROR(errno) : 0;
}

static int capture_consumer(const char *path, bool play)
{
        struct player p = { .fd = -1, .play = play };
        struct v4l2_capability cap = {0};
        struct v4l2_format fmt = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE };
        struct v4l2_dv_timings timing = {0}, configured = {0};
        struct v4l2_event_subscription subscription = { .type = V4L2_EVENT_SOURCE_CHANGE };
        struct v4l2_requestbuffers req = { .count = 3,
                .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .memory = V4L2_MEMORY_DMABUF };
        enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        int dma_fds[3] = {-1,-1,-1}, shown = -1, fd, error = 0, result = 1;
        uint32_t caps;
        unsigned int presented = 0, dropped = 0;
        bool streaming = false;
        double deadline = 0;

        fd = open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) { perror("capture open"); return 1; }
        if (ioctl(fd, VIDIOC_QUERYCAP, &cap)) { error = AVERROR(errno); goto out; }
        caps = cap.capabilities & V4L2_CAP_DEVICE_CAPS ? cap.device_caps : cap.capabilities;
        printf("V4L2 driver=%.*s card=%.*s capabilities=%08x\n",32,cap.driver,32,cap.card,caps);
        if (caps & (V4L2_CAP_VIDEO_M2M | V4L2_CAP_VIDEO_M2M_MPLANE)) {
                fprintf(stderr,"Refusing a decoder/M2M node: this is not HDMI capture\n");
                error = AVERROR(ENOTSUP); goto out;
        }
        if (!(caps & V4L2_CAP_VIDEO_CAPTURE) || !(caps & V4L2_CAP_STREAMING)) {
                error = AVERROR(ENOTSUP); goto out;
        }
        if (ioctl(fd, VIDIOC_G_FMT, &fmt)) { error = AVERROR(errno); goto out; }
        printf("capture format=%c%c%c%c %ux%u pitch=%u bytes=%u\n",
               fmt.fmt.pix.pixelformat&255,(fmt.fmt.pix.pixelformat>>8)&255,
               (fmt.fmt.pix.pixelformat>>16)&255,(fmt.fmt.pix.pixelformat>>24)&255,
               fmt.fmt.pix.width,fmt.fmt.pix.height,fmt.fmt.pix.bytesperline,fmt.fmt.pix.sizeimage);
        if (!play) { puts("Probe only; queue/stream/scanout unchanged"); result = 0; goto out; }
        if (ioctl(fd,VIDIOC_SUBSCRIBE_EVENT,&subscription)) { error=AVERROR(errno); goto out; }
        if (ioctl(fd,VIDIOC_G_DV_TIMINGS,&configured)) { error=AVERROR(errno); goto out; }
        if (ioctl(fd, VIDIOC_QUERY_DV_TIMINGS, &timing)) { error = AVERROR(errno); goto out; }
        if (configured.type != timing.type || configured.bt.width != timing.bt.width ||
            configured.bt.height != timing.bt.height || configured.bt.pixelclock != timing.bt.pixelclock ||
            configured.bt.interlaced != timing.bt.interlaced ||
            timing.type != V4L2_DV_BT_656_1120 || timing.bt.interlaced ||
            timing.bt.width != W || timing.bt.height != H ||
            fmt.fmt.pix.pixelformat != V4L2_PIX_FMT_NV12 ||
            fmt.fmt.pix.width != W || fmt.fmt.pix.height != HP ||
            fmt.fmt.pix.bytesperline != W || fmt.fmt.pix.field != V4L2_FIELD_NONE ||
            fmt.fmt.pix.sizeimage < W*HP*3/2 ||
            fmt.fmt.pix.colorspace != V4L2_COLORSPACE_REC709 ||
            fmt.fmt.pix.quantization != V4L2_QUANTIZATION_LIM_RANGE ||
            (fmt.fmt.pix.ycbcr_enc != V4L2_YCBCR_ENC_DEFAULT &&
             fmt.fmt.pix.ycbcr_enc != V4L2_YCBCR_ENC_709) ||
            (fmt.fmt.pix.xfer_func != V4L2_XFER_FUNC_DEFAULT &&
             fmt.fmt.pix.xfer_func != V4L2_XFER_FUNC_709)) {
                fprintf(stderr,"Requires verified 1080p progressive, padded-1088 NV12, BT.709 limited capture\n");
                error = AVERROR(ENOTSUP); goto out;
        }
        error = open_kms(&p);
        if (error < 0) goto out;
        for (unsigned int i=0;i<3;i++) {
                error = create_staging(&p,&p.staging[i]);
                if (error < 0) goto out;
                if (fmt.fmt.pix.sizeimage > p.staging[i].size) { error = AVERROR(EOVERFLOW); goto out; }
                if (drmPrimeHandleToFD(p.fd,p.staging[i].handle,DRM_CLOEXEC|DRM_RDWR,&dma_fds[i]))
                        { error = AVERROR(errno); goto out; }
        }
        /* A buffer being scanned out is not returned to the capture queue.
         * Producer DMA can therefore never overwrite our held display slot.
         */
        if (ioctl(fd,VIDIOC_REQBUFS,&req)) { error = AVERROR(errno); goto out; }
        if (req.count != 3) { error = AVERROR(ENOTSUP); goto out; }
        for (unsigned int i=0;i<3;i++)
                if ((error = capture_qbuf(fd,i,dma_fds,&p)) < 0) goto out;
        if (ioctl(fd,VIDIOC_STREAMON,&type)) { error = AVERROR(errno); goto out; }
        streaming = true;
        deadline = seconds(CLOCK_MONOTONIC) + 30;
        while (!stop && presented < 120 && seconds(CLOCK_MONOTONIC) < deadline) {
                struct pollfd pollfd = { .fd = fd, .events = POLLIN|POLLPRI };
                int latest = -1, ready = poll(&pollfd,1,2000);
                if (ready < 0 && errno == EINTR) continue;
                if (ready <= 0) { error = ready ? AVERROR(errno) : AVERROR(ETIMEDOUT); goto out; }
                if (pollfd.revents & (POLLERR|POLLHUP|POLLNVAL)) { error = AVERROR(EPIPE); goto out; }
                if (pollfd.revents & POLLPRI) {
                        struct v4l2_event event = {0};
                        if (ioctl(fd,VIDIOC_DQEVENT,&event)) { error=AVERROR(errno); goto out; }
                        if (event.type == V4L2_EVENT_SOURCE_CHANGE) {
                                fprintf(stderr,"Capture source changed; stopping before reconfiguration\n");
                                error=AVERROR(EPIPE); goto out;
                        }
                }
                /* Drain at most this pool's size, retaining the newest
                 * completion and returning stale completions immediately.
                 */
                for (unsigned int drain=0;drain<3;drain++) {
                        struct v4l2_buffer b = { .type = type, .memory = V4L2_MEMORY_DMABUF };
                        if (ioctl(fd,VIDIOC_DQBUF,&b)) {
                                if (errno == EAGAIN) break;
                                error = AVERROR(errno); goto out;
                        }
                        if (b.index >= 3 || (int)b.index == shown) { error = AVERROR(EIO); goto out; }
                        if (b.flags & V4L2_BUF_FLAG_ERROR) {
                                if ((error=capture_qbuf(fd,b.index,dma_fds,&p)) < 0) goto out;
                                dropped++; continue;
                        }
                        if (latest >= 0) {
                                if ((error=capture_qbuf(fd,latest,dma_fds,&p)) < 0) goto out;
                                dropped++;
                        }
                        latest = b.index;
                }
                if (latest < 0) continue;
                if (!presented) {
                        error=commit(p.fd,&p.primary,&p.video,p.crtc,p.staging[latest].fb,
                                     false,DRM_MODE_ATOMIC_TEST_ONLY,0);
                        if (error < 0) goto out;
                }
                error=commit(p.fd,&p.primary,&p.video,p.crtc,p.staging[latest].fb,false,0,0);
                if (error < 0) goto out;
                p.changed=true;
                if (shown>=0 && (error=capture_qbuf(fd,shown,dma_fds,&p)) < 0) goto out;
                shown=latest;
                presented++;
        }
        if (!stop && presented < 120) { error=AVERROR(ETIMEDOUT); goto out; }
        result=0;
out:
        if (streaming) ioctl(fd,VIDIOC_STREAMOFF,&type);
        if (p.changed) {
                int restore=commit(p.fd,&p.primary,&p.video,p.crtc,0,true,0,0);
                if (restore) { fprintf(stderr,"UI restore failed: %d\n",restore); result=1; }
                else puts("Original UI plane restored");
        }
        close(fd);
        for (unsigned int i=0;i<3;i++) {
                if (dma_fds[i]>=0) close(dma_fds[i]);
                release_scanout(&p,&p.staging[i]);
        }
        if (p.fd>=0) close(p.fd);
        if (result) { char message[256]; av_strerror(error,message,sizeof(message)); fprintf(stderr,"Capture unavailable: %s\n",message); }
        printf("capture presented=%u stale/error drops=%u result=%d\n",presented,dropped,result);
        return result;
}

int main(int argc, char **argv)
{
        struct player p = { .fd = -1, .max_frames = 100 };
        AVFormatContext *input = NULL;
        AVCodecContext *decoder = NULL;
        AVBufferRef *device = NULL;
        AVPacket *packet = NULL;
        AVFrame *frame = NULL;
        const AVCodec *codec;
        double cpu_start = seconds(CLOCK_PROCESS_CPUTIME_ID), begin = seconds(CLOCK_MONOTONIC);
        int stream, error = AVERROR(EINVAL), result = 1;
        bool eof = false;

        setbuf(stdout, NULL);
        if (argc == 4 && !strcmp(argv[1], "--capture")) {
                if (strcmp(argv[2], "--probe") && strcmp(argv[2], "--play")) return 2;
                signal(SIGINT,on_signal); signal(SIGTERM,on_signal); signal(SIGHUP,on_signal);
                return capture_consumer(argv[3],!strcmp(argv[2],"--play"));
        }
        p.hdr_reference=argc==5 && !strcmp(argv[4],"--hdr-reference");
        if ((argc != 4 && !(argc==5 && p.hdr_reference)) || (strcmp(argv[1], "--prepare") && strcmp(argv[1], "--play")) ||
            (strcmp(argv[2], "--direct") && strcmp(argv[2], "--copy"))) {
                fprintf(stderr, "usage: %s --prepare|--play --direct|--copy local-1080p-video [--hdr-reference]\n       %s --capture --probe|--play /dev/videoN\n", argv[0], argv[0]);
                return 2;
        }
        p.play = !strcmp(argv[1], "--play");
        p.copy = !strcmp(argv[2], "--copy");
        signal(SIGINT, on_signal); signal(SIGTERM, on_signal); signal(SIGHUP, on_signal);
        printf("mode=%s path=%s max_frames=%u; hardware decode required\n",
               p.play ? "play" : "prepare (no scanout changes)", p.copy ? "CPU NV12 staging" : "direct PRIME import", p.max_frames);
        if (p.play && p.hdr_reference && !h726_hdr_reference_enabled()) {
                fprintf(stderr,"HDR playback requires the separately enabled fixed reference kernel\n");
                error=AVERROR(ENOTSUP);goto out;
        }
        error = open_kms(&p);
        if (error < 0) goto out;
        error = avformat_open_input(&input, argv[3], NULL, NULL);
        if (error < 0 || (error = avformat_find_stream_info(input, NULL)) < 0) goto out;
        stream = av_find_best_stream(input, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
        if (stream < 0) { error = stream; goto out; }
        if (input->streams[stream]->codecpar->width != W || input->streams[stream]->codecpar->height != H)
                { error = AVERROR(ENOTSUP); goto out; }
        p.timebase = input->streams[stream]->time_base;
        p.rate = av_guess_frame_rate(input, input->streams[stream], NULL);
        if (!p.rate.num || !p.rate.den) p.rate = (AVRational){25,1};
        decoder = avcodec_alloc_context3(codec);
        packet = av_packet_alloc(); frame = av_frame_alloc();
        if (!decoder || !packet || !frame) { error = AVERROR(ENOMEM); goto out; }
        error = avcodec_parameters_to_context(decoder, input->streams[stream]->codecpar);
        if (error < 0) goto out;
        error = av_hwdevice_ctx_create(&device, av_hwdevice_find_type_by_name("v4l2request"), NULL, NULL, 0);
        if (error < 0) goto out;
        decoder->hw_device_ctx = av_buffer_ref(device);
        decoder->get_format = hardware_format;
        decoder->thread_count = 1;
        error = avcodec_open2(decoder, codec, NULL);
        if (error < 0) goto out;
        if (p.copy)
                for (unsigned int i = 0; i < 3; i++)
                        if ((error = create_staging(&p, &p.staging[i])) < 0) goto out;
        while (!stop && p.frames < p.max_frames) {
                if (!eof) {
                        error = av_read_frame(input, packet);
                        if (error == AVERROR_EOF) {
                                eof = true;
                                error = avcodec_send_packet(decoder, NULL);
                        } else if (error < 0) {
                                goto out;
                        } else if (packet->stream_index != stream) {
                                av_packet_unref(packet);
                                continue;
                        } else {
                                error = avcodec_send_packet(decoder, packet);
                                av_packet_unref(packet);
                        }
                        if (error < 0) goto out;
                }
                while (!stop && p.frames < p.max_frames) {
                        error = avcodec_receive_frame(decoder, frame);
                        if (error == AVERROR(EAGAIN) || error == AVERROR_EOF) break;
                        if (error < 0) goto out;
                        error = display_frame(&p, frame);
                        av_frame_unref(frame);
                        if (error < 0) goto out;
                }
                if (eof) break;
        }
        if (!p.frames) { error = AVERROR_INVALIDDATA; goto out; }
        result = 0;
out:
        if (result) {
                char text[256]; av_strerror(error, text, sizeof(text));
                fprintf(stderr, "Failed: %s. No automatic software-decode fallback.\n", text);
        }
        if (p.changed) {
                int restore = commit(p.fd, &p.primary, &p.video, p.crtc, 0, true, 0, 0);
                if (restore) { fprintf(stderr, "UI restore failed: %d\n", restore); result = 1; }
                else puts("Original UI plane restored");
        }
        if (p.colors.changed && h726_hdr_set_colors(p.fd,p.video.id,&p.colors,true,0)) {
                fprintf(stderr,"HDR colour-property restore failed\n");result=1;
        }
        release_scanout(&p, &p.previous);
        for (unsigned int i = 0; i < 3; i++) release_scanout(&p, &p.staging[i]);
        av_frame_free(&frame); av_packet_free(&packet); avcodec_free_context(&decoder);
        av_buffer_unref(&device); avformat_close_input(&input);
        if (p.fd >= 0) close(p.fd);
        printf("frames=%u wall=%.3f s cpu=%.3f s sample_hash=%016" PRIx64 " result=%d\n",
               p.frames, seconds(CLOCK_MONOTONIC) - begin,
               seconds(CLOCK_PROCESS_CPUTIME_ID) - cpu_start, p.checksum, result);
        return result;
}
