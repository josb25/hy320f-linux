
#include "starboard/linux/arm64x11_egl/cedrus_audio_decoder.h"

#include <cstring>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
}

#include "starboard/common/log.h"

namespace starboard {
namespace shared {
namespace cedrus {

using starboard::player::DecodedAudio;

AudioDecoder::AudioDecoder(const AudioStreamInfo& audio_stream_info)
    : stream_info_(audio_stream_info) {
  InitializeCodec();
}

AudioDecoder::~AudioDecoder() {
  TeardownCodec();
}

void AudioDecoder::InitializeCodec() {
  enum AVCodecID cid = AV_CODEC_ID_NONE;
  switch (stream_info_.codec) {
    case kSbMediaAudioCodecAac:
      cid = AV_CODEC_ID_AAC;
      break;
    case kSbMediaAudioCodecAc3:
      cid = AV_CODEC_ID_AC3;
      break;
    case kSbMediaAudioCodecEac3:
      cid = AV_CODEC_ID_EAC3;
      break;
    case kSbMediaAudioCodecMp3:
      cid = AV_CODEC_ID_MP3;
      break;
    case kSbMediaAudioCodecOpus:
      cid = AV_CODEC_ID_OPUS;
      break;
    default:
      return;
  }

  const AVCodec* codec = avcodec_find_decoder(cid);
  if (!codec) return;

  codec_ctx_ = avcodec_alloc_context3(codec);
  if (!codec_ctx_) return;

  codec_ctx_->sample_rate = stream_info_.samples_per_second;
  av_channel_layout_default(&codec_ctx_->ch_layout,
                            stream_info_.number_of_channels);

  if (!stream_info_.audio_specific_config.empty()) {
    size_t sz = stream_info_.audio_specific_config.size();
    codec_ctx_->extradata = static_cast<uint8_t*>(
        av_mallocz(sz + AV_INPUT_BUFFER_PADDING_SIZE));
    if (codec_ctx_->extradata) {
      memcpy(codec_ctx_->extradata, stream_info_.audio_specific_config.data(), sz);
      codec_ctx_->extradata_size = static_cast<int>(sz);
    }
  }

  if (avcodec_open2(codec_ctx_, codec, nullptr) < 0) {
    TeardownCodec();
    return;
  }

  packet_ = av_packet_alloc();
  frame_ = av_frame_alloc();
  SB_LOG(INFO) << "CedrusAudioDecoder initialized: codec=" << codec->name
               << " ch=" << stream_info_.number_of_channels
               << " rate=" << stream_info_.samples_per_second;
}

void AudioDecoder::TeardownCodec() {
  if (swr_) {
    swr_free(&swr_);
  }
  if (frame_) {
    av_frame_free(&frame_);
  }
  if (packet_) {
    av_packet_free(&packet_);
  }
  if (codec_ctx_) {
    avcodec_free_context(&codec_ctx_);
  }
  swr_in_rate_ = 0;
  swr_in_fmt_ = -1;
  swr_in_ch_ = 0;
}

void AudioDecoder::Initialize(const OutputCB& output_cb,
                              const ErrorCB& error_cb) {
  output_cb_ = output_cb;
  error_cb_ = error_cb;
}

void AudioDecoder::DrainFrames() {
  while (codec_ctx_) {
    int ret = avcodec_receive_frame(codec_ctx_, frame_);
    if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF || ret < 0) {
      break;
    }

    int out_ch = stream_info_.number_of_channels;
    int out_rate = stream_info_.samples_per_second;
    int in_ch = frame_->ch_layout.nb_channels > 0 ? frame_->ch_layout.nb_channels : out_ch;
    int in_rate = frame_->sample_rate > 0 ? frame_->sample_rate : out_rate;

    if (!swr_ || swr_in_rate_ != in_rate || swr_in_fmt_ != frame_->format ||
        swr_in_ch_ != in_ch) {
      if (swr_) swr_free(&swr_);
      AVChannelLayout out_layout;
      av_channel_layout_default(&out_layout, out_ch);
      AVChannelLayout in_layout;
      if (frame_->ch_layout.nb_channels > 0) {
        av_channel_layout_copy(&in_layout, &frame_->ch_layout);
      } else {
        av_channel_layout_default(&in_layout, in_ch);
      }
      if (swr_alloc_set_opts2(&swr_, &out_layout, AV_SAMPLE_FMT_FLT, out_rate,
                              &in_layout,
                              static_cast<enum AVSampleFormat>(frame_->format),
                              in_rate, 0, nullptr) < 0 ||
          swr_init(swr_) < 0) {
        av_channel_layout_uninit(&out_layout);
        av_channel_layout_uninit(&in_layout);
        av_frame_unref(frame_);
        continue;
      }
      av_channel_layout_uninit(&out_layout);
      av_channel_layout_uninit(&in_layout);
      swr_in_rate_ = in_rate;
      swr_in_fmt_ = frame_->format;
      swr_in_ch_ = in_ch;
    }

    int max_out = swr_get_out_samples(swr_, frame_->nb_samples);
    if (max_out <= 0) {
      av_frame_unref(frame_);
      continue;
    }

    int64_t ts = frame_->pts != AV_NOPTS_VALUE ? frame_->pts : 0;
    size_t buf_bytes = static_cast<size_t>(max_out) * out_ch * sizeof(float);
    scoped_refptr<DecodedAudio> decoded(new DecodedAudio(
        out_ch, kSbMediaAudioSampleTypeFloat32,
        kSbMediaAudioFrameStorageTypeInterleaved, ts, buf_bytes));

    uint8_t* out_planes[1] = {decoded->data()};
    int converted = swr_convert(
        swr_, out_planes, max_out,
        const_cast<const uint8_t**>(frame_->extended_data), frame_->nb_samples);
    av_frame_unref(frame_);

    if (converted > 0) {
      decoded->ShrinkTo(static_cast<size_t>(converted) * out_ch * sizeof(float));
      decoded_audios_.push(decoded);
      Schedule(output_cb_);
    }
  }
}

void AudioDecoder::Decode(const InputBuffers& input_buffers,
                          const ConsumedCB& consumed_cb) {
  if (stream_ended_ || !codec_ctx_) {
    Schedule(consumed_cb);
    return;
  }
  for (const auto& buf : input_buffers) {
    av_packet_unref(packet_);
    if (av_new_packet(packet_, buf->size()) == 0) {
      memcpy(packet_->data, buf->data(), buf->size());
      packet_->pts = buf->timestamp();
      packet_->dts = buf->timestamp();
      int ret = avcodec_send_packet(codec_ctx_, packet_);
      if (ret == AVERROR(EAGAIN)) {
        DrainFrames();
        avcodec_send_packet(codec_ctx_, packet_);
      }
      DrainFrames();
    }
  }
  Schedule(consumed_cb);
}

void AudioDecoder::WriteEndOfStream() {
  stream_ended_ = true;
  if (codec_ctx_) {
    avcodec_send_packet(codec_ctx_, nullptr);
    DrainFrames();
  }
  decoded_audios_.push(new DecodedAudio);
  Schedule(output_cb_);
}

scoped_refptr<DecodedAudio> AudioDecoder::Read(int* samples_per_second) {
  if (decoded_audios_.empty()) {
    return nullptr;
  }
  *samples_per_second = stream_info_.samples_per_second;
  scoped_refptr<DecodedAudio> out = decoded_audios_.front();
  decoded_audios_.pop();
  return out;
}

void AudioDecoder::Reset() {
  CancelPendingJobs();
  while (!decoded_audios_.empty()) {
    decoded_audios_.pop();
  }
  stream_ended_ = false;
  if (codec_ctx_) {
    avcodec_flush_buffers(codec_ctx_);
  }
}

}  // namespace cedrus
}  // namespace shared
}  // namespace starboard
