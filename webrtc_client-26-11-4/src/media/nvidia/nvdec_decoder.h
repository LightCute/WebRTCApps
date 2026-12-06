#ifndef APPS_WEBRTC_CLIENT_MEDIA_NVIDIA_NVDEC_DECODER_H_
#define APPS_WEBRTC_CLIENT_MEDIA_NVIDIA_NVDEC_DECODER_H_

#include <cstdint>
#include <memory>

#include "api/video_codecs/video_decoder.h"

struct AVCodecContext;
struct AVFrame;
struct AVPacket;

namespace webrtc_media {

// PC NVIDIA NVDEC 解码器：FFmpeg hevc_cuvid / h264_cuvid。
class FfmpegNvdecDecoder : public webrtc::VideoDecoder {
 public:
  FfmpegNvdecDecoder(const char* codec_name, bool is_h265);
  ~FfmpegNvdecDecoder() override;

  bool Configure(const Settings& settings) override;
  int32_t Decode(const webrtc::EncodedImage& input_image,
                 int64_t render_time_ms) override;
  int32_t RegisterDecodeCompleteCallback(
      webrtc::DecodedImageCallback* callback) override;
  int32_t Release() override;
  DecoderInfo GetDecoderInfo() const override;

  static bool IsAvailable(const char* codec_name);

 private:
  void Close();
  bool EmitFrame(const webrtc::EncodedImage& input_image,
                 int64_t render_time_ms);

  bool is_h265_ = false;
  const char* codec_name_ = "hevc_cuvid";
  AVCodecContext* ctx_ = nullptr;
  AVFrame* frame_ = nullptr;
  AVPacket* packet_ = nullptr;
  webrtc::DecodedImageCallback* callback_ = nullptr;
  std::unique_ptr<webrtc::VideoDecoder> fallback_;
};

}  // namespace webrtc_media

#endif  // APPS_WEBRTC_CLIENT_MEDIA_NVIDIA_NVDEC_DECODER_H_
