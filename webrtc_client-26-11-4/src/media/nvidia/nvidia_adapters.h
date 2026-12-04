#ifndef APPS_WEBRTC_CLIENT_MEDIA_NVIDIA_NVIDIA_ADAPTERS_H_
#define APPS_WEBRTC_CLIENT_MEDIA_NVIDIA_NVIDIA_ADAPTERS_H_

#include <memory>
#include <vector>

#include "api/environment/environment.h"
#include "api/video_codecs/sdp_video_format.h"
#include "api/video_codecs/video_decoder.h"
#include "api/video_codecs/video_encoder.h"
#include "media/h265/h265_format.h"
#include "media/nvidia/nvdec_decoder.h"
#include "media/nvidia/nvenc_encoder.h"
#include "modules/video_coding/codecs/h264/include/h264.h"

namespace webrtc_media {

struct FfmpegNvencH265EncoderTemplateAdapter {
  static std::vector<webrtc::SdpVideoFormat> SupportedFormats() {
    if (!FfmpegNvencEncoder::IsAvailable("hevc_nvenc")) return {};
    return H265SdpFormats();
  }
  static std::unique_ptr<webrtc::VideoEncoder> CreateEncoder(
      const webrtc::Environment&, const webrtc::SdpVideoFormat&) {
    return std::make_unique<FfmpegNvencEncoder>("hevc_nvenc", true);
  }
  static bool IsScalabilityModeSupported(webrtc::ScalabilityMode) {
    return false;
  }
};

struct FfmpegNvencH264EncoderTemplateAdapter {
  static std::vector<webrtc::SdpVideoFormat> SupportedFormats() {
    if (!FfmpegNvencEncoder::IsAvailable("h264_nvenc")) return {};
    return webrtc::SupportedH264Codecs(/*add_scalability_modes=*/false);
  }
  static std::unique_ptr<webrtc::VideoEncoder> CreateEncoder(
      const webrtc::Environment&, const webrtc::SdpVideoFormat&) {
    return std::make_unique<FfmpegNvencEncoder>("h264_nvenc", false);
  }
  static bool IsScalabilityModeSupported(webrtc::ScalabilityMode) {
    return false;
  }
};

struct FfmpegNvdecH265DecoderTemplateAdapter {
  static std::vector<webrtc::SdpVideoFormat> SupportedFormats() {
    if (!FfmpegNvdecDecoder::IsAvailable("hevc_cuvid")) return {};
    return H265SdpFormats();
  }
  static std::unique_ptr<webrtc::VideoDecoder> CreateDecoder(
      const webrtc::Environment&, const webrtc::SdpVideoFormat&) {
    return std::make_unique<FfmpegNvdecDecoder>("hevc_cuvid", true);
  }
};

struct FfmpegNvdecH264DecoderTemplateAdapter {
  static std::vector<webrtc::SdpVideoFormat> SupportedFormats() {
    if (!FfmpegNvdecDecoder::IsAvailable("h264_cuvid")) return {};
    return webrtc::SupportedH264DecoderCodecs();
  }
  static std::unique_ptr<webrtc::VideoDecoder> CreateDecoder(
      const webrtc::Environment&, const webrtc::SdpVideoFormat&) {
    return std::make_unique<FfmpegNvdecDecoder>("h264_cuvid", false);
  }
};

}  // namespace webrtc_media

#endif  // APPS_WEBRTC_CLIENT_MEDIA_NVIDIA_NVIDIA_ADAPTERS_H_
