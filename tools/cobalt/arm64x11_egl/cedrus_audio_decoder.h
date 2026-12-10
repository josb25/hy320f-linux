
#ifndef STARBOARD_LINUX_ARM64X11_EGL_CEDRUS_AUDIO_DECODER_H_
#define STARBOARD_LINUX_ARM64X11_EGL_CEDRUS_AUDIO_DECODER_H_

#include <queue>

#include "starboard/common/ref_counted.h"
#include "starboard/media.h"
#include "starboard/shared/internal_only.h"
#include "starboard/shared/starboard/media/media_util.h"
#include "starboard/shared/starboard/player/decoded_audio_internal.h"
#include "starboard/shared/starboard/player/filter/audio_decoder_internal.h"
#include "starboard/shared/starboard/player/job_queue.h"

struct AVCodecContext;
struct AVFrame;
struct AVPacket;
struct SwrContext;

namespace starboard {
namespace shared {
namespace cedrus {

class AudioDecoder
    : public ::starboard::shared::starboard::player::filter::AudioDecoder,
      private starboard::player::JobQueue::JobOwner {
 public:
  typedef starboard::media::AudioStreamInfo AudioStreamInfo;

  explicit AudioDecoder(const AudioStreamInfo& audio_stream_info);
  ~AudioDecoder() override;

  bool is_valid() const { return codec_ctx_ != nullptr; }

  void Initialize(const OutputCB& output_cb, const ErrorCB& error_cb) override;
  void Decode(const InputBuffers& input_buffers,
              const ConsumedCB& consumed_cb) override;
  void WriteEndOfStream() override;
  scoped_refptr<DecodedAudio> Read(int* samples_per_second) override;
  void Reset() override;

 private:
  void InitializeCodec();
  void TeardownCodec();
  void DrainFrames();

  OutputCB output_cb_;
  ErrorCB error_cb_;
  AudioStreamInfo stream_info_;

  AVCodecContext* codec_ctx_ = nullptr;
  AVPacket* packet_ = nullptr;
  AVFrame* frame_ = nullptr;
  SwrContext* swr_ = nullptr;
  int swr_in_rate_ = 0;
  int swr_in_fmt_ = -1;
  int swr_in_ch_ = 0;

  bool stream_ended_ = false;
  std::queue<scoped_refptr<DecodedAudio>> decoded_audios_;
};

}  // namespace cedrus
}  // namespace shared
}  // namespace starboard

#endif  // STARBOARD_LINUX_ARM64X11_EGL_CEDRUS_AUDIO_DECODER_H_
