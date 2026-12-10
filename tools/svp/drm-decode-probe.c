// SPDX-License-Identifier: GPL-2.0-only
/* Inspect one hardware-decoded frame and test PRIME import, no scanout. */
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_drm.h>
#include <libavutil/pixdesc.h>

static enum AVPixelFormat hardware_format(AVCodecContext *ctx,
                                          const enum AVPixelFormat *formats)
{
        (void)ctx;
        for (; *formats != AV_PIX_FMT_NONE; formats++)
                if (*formats == AV_PIX_FMT_DRM_PRIME)
                        return *formats;
        return AV_PIX_FMT_NONE;
}

int main(int argc, char **argv)
{
        AVFormatContext *input = NULL;
        AVCodecContext *decoder = NULL;
        AVBufferRef *device = NULL;
        AVPacket *packet = av_packet_alloc();
        AVFrame *frame = av_frame_alloc();
        int stream, error, fd = -1, result = 1, i;
        uint32_t handles[4] = {0};
        const AVCodec *codec;
        enum AVHWDeviceType type = av_hwdevice_find_type_by_name("v4l2request");

        if (argc != 2) { fprintf(stderr, "usage: %s local-video\n", argv[0]); return 2; }
        setbuf(stdout,NULL);
        if (!packet || !frame) { error=AVERROR(ENOMEM); goto out; }
        error = avformat_open_input(&input, argv[1], NULL, NULL);
        if (error < 0 || (error = avformat_find_stream_info(input, NULL)) < 0)
                goto out;
        stream = av_find_best_stream(input, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
        if (stream < 0) { error = stream; goto out; }
        decoder = avcodec_alloc_context3(codec);
        if (!decoder) { error = AVERROR(ENOMEM); goto out; }
        error = avcodec_parameters_to_context(decoder, input->streams[stream]->codecpar);
        if (error < 0) goto out;
        error = av_hwdevice_ctx_create(&device, type, NULL, NULL, 0);
        if (error < 0) goto out;
        decoder->hw_device_ctx = av_buffer_ref(device);
        decoder->get_format = hardware_format;
        decoder->thread_count = 1;
        error = avcodec_open2(decoder, codec, NULL);
        if (error < 0) goto out;
        while ((error = av_read_frame(input, packet)) >= 0) {
                if (packet->stream_index == stream) {
                        error = avcodec_send_packet(decoder, packet);
                        av_packet_unref(packet);
                        if (error < 0) goto out;
                        error = avcodec_receive_frame(decoder, frame);
                        if (error == AVERROR(EAGAIN)) continue;
                        if (error < 0) goto out;
                        break;
                }
                av_packet_unref(packet);
        }
        if (error < 0) goto out;
        printf("codec=%s frame=%dx%d pix_fmt=%s\n", codec->name, frame->width,
               frame->height, av_get_pix_fmt_name(frame->format));
        if (frame->format != AV_PIX_FMT_DRM_PRIME) { error = AVERROR(EINVAL); goto out; }
        AVDRMFrameDescriptor *d = (AVDRMFrameDescriptor *)frame->data[0];
        printf("objects=%d layers=%d\n", d->nb_objects, d->nb_layers);
        if (d->nb_objects < 1 || d->nb_objects > 4 || d->nb_layers < 1 || d->nb_layers > 4)
                { error=AVERROR_INVALIDDATA; goto out; }
        for (i = 0; i < d->nb_layers; i++) {
                AVDRMLayerDescriptor *layer = &d->layers[i];
                printf("layer %d: fourcc=%c%c%c%c planes=%d\n", i,
                       layer->format & 255, (layer->format >> 8) & 255,
                       (layer->format >> 16) & 255, (layer->format >> 24) & 255,
                       layer->nb_planes);
                for (int j = 0; j < layer->nb_planes; j++)
                        printf("  plane %d: object=%d offset=%td pitch=%td\n", j,
                               layer->planes[j].object_index, layer->planes[j].offset,
                               layer->planes[j].pitch);
        }
        fd = open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
        if (fd < 0) { error = AVERROR(errno); goto out; }
        for (i = 0; i < d->nb_objects; i++) {
                printf("object %d: fd=%d bytes=%zu modifier=%016" PRIx64 "\n",
                       i, d->objects[i].fd, d->objects[i].size, d->objects[i].format_modifier);
                if (drmPrimeFDToHandle(fd, d->objects[i].fd, &handles[i])) {
                        fprintf(stderr, "PRIME import: %s\n", strerror(errno));
                        error = AVERROR(errno); goto out;
                }
                printf("  PRIME import accepted: GEM handle=%u\n", handles[i]);
        }
        result = 0;
out:
        if (result) { char text[256]; av_strerror(error, text, sizeof(text)); fprintf(stderr, "%s\n", text); }
        for (i = 0; i < 4; i++) {
                if (handles[i]) { struct drm_gem_close c = {.handle = handles[i]}; drmIoctl(fd, DRM_IOCTL_GEM_CLOSE, &c); }
        }
        if (fd >= 0) close(fd);
        av_frame_free(&frame);
        av_packet_free(&packet);
        avcodec_free_context(&decoder);
        av_buffer_unref(&device);
        avformat_close_input(&input);
        return result;
}
