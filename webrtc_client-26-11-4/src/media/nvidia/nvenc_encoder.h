#ifndef APPS_WEBRTC_CLIENT_MEDIA_NVIDIA_NVENC_ENCODER_H_
#define APPS_WEBRTC_CLIENT_MEDIA_NVIDIA_NVENC_ENCODER_H_

#include <cstdint>

#include "api/video_codecs/video_encoder.h"

struct AVCodecContext;
struct AVFrame;
struct AVPacket;

namespace webrtc_media {

// PC NVIDIA NVENC 编码器：FFmpeg hevc_nvenc / h264_nvenc。
class FfmpegNvencEncoder : public webrtc::VideoEncoder {
 public:
  FfmpegNvencEncoder(const char* codec_name, bool is_h265);
  ~FfmpegNvencEncoder() override;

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

  static bool IsAvailable(const char* codec_name);

 private:
  bool Open(int width, int height, int fps, int bitrate_bps);
  void Close();
  int32_t EncodeFrame(const webrtc::VideoFrame& frame, bool force_key);

  bool is_h265_ = false;
  const char* codec_name_ = "hevc_nvenc";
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

#endif  // APPS_WEBRTC_CLIENT_MEDIA_NVIDIA_NVENC_ENCODER_H_
