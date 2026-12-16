
#ifndef STARBOARD_LINUX_ARM64X11_EGL_CEDRUS_VIDEO_DECODER_H_
#define STARBOARD_LINUX_ARM64X11_EGL_CEDRUS_VIDEO_DECODER_H_

#include <atomic>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "starboard/common/mutex.h"
#include "starboard/common/ref_counted.h"
#include "starboard/decode_target.h"
#include "starboard/media.h"
#include "starboard/shared/internal_only.h"
#include "starboard/shared/starboard/player/filter/video_decoder_internal.h"
#include "starboard/shared/starboard/player/filter/video_frame_internal.h"
#include "starboard/shared/starboard/player/input_buffer_internal.h"
#include "starboard/shared/starboard/player/job_queue.h"
#include "starboard/shared/starboard/player/job_thread.h"

struct AVBufferRef;
struct AVCodecContext;
struct AVFrame;
struct AVPacket;

namespace starboard {
namespace shared {
namespace cedrus {

class CedrusVideoFrame
    : public starboard::player::filter::VideoFrame {
 public:
  CedrusVideoFrame(AVFrame* frame, int64_t timestamp, int width, int height);
  AVFrame* av_frame() const { return frame_; }
  int width() const { return width_; }
  int height() const { return height_; }

 private:
  ~CedrusVideoFrame() override;
  AVFrame* frame_;
  int width_;
  int height_;
};

class VideoDecoder : public starboard::player::filter::VideoDecoder,
                     private starboard::player::JobQueue::JobOwner {
 public:
  VideoDecoder(SbMediaVideoCodec video_codec,
               SbPlayerOutputMode output_mode,
               SbDecodeTargetGraphicsContextProvider* provider);
  ~VideoDecoder() override;

  void Initialize(const DecoderStatusCB& decoder_status_cb,
                  const ErrorCB& error_cb) override;
  size_t GetPrerollFrameCount() const override { return 3; }
  int64_t GetPrerollTimeout() const override { return kSbInt64Max; }
  // 60 fps H.264 needs slack: with 4 (66 ms) the renderer found an empty
  // queue on ~25 % of draws and dropped ~15 frames/s (2026-11-29).
  size_t GetMaxNumberOfCachedFrames() const override { return 12; }

  void WriteInputBuffers(const InputBuffers& input_buffers) override;
  void WriteEndOfStream() override;
  void Reset() override;

 private:
  void ReportError(const std::string& error_message);
  void InitializeCodec();
  void TeardownCodec();
  void DecodeOneBuffer(const scoped_refptr<InputBuffer>& input_buffer);
  void DecodeEndOfStream();
  int DrainDecodedFrames();
  void MaybeSwitchRefreshRate(int64_t pts);

  SbDecodeTarget GetCurrentDecodeTarget() override;
  void UpdateDecodeTarget_Locked(const scoped_refptr<CedrusVideoFrame>& frame);
  void RetireFront_Locked();

  SbMediaVideoCodec video_codec_;
  SbPlayerOutputMode output_mode_;
  SbDecodeTargetGraphicsContextProvider* provider_;

  DecoderStatusCB decoder_status_cb_;
  ErrorCB error_cb_;

  AVBufferRef* hw_device_ctx_ = nullptr;
  AVCodecContext* codec_ctx_ = nullptr;
  AVPacket* packet_ = nullptr;
  AVFrame* recv_frame_ = nullptr;

  int current_width_ = 0;
  int current_height_ = 0;
  bool stream_ended_ = false;
  bool error_occurred_ = false;
  bool refresh_set_ = false;
  int64_t last_refresh_pts_ = -1;
  std::vector<int64_t> pts_deltas_;

  // Input buffers queued on the decoder thread but not decoded yet. Asking
  // for the next buffer before the current one is decoded keeps several in
  // flight; one at a time, every frame waited on a player/media thread round
  // trip and 60 fps playback starved on ~25 % of draws (2026-11-29).
  static constexpr int kMaxPendingInputs = 4;
  std::atomic<int> pending_inputs_{0};
  Status InputStatus() const {
    return pending_inputs_.load() < kMaxPendingInputs ? kNeedMoreInput
                                                      : kBufferFull;
  }

  starboard::player::ScopedJobThreadPtr decoder_thread_;

  Mutex decode_target_mutex_;
  SbDecodeTarget decode_target_ = kSbDecodeTargetInvalid;
  void* current_egl_image_ = nullptr;
  const CedrusVideoFrame* uploaded_frame_ = nullptr;
  // Frames that left frames_ while on screen (and the one before, which the
  // GPU may still sample). Holding them keeps their V4L2 capture buffers from
  // being decoded into while the EGLImage still shows them.
  std::deque<scoped_refptr<CedrusVideoFrame>> retired_;
  int64_t stat_t0_ = 0;
  int stat_decoded_ = 0, stat_uploaded_ = 0, stat_calls_ = 0;
  std::map<int64_t, scoped_refptr<CedrusVideoFrame>> frames_;
};

}  // namespace cedrus
}  // namespace shared
}  // namespace starboard

#endif  // STARBOARD_LINUX_ARM64X11_EGL_CEDRUS_VIDEO_DECODER_H_
