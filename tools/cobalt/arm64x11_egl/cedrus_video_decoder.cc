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

#include <cstdlib>
#include <functional>
#include <vector>

#include "starboard/common/log.h"
#include "starboard/common/string.h"
#include "starboard/common/time.h"
#include "starboard/linux/shared/decode_target_internal.h"

namespace starboard {
namespace shared {
namespace cedrus {

namespace {

enum AVPixelFormat GetDrmPrimeFormat(AVCodecContext* ctx,
                                     const enum AVPixelFormat* pix_fmts) {
  (void)ctx;
  for (const enum AVPixelFormat* p = pix_fmts; *p != AV_PIX_FMT_NONE; ++p) {
    if (*p == AV_PIX_FMT_DRM_PRIME) {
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

  const AVDRMLayerDescriptor& layer = desc->layers[0];
  std::vector<EGLint> attrs;
  attrs.reserve(48);
  attrs.push_back(EGL_WIDTH);
  attrs.push_back(p->width);
  attrs.push_back(EGL_HEIGHT);
  attrs.push_back(p->height);
  attrs.push_back(EGL_LINUX_DRM_FOURCC_EXT);
  attrs.push_back(static_cast<EGLint>(layer.format));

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

  int nplanes = layer.nb_planes;
  if (nplanes > 4) nplanes = 4;
  for (int i = 0; i < nplanes; ++i) {
    const AVDRMPlaneDescriptor& pl = layer.planes[i];
    const AVDRMObjectDescriptor& obj = desc->objects[pl.object_index];
    attrs.push_back(kFdAttr[i]);
    attrs.push_back(obj.fd);
    attrs.push_back(kOffAttr[i]);
    attrs.push_back(static_cast<EGLint>(pl.offset));
    attrs.push_back(kPitchAttr[i]);
    attrs.push_back(static_cast<EGLint>(pl.pitch));
    if (obj.format_modifier != 0) {
      attrs.push_back(kModLoAttr[i]);
      attrs.push_back(static_cast<EGLint>(obj.format_modifier & 0xffffffffULL));
      attrs.push_back(kModHiAttr[i]);
      attrs.push_back(
          static_cast<EGLint>((obj.format_modifier >> 32) & 0xffffffffULL));
    }
  }
  attrs.push_back(EGL_NONE);

  EGLImageKHR img = eglCreateImageKHR_fn(
      dpy, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, nullptr, attrs.data());
  if (img == EGL_NO_IMAGE_KHR) {
    SB_LOG(ERROR) << "Cedrus: eglCreateImageKHR failed err=0x" << std::hex
                  << eglGetError() << std::dec << " fourcc=0x" << std::hex
                  << layer.format << std::dec;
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
                 << " fourcc=0x" << std::hex << layer.format << std::dec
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

  enum AVHWDeviceType hw_type = av_hwdevice_find_type_by_name("v4l2request");
  if (hw_type == AV_HWDEVICE_TYPE_NONE) {
    hw_type = AV_HWDEVICE_TYPE_DRM;
  }
  const char* dev = (hw_type == AV_HWDEVICE_TYPE_DRM) ? "/dev/dri/renderD128" : nullptr;
  int ret = av_hwdevice_ctx_create(&hw_device_ctx_, hw_type, dev, nullptr, 0);
  if (ret < 0) {
    SB_LOG(WARNING) << "Cedrus: av_hwdevice_ctx_create("
                    << av_hwdevice_get_type_name(hw_type) << ") failed: " << ret;
    hw_device_ctx_ = nullptr;
  } else {
    SB_LOG(INFO) << "Cedrus: created HW device " << av_hwdevice_get_type_name(hw_type);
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
    codec_ctx_->get_format = GetDrmPrimeFormat;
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
    AVFrame* cloned = av_frame_clone(recv_frame_);
    av_frame_unref(recv_frame_);
    if (!cloned) continue;

    int w = cloned->width > 0 ? cloned->width : current_width_;
    int h = cloned->height > 0 ? cloned->height : current_height_;
    int64_t ts = cloned->pts != AV_NOPTS_VALUE ? cloned->pts : 0;
    scoped_refptr<CedrusVideoFrame> vf(new CedrusVideoFrame(cloned, ts, w, h));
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
