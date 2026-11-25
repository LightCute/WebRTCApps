#ifndef APPS_WEBRTC_CLIENT_MEDIA_H265_FFMPEG_H265_ADAPTERS_H_
#define APPS_WEBRTC_CLIENT_MEDIA_H265_FFMPEG_H265_ADAPTERS_H_

#include <memory>
#include <vector>

#include "api/environment/environment.h"
#include "api/video_codecs/sdp_video_format.h"
#include "api/video_codecs/video_decoder.h"
#include "api/video_codecs/video_encoder.h"
#include "media/h265/ffmpeg_h265_decoder.h"
#include "media/h265/ffmpeg_h265_encoder.h"
#include "media/h265/h265_format.h"

namespace webrtc_media {

struct FfmpegH265EncoderTemplateAdapter {
  static std::vector<webrtc::SdpVideoFormat> SupportedFormats() {
    if (!FfmpegH265Encoder::IsAvailable()) return {};
    return H265SdpFormats();
  }
  static std::unique_ptr<webrtc::VideoEncoder> CreateEncoder(
      const webrtc::Environment&, const webrtc::SdpVideoFormat&) {
    return std::make_unique<FfmpegH265Encoder>();
  }
  static bool IsScalabilityModeSupported(webrtc::ScalabilityMode) {
    return false;
  }
};

struct FfmpegH265DecoderTemplateAdapter {
  static std::vector<webrtc::SdpVideoFormat> SupportedFormats() {
    if (!FfmpegH265Decoder::IsAvailable()) return {};
    return H265SdpFormats();
  }
  static std::unique_ptr<webrtc::VideoDecoder> CreateDecoder(
      const webrtc::Environment&, const webrtc::SdpVideoFormat&) {
    return std::make_unique<FfmpegH265Decoder>();
  }
};

}  // namespace webrtc_media

#endif  // APPS_WEBRTC_CLIENT_MEDIA_H265_FFMPEG_H265_ADAPTERS_H_
