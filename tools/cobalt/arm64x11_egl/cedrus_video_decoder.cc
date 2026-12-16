#include <cstring>

#include "starboard/linux/arm64x11_egl/cedrus_video_decoder.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_drm.h>
#include <libavutil/pixfmt.h>
}

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <mutex>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

extern char** environ;

#include "starboard/common/log.h"
#include "starboard/common/string.h"
#include "starboard/common/time.h"
#include "starboard/linux/shared/decode_target_internal.h"

namespace starboard {
namespace shared {
namespace cedrus {

namespace {

enum AVPixelFormat GetVaapiFormat(AVCodecContext* ctx,
                                   const enum AVPixelFormat* pix_fmts) {
  (void)ctx;
  for (const enum AVPixelFormat* p = pix_fmts; *p != AV_PIX_FMT_NONE; ++p) {
    if (*p == AV_PIX_FMT_VAAPI) {
      return *p;
    }
  }
  return pix_fmts[0];
}

struct DmabufUploadParams {
  AVFrame* frame;
  int width;
  int height;
  SbDecodeTarget decode_target;
  void* egl_image;
};

void UploadDmabufInGlesContext(void* context) {
  auto* p = static_cast<DmabufUploadParams*>(context);
  EGLDisplay dpy = eglGetCurrentDisplay();
  if (dpy == EGL_NO_DISPLAY) {
    SB_LOG(ERROR) << "Cedrus: eglGetCurrentDisplay() returned EGL_NO_DISPLAY";
    return;
  }

  static auto eglCreateImageKHR_fn =
      reinterpret_cast<PFNEGLCREATEIMAGEKHRPROC>(
          eglGetProcAddress("eglCreateImageKHR"));
  static auto eglDestroyImageKHR_fn =
      reinterpret_cast<PFNEGLDESTROYIMAGEKHRPROC>(
          eglGetProcAddress("eglDestroyImageKHR"));
  static auto glEGLImageTargetTexture2DOES_fn =
      reinterpret_cast<PFNGLEGLIMAGETARGETTEXTURE2DOESPROC>(
          eglGetProcAddress("glEGLImageTargetTexture2DOES"));

  if (!eglCreateImageKHR_fn || !eglDestroyImageKHR_fn ||
      !glEGLImageTargetTexture2DOES_fn) {
    SB_LOG(ERROR) << "Cedrus: missing EGL DMABUF import entry points";
    return;
  }

  EGLImageKHR old_img = reinterpret_cast<EGLImageKHR>(p->egl_image);

  if (!p->frame || p->frame->format != AV_PIX_FMT_DRM_PRIME ||
      !p->frame->data[0]) {
    return;
  }

  const auto* desc =
      reinterpret_cast<const AVDRMFrameDescriptor*>(p->frame->data[0]);
  if (desc->nb_layers < 1 || desc->nb_objects < 1) {
    return;
  }

  uint32_t drm_format = 0;
  int nplanes = 0;
  struct PlaneRef {
    int fd;
    uint32_t offset;
    uint32_t pitch;
    uint64_t modifier;
  } planes[4] = {};

  if (desc->nb_layers == 2 &&
      desc->layers[0].format == 0x20203852U &&  // DRM_FORMAT_R8
      desc->layers[1].format == 0x38385247U &&  // DRM_FORMAT_GR88
      desc->layers[0].nb_planes == 1 && desc->layers[1].nb_planes == 1) {
    drm_format = 0x3231564eU;  // DRM_FORMAT_NV12
    nplanes = 2;
    const AVDRMPlaneDescriptor& pl0 = desc->layers[0].planes[0];
    const AVDRMPlaneDescriptor& pl1 = desc->layers[1].planes[0];
    const AVDRMObjectDescriptor& obj0 = desc->objects[pl0.object_index];
    const AVDRMObjectDescriptor& obj1 = desc->objects[pl1.object_index];
    planes[0] = {obj0.fd, static_cast<uint32_t>(pl0.offset),
                 static_cast<uint32_t>(pl0.pitch), obj0.format_modifier};
    planes[1] = {obj1.fd, static_cast<uint32_t>(pl1.offset),
                 static_cast<uint32_t>(pl1.pitch), obj1.format_modifier};
  } else {
    const AVDRMLayerDescriptor& layer = desc->layers[0];
    drm_format = layer.format;
    nplanes = layer.nb_planes > 4 ? 4 : layer.nb_planes;
    for (int i = 0; i < nplanes; ++i) {
      const AVDRMPlaneDescriptor& pl = layer.planes[i];
      const AVDRMObjectDescriptor& obj = desc->objects[pl.object_index];
      planes[i] = {obj.fd, static_cast<uint32_t>(pl.offset),
                   static_cast<uint32_t>(pl.pitch), obj.format_modifier};
    }
  }

  std::vector<EGLint> attrs;
  attrs.reserve(48);
  attrs.push_back(EGL_WIDTH);
  attrs.push_back(p->width);
  attrs.push_back(EGL_HEIGHT);
  attrs.push_back(p->height);
  attrs.push_back(EGL_LINUX_DRM_FOURCC_EXT);
  attrs.push_back(static_cast<EGLint>(drm_format));

  static const EGLint kFdAttr[4] = {
      EGL_DMA_BUF_PLANE0_FD_EXT, EGL_DMA_BUF_PLANE1_FD_EXT,
      EGL_DMA_BUF_PLANE2_FD_EXT, EGL_DMA_BUF_PLANE3_FD_EXT};
  static const EGLint kOffAttr[4] = {
      EGL_DMA_BUF_PLANE0_OFFSET_EXT, EGL_DMA_BUF_PLANE1_OFFSET_EXT,
      EGL_DMA_BUF_PLANE2_OFFSET_EXT, EGL_DMA_BUF_PLANE3_OFFSET_EXT};
  static const EGLint kPitchAttr[4] = {
      EGL_DMA_BUF_PLANE0_PITCH_EXT, EGL_DMA_BUF_PLANE1_PITCH_EXT,
      EGL_DMA_BUF_PLANE2_PITCH_EXT, EGL_DMA_BUF_PLANE3_PITCH_EXT};
  static const EGLint kModLoAttr[4] = {
      EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT, EGL_DMA_BUF_PLANE1_MODIFIER_LO_EXT,
      EGL_DMA_BUF_PLANE2_MODIFIER_LO_EXT, EGL_DMA_BUF_PLANE3_MODIFIER_LO_EXT};
  static const EGLint kModHiAttr[4] = {
      EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT, EGL_DMA_BUF_PLANE1_MODIFIER_HI_EXT,
      EGL_DMA_BUF_PLANE2_MODIFIER_HI_EXT, EGL_DMA_BUF_PLANE3_MODIFIER_HI_EXT};

  for (int i = 0; i < nplanes; ++i) {
    attrs.push_back(kFdAttr[i]);
    attrs.push_back(planes[i].fd);
    attrs.push_back(kOffAttr[i]);
    attrs.push_back(static_cast<EGLint>(planes[i].offset));
    attrs.push_back(kPitchAttr[i]);
    attrs.push_back(static_cast<EGLint>(planes[i].pitch));
    if (planes[i].modifier != 0) {
      attrs.push_back(kModLoAttr[i]);
      attrs.push_back(static_cast<EGLint>(planes[i].modifier & 0xffffffffULL));
      attrs.push_back(kModHiAttr[i]);
      attrs.push_back(
          static_cast<EGLint>((planes[i].modifier >> 32) & 0xffffffffULL));
    }
  }
  attrs.push_back(EGL_NONE);

  EGLImageKHR img = eglCreateImageKHR_fn(
      dpy, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, nullptr, attrs.data());
  if (img == EGL_NO_IMAGE_KHR) {
    SB_LOG(ERROR) << "Cedrus: eglCreateImageKHR failed err=0x" << std::hex
                  << eglGetError() << std::dec << " fourcc=0x" << std::hex
                  << drm_format << std::dec;
    return;
  }

  if (!SbDecodeTargetIsValid(p->decode_target)) {
    p->decode_target = new SbDecodeTargetPrivate;
    p->decode_target->data = new SbDecodeTargetPrivate::Data;
    SbDecodeTargetInfo& info = p->decode_target->data->info;
    memset(&info, 0, sizeof(info));
    info.format = kSbDecodeTargetFormat1PlaneRGBA;
    info.is_opaque = true;
    GLuint tex = 0;
    glGenTextures(1, &tex);
    info.planes[0].texture = tex;
    info.planes[0].gl_texture_target = GL_TEXTURE_EXTERNAL_OES;
    SB_LOG(INFO) << "Cedrus: created GL_TEXTURE_EXTERNAL_OES tex=" << tex
                 << " fourcc=0x" << std::hex << drm_format << std::dec
                 << " " << p->width << "x" << p->height;
  }

  p->decode_target->data->info.width = p->width;
  p->decode_target->data->info.height = p->height;
  SbDecodeTargetInfoPlane& plane0 = p->decode_target->data->info.planes[0];
  glBindTexture(GL_TEXTURE_EXTERNAL_OES, plane0.texture);
  glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glEGLImageTargetTexture2DOES_fn(GL_TEXTURE_EXTERNAL_OES, img);
  glBindTexture(GL_TEXTURE_EXTERNAL_OES, 0);

  plane0.width = p->width;
  plane0.height = p->height;
  plane0.content_region.left = 0.0f;
  plane0.content_region.top = 0.0f;
  plane0.content_region.right = static_cast<float>(p->width);
  plane0.content_region.bottom = static_cast<float>(p->height);
  if (old_img) {
    eglDestroyImageKHR_fn(dpy, old_img);
  }
  p->egl_image = img;
}

void DestroyEglImageInGlesContext(void* context) {
  auto** img_ptr = static_cast<void**>(context);
  if (!img_ptr || !*img_ptr) return;
  EGLDisplay dpy = eglGetCurrentDisplay();
  static auto eglDestroyImageKHR_fn =
      reinterpret_cast<PFNEGLDESTROYIMAGEKHRPROC>(
          eglGetProcAddress("eglDestroyImageKHR"));
  if (dpy != EGL_NO_DISPLAY && eglDestroyImageKHR_fn) {
    eglDestroyImageKHR_fn(dpy, reinterpret_cast<EGLImageKHR>(*img_ptr));
  }
  *img_ptr = nullptr;
}

void SpawnRefreshHelper(const char* arg1, const char* arg2) {
  static std::mutex pids_mu;
  static std::vector<pid_t> pids;

  std::lock_guard<std::mutex> lock(pids_mu);
  for (auto it = pids.begin(); it != pids.end();) {
    int st = 0;
    if (waitpid(*it, &st, WNOHANG) != 0) {
      it = pids.erase(it);
    } else {
      ++it;
    }
  }
  if (pids.size() > 8) {
    return;
  }

  const char* path = "/usr/local/bin/hy320f-refresh";
  char a0[] = "/usr/local/bin/hy320f-refresh";
  char a1[16];
  char a2[32];
  snprintf(a1, sizeof(a1), "%s", arg1);
  char* argv_buf[4] = {a0, a1, nullptr, nullptr};
  if (arg2) {
    snprintf(a2, sizeof(a2), "%s", arg2);
    argv_buf[2] = a2;
  }

  pid_t child = -1;
  if (posix_spawn(&child, path, nullptr, nullptr, argv_buf, environ) == 0 &&
      child > 0) {
    pids.push_back(child);
  }
}

}  // namespace

CedrusVideoFrame::CedrusVideoFrame(AVFrame* frame,
                                   int64_t timestamp,
                                   int width,
                                   int height)
    : VideoFrame(timestamp), frame_(frame), width_(width), height_(height) {}

CedrusVideoFrame::~CedrusVideoFrame() {
  if (frame_) {
    av_frame_free(&frame_);
  }
}

VideoDecoder::VideoDecoder(SbMediaVideoCodec video_codec,
                           SbPlayerOutputMode output_mode,
                           SbDecodeTargetGraphicsContextProvider* provider)
    : video_codec_(video_codec),
      output_mode_(output_mode),
      provider_(provider) {}

VideoDecoder::~VideoDecoder() {
  Reset();
  if (refresh_set_) {
    refresh_set_ = false;
    SpawnRefreshHelper("reset", nullptr);
  }
}

void VideoDecoder::Initialize(const DecoderStatusCB& decoder_status_cb,
                              const ErrorCB& error_cb) {
  SB_DCHECK(BelongsToCurrentThread());
  decoder_status_cb_ = decoder_status_cb;
  error_cb_ = error_cb;
}

void VideoDecoder::WriteInputBuffers(const InputBuffers& input_buffers) {
  SB_DCHECK(BelongsToCurrentThread());
  if (stream_ended_ || error_occurred_) {
    return;
  }
  if (!decoder_thread_) {
    decoder_thread_.reset(new starboard::player::JobThread("cedrus_dec"));
  }
  for (const auto& input_buffer : input_buffers) {
    ++pending_inputs_;
    decoder_thread_->job_queue()->Schedule(
        std::bind(&VideoDecoder::DecodeOneBuffer, this, input_buffer));
  }
  if (InputStatus() == kNeedMoreInput) {
    Schedule(std::bind(decoder_status_cb_, kNeedMoreInput,
                       scoped_refptr<VideoFrame>()));
  }
}

void VideoDecoder::WriteEndOfStream() {
  SB_DCHECK(BelongsToCurrentThread());
  stream_ended_ = true;
  if (!decoder_thread_) {
    Schedule(std::bind(decoder_status_cb_, kBufferFull,
                       VideoFrame::CreateEOSFrame()));
    return;
  }
  decoder_thread_->job_queue()->Schedule(
      std::bind(&VideoDecoder::DecodeEndOfStream, this));
}

void VideoDecoder::Reset() {
  SB_DCHECK(BelongsToCurrentThread());
  if (decoder_thread_) {
    decoder_thread_->job_queue()->Schedule(
        std::bind(&VideoDecoder::TeardownCodec, this));
    decoder_thread_.reset();
  }
  error_occurred_ = false;
  stream_ended_ = false;
  pending_inputs_ = 0;
  CancelPendingJobs();
  ScopedLock lock(decode_target_mutex_);
  frames_.clear();
  uploaded_frame_ = nullptr;
    retired_.clear();
}

void VideoDecoder::ReportError(const std::string& error_message) {
  SB_LOG(ERROR) << "CedrusVideoDecoder error: " << error_message;
  error_occurred_ = true;
  Schedule(std::bind(error_cb_, kSbPlayerErrorDecode, error_message));
}

void VideoDecoder::InitializeCodec() {
  enum AVCodecID cid = AV_CODEC_ID_NONE;
  if (video_codec_ == kSbMediaVideoCodecH264) {
    cid = AV_CODEC_ID_H264;
  } else if (video_codec_ == kSbMediaVideoCodecH265) {
    cid = AV_CODEC_ID_HEVC;
  } else {
    ReportError("Unsupported codec for CedrusVideoDecoder");
    return;
  }

  const AVCodec* codec = avcodec_find_decoder(cid);
  if (!codec) {
    ReportError("avcodec_find_decoder failed");
    return;
  }

  int ret = av_hwdevice_ctx_create(&hw_device_ctx_, AV_HWDEVICE_TYPE_VAAPI,
                                   "/dev/dri/renderD128", nullptr, 0);
  if (ret < 0) {
    ret = av_hwdevice_ctx_create(&hw_device_ctx_, AV_HWDEVICE_TYPE_VAAPI,
                                 nullptr, nullptr, 0);
  }
  if (ret < 0) {
    SB_LOG(WARNING) << "Cedrus: av_hwdevice_ctx_create(vaapi) failed: " << ret;
    hw_device_ctx_ = nullptr;
  } else {
    SB_LOG(INFO) << "Cedrus: created HW device vaapi";
  }

  codec_ctx_ = avcodec_alloc_context3(codec);
  if (!codec_ctx_) {
    ReportError("avcodec_alloc_context3 failed");
    return;
  }
  codec_ctx_->width = current_width_;
  codec_ctx_->height = current_height_;
  codec_ctx_->thread_count = 1;
  // Renderer queue (12) + on-screen and retired frames, on top of the DPB.
  codec_ctx_->extra_hw_frames = 16;
  if (hw_device_ctx_) {
    codec_ctx_->hw_device_ctx = av_buffer_ref(hw_device_ctx_);
    codec_ctx_->get_format = GetVaapiFormat;
  }

  ret = avcodec_open2(codec_ctx_, codec, nullptr);
  if (ret < 0) {
    ReportError(FormatString("avcodec_open2 failed: %d", ret));
    TeardownCodec();
    return;
  }

  packet_ = av_packet_alloc();
  recv_frame_ = av_frame_alloc();
  SB_LOG(INFO) << "CedrusVideoDecoder initialized: codec=" << codec->name
               << " hw=" << (hw_device_ctx_ != nullptr) << " "
               << current_width_ << "x" << current_height_;
}

void VideoDecoder::TeardownCodec() {
  if (recv_frame_) {
    av_frame_free(&recv_frame_);
  }
  if (packet_) {
    av_packet_free(&packet_);
  }
  if (codec_ctx_) {
    avcodec_free_context(&codec_ctx_);
  }
  if (hw_device_ctx_) {
    av_buffer_unref(&hw_device_ctx_);
  }

  SbDecodeTarget to_release = kSbDecodeTargetInvalid;
  void* img_to_release = nullptr;
  {
    ScopedLock lock(decode_target_mutex_);
    to_release = decode_target_;
    decode_target_ = kSbDecodeTargetInvalid;
    img_to_release = current_egl_image_;
    current_egl_image_ = nullptr;
    frames_.clear();
    uploaded_frame_ = nullptr;
    retired_.clear();
  }
  if (img_to_release && provider_) {
    SbDecodeTargetRunInGlesContext(provider_, &DestroyEglImageInGlesContext,
                                   &img_to_release);
  }
  if (SbDecodeTargetIsValid(to_release) && provider_) {
    DecodeTargetRelease(provider_, to_release);
  }
}

void VideoDecoder::MaybeSwitchRefreshRate(int64_t pts) {
  if (refresh_set_) {
    return;
  }
  if (codec_ctx_ && codec_ctx_->framerate.num > 0 &&
      codec_ctx_->framerate.den > 0) {
    double fps = static_cast<double>(codec_ctx_->framerate.num) /
                 codec_ctx_->framerate.den;
    if (fps > 1.0 && fps <= 240.0) {
      char buf[32];
      snprintf(buf, sizeof(buf), "%.6f", fps);
      SpawnRefreshHelper("set", buf);
      refresh_set_ = true;
      return;
    }
  }
  if (pts > 0) {
    if (last_refresh_pts_ >= 0 && pts > last_refresh_pts_) {
      int64_t delta = pts - last_refresh_pts_;
      if (delta >= 4000 && delta <= 250000) {
        pts_deltas_.push_back(delta);
      }
    }
    last_refresh_pts_ = pts;
    if (pts_deltas_.size() >= 6) {
      std::sort(pts_deltas_.begin(), pts_deltas_.end());
      int64_t median = pts_deltas_[pts_deltas_.size() / 2];
      double fps = 1000000.0 / static_cast<double>(median);
      if (fps > 1.0 && fps <= 240.0) {
        char buf[32];
        snprintf(buf, sizeof(buf), "%.6f", fps);
        SpawnRefreshHelper("set", buf);
        refresh_set_ = true;
      }
    }
  }
}

int VideoDecoder::DrainDecodedFrames() {
  int count = 0;
  while (true) {
    int ret = avcodec_receive_frame(codec_ctx_, recv_frame_);
    if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
      break;
    }
    if (ret < 0) {
      SB_LOG(WARNING) << "Cedrus: avcodec_receive_frame err=" << ret;
      break;
    }
    int w = recv_frame_->width > 0 ? recv_frame_->width : current_width_;
    int h = recv_frame_->height > 0 ? recv_frame_->height : current_height_;
    int64_t ts = recv_frame_->pts != AV_NOPTS_VALUE ? recv_frame_->pts : 0;
    MaybeSwitchRefreshRate(ts);
    AVFrame* drm_frame = nullptr;
    if (recv_frame_->format == AV_PIX_FMT_VAAPI) {
      drm_frame = av_frame_alloc();
      if (drm_frame) {
        drm_frame->format = AV_PIX_FMT_DRM_PRIME;
        int map_ret = av_hwframe_map(drm_frame, recv_frame_, AV_HWFRAME_MAP_READ);
        if (map_ret < 0) {
          SB_LOG(WARNING) << "Cedrus: av_hwframe_map(DRM_PRIME) err=" << map_ret;
          av_frame_free(&drm_frame);
        } else {
          drm_frame->width = w;
          drm_frame->height = h;
          drm_frame->pts = recv_frame_->pts;
        }
      }
      av_frame_unref(recv_frame_);
      if (!drm_frame) continue;
    } else {
      drm_frame = av_frame_clone(recv_frame_);
      av_frame_unref(recv_frame_);
      if (!drm_frame) continue;
    }

    scoped_refptr<CedrusVideoFrame> vf(new CedrusVideoFrame(drm_frame, ts, w, h));
    {
      ScopedLock lock(decode_target_mutex_);
      while (frames_.size() > 3 && frames_.begin()->second->HasOneRef()) {
        RetireFront_Locked();
      }
      auto same = frames_.find(ts);
      if (same != frames_.end() && same->second.get() == uploaded_frame_) {
        retired_.push_back(same->second);
      }
      frames_[ts] = vf;
      ++stat_decoded_;
    }
    Schedule(std::bind(decoder_status_cb_, InputStatus(), vf));
    ++count;
  }
  return count;
}

void VideoDecoder::DecodeOneBuffer(
    const scoped_refptr<InputBuffer>& input_buffer) {
  --pending_inputs_;
  if (error_occurred_) return;
  const auto& info = input_buffer->video_stream_info();
  if (!codec_ctx_ || info.frame_width != current_width_ ||
      info.frame_height != current_height_) {
    current_width_ = info.frame_width;
    current_height_ = info.frame_height;
    TeardownCodec();
    InitializeCodec();
    if (!codec_ctx_) return;
  }

  av_packet_unref(packet_);
  if (av_new_packet(packet_, input_buffer->size()) < 0) {
    return;
  }
  memcpy(packet_->data, input_buffer->data(), input_buffer->size());
  packet_->pts = input_buffer->timestamp();
  packet_->dts = AV_NOPTS_VALUE;

  int ret = avcodec_send_packet(codec_ctx_, packet_);
  if (ret == AVERROR(EAGAIN)) {
    DrainDecodedFrames();
    ret = avcodec_send_packet(codec_ctx_, packet_);
  }
  if (ret < 0 && ret != AVERROR(EAGAIN)) {
    static int err_log_count = 0;
    if (++err_log_count <= 10) {
      char errbuf[128] = {0};
      av_strerror(ret, errbuf, sizeof(errbuf));
      SB_LOG(WARNING) << "Cedrus: avcodec_send_packet err=" << ret << " (" << errbuf
                      << ") size=" << input_buffer->size()
                      << " key=" << input_buffer->video_sample_info().is_key_frame;
    }
  }
  DrainDecodedFrames();
  if (InputStatus() == kNeedMoreInput) {
    Schedule(std::bind(decoder_status_cb_, kNeedMoreInput,
                       scoped_refptr<VideoFrame>()));
  }
}

void VideoDecoder::DecodeEndOfStream() {
  if (codec_ctx_) {
    avcodec_send_packet(codec_ctx_, nullptr);
    DrainDecodedFrames();
  }
  Schedule(
      std::bind(decoder_status_cb_, kBufferFull, VideoFrame::CreateEOSFrame()));
}

void VideoDecoder::UpdateDecodeTarget_Locked(
    const scoped_refptr<CedrusVideoFrame>& frame) {
  if (!provider_ || frame.get() == uploaded_frame_) {
    return;
  }
  DmabufUploadParams params;
  params.frame = frame->av_frame();
  params.width = frame->width();
  params.height = frame->height();
  params.decode_target = decode_target_;
  params.egl_image = current_egl_image_;
  SbDecodeTargetRunInGlesContext(provider_, &UploadDmabufInGlesContext,
                                 &params);
  decode_target_ = params.decode_target;
  current_egl_image_ = params.egl_image;
  uploaded_frame_ = frame.get();
  ++stat_uploaded_;
  while (retired_.size() > 2) {
    retired_.pop_front();
  }
}

void VideoDecoder::RetireFront_Locked() {
  scoped_refptr<CedrusVideoFrame> front = frames_.begin()->second;
  frames_.erase(frames_.begin());
  if (front.get() == uploaded_frame_) {
    retired_.push_back(front);
  }
}

SbDecodeTarget VideoDecoder::GetCurrentDecodeTarget() {
  ScopedLock lock(decode_target_mutex_);
  // HY320F_VIDEO_STATS=1: once per 5 s, frames decoded / shown / draw calls.
  static const bool stats = getenv("HY320F_VIDEO_STATS") != nullptr;
  if (stats) {
    ++stat_calls_;
    int64_t now = CurrentMonotonicTime();
    if (stat_t0_ == 0) stat_t0_ = now;
    if (now - stat_t0_ >= 5000000) {
      double sec = (now - stat_t0_) / 1e6;
      SB_LOG(INFO) << "HY320F video: decoded " << stat_decoded_ / sec
                   << " fps, shown " << stat_uploaded_ / sec << " fps, draws "
                   << stat_calls_ / sec << "/s";
      stat_t0_ = now;
      stat_decoded_ = stat_uploaded_ = stat_calls_ = 0;
    }
  }
  while (frames_.size() > 1 && frames_.begin()->second->HasOneRef()) {
    RetireFront_Locked();
  }
  if (!frames_.empty()) {
    UpdateDecodeTarget_Locked(frames_.begin()->second);
  }
  if (SbDecodeTargetIsValid(decode_target_)) {
    return DecodeTargetCopy(decode_target_);
  }
  return kSbDecodeTargetInvalid;
}

}  // namespace cedrus
}  // namespace shared
}  // namespace starboard
