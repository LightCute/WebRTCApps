#ifndef APPS_WEBRTC_CLIENT_MEDIA_H265_FFMPEG_H265_DECODER_H_
#define APPS_WEBRTC_CLIENT_MEDIA_H265_FFMPEG_H265_DECODER_H_

#include <cstdint>

#include "api/video_codecs/video_decoder.h"

struct AVCodecContext;
struct AVFrame;
struct AVPacket;

namespace webrtc_media {

// PC 软件 H265 解码器：FFmpeg hevc。
class FfmpegH265Decoder : public webrtc::VideoDecoder {
 public:
  FfmpegH265Decoder();
  ~FfmpegH265Decoder() override;

  bool Configure(const Settings& settings) override;
  int32_t Decode(const webrtc::EncodedImage& input_image,
                 int64_t render_time_ms) override;
  int32_t RegisterDecodeCompleteCallback(
      webrtc::DecodedImageCallback* callback) override;
  int32_t Release() override;
  DecoderInfo GetDecoderInfo() const override;

  static bool IsAvailable();

 private:
  void Close();
  bool EmitFrame(const webrtc::EncodedImage& input_image,
                 int64_t render_time_ms);

  AVCodecContext* ctx_ = nullptr;
  AVFrame* frame_ = nullptr;
  AVPacket* packet_ = nullptr;
  webrtc::DecodedImageCallback* callback_ = nullptr;
};

}  // namespace webrtc_media

#endif  // APPS_WEBRTC_CLIENT_MEDIA_H265_FFMPEG_H265_DECODER_H_
