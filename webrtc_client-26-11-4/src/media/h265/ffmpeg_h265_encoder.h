#ifndef APPS_WEBRTC_CLIENT_MEDIA_H265_FFMPEG_H265_ENCODER_H_
#define APPS_WEBRTC_CLIENT_MEDIA_H265_FFMPEG_H265_ENCODER_H_

#include <cstdint>
#include <memory>
#include <string>

#include "api/video_codecs/video_encoder.h"

struct AVCodecContext;
struct AVFrame;
struct AVPacket;

namespace webrtc_media {

// PC 软件 H265 编码器：FFmpeg libx265，ultrafast + zerolatency。
class FfmpegH265Encoder : public webrtc::VideoEncoder {
 public:
  FfmpegH265Encoder();
  ~FfmpegH265Encoder() override;

  int InitEncode(const webrtc::VideoCodec* codec_settings,
                 const Settings& settings) override;
  int32_t RegisterEncodeCompleteCallback(
      webrtc::EncodedImageCallback* callback) override;
  int32_t Release() override;
  int32_t Encode(const webrtc::VideoFrame& frame,
                 const std::vector<webrtc::VideoFrameType>* frame_types)
      override;
  void SetRates(const RateControlParameters& parameters) override;
  webrtc::VideoEncoder::EncoderInfo GetEncoderInfo() const override;

  static bool IsAvailable();

 private:
  bool Open(int width, int height, int fps, int bitrate_bps);
  void Close();
  int32_t EncodeFrame(const webrtc::VideoFrame& frame, bool force_key);

  AVCodecContext* ctx_ = nullptr;
  AVFrame* av_frame_ = nullptr;
  AVPacket* packet_ = nullptr;
  webrtc::EncodedImageCallback* callback_ = nullptr;
  int width_ = 0;
  int height_ = 0;
  int fps_ = 30;
  int bitrate_bps_ = 1000000;
  int64_t pts_ = 0;
  int64_t last_open_ms_ = 0;
  int64_t last_reopen_ms_ = 0;
  bool reinit_pending_ = false;
};

}  // namespace webrtc_media

#endif  // APPS_WEBRTC_CLIENT_MEDIA_H265_FFMPEG_H265_ENCODER_H_
