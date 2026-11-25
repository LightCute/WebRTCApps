#include "media/rockchip/video_codec_rockchip.h"

#include <cstdlib>
#include <cstring>

#include "api/video_codecs/video_decoder_factory_template.h"
#include "api/video_codecs/video_decoder_factory_template_libvpx_vp8_adapter.h"
#include "api/video_codecs/video_decoder_factory_template_open_h264_adapter.h"
#include "api/video_codecs/video_encoder_factory_template.h"
#include "api/video_codecs/video_encoder_factory_template_libvpx_vp8_adapter.h"
#include "api/video_codecs/video_encoder_factory_template_open_h264_adapter.h"
#include "media/rockchip/rk_mpp_codec.h"
#include "rtc_base/logging.h"

// rk_mpp_stubs.cc 提供的运行时探测（dlopen librockchip_mpp）。
bool MppLibLoad();

namespace webrtc_media {

std::unique_ptr<webrtc::VideoEncoderFactory>
CreateRockchipEncoderFactory() {
  if (!MppLibLoad()) {
    RTC_LOG(LS_INFO) << "MPP not available, skip rockchip encoder factory";
    return nullptr;
  }
  const char* mode = std::getenv("WEBRTC_VIDEO_CODEC");
  if (mode != nullptr && std::strcmp(mode, "h264_mpp") == 0) {
    RTC_LOG(LS_INFO) << "MPP available, force MppH264 encoder only";
    return std::make_unique<webrtc::VideoEncoderFactoryTemplate<
        webrtc::MppH264EncoderTemplateAdapter>>();
  }
  const char* prefer = std::getenv("WEBRTC_PREFER_CODEC");
  const bool prefer_h264 = prefer != nullptr &&
                           std::strcmp(prefer, "h264") == 0;
  if (!prefer_h264) {
    RTC_LOG(LS_INFO) << "MPP available, prefer H265 encoder";
    return std::make_unique<webrtc::VideoEncoderFactoryTemplate<
        webrtc::MppH265EncoderTemplateAdapter,
        webrtc::MppH264EncoderTemplateAdapter,
        webrtc::OpenH264EncoderTemplateAdapter,
        webrtc::LibvpxVp8EncoderTemplateAdapter>>();
  }
  RTC_LOG(LS_INFO) << "MPP available, using MppH264 encoder";
  return std::make_unique<webrtc::VideoEncoderFactoryTemplate<
      webrtc::MppH264EncoderTemplateAdapter,
      webrtc::MppH265EncoderTemplateAdapter,
      webrtc::OpenH264EncoderTemplateAdapter,
      webrtc::LibvpxVp8EncoderTemplateAdapter>>();
}

std::unique_ptr<webrtc::VideoDecoderFactory>
CreateRockchipDecoderFactory() {
  if (!MppLibLoad()) {
    RTC_LOG(LS_INFO) << "MPP not available, skip rockchip decoder factory";
    return nullptr;
  }
  const char* prefer = std::getenv("WEBRTC_PREFER_CODEC");
  const bool prefer_h264 = prefer != nullptr &&
                           std::strcmp(prefer, "h264") == 0;
  if (!prefer_h264) {
    RTC_LOG(LS_INFO) << "MPP available, prefer H265 decoder";
    return std::make_unique<webrtc::VideoDecoderFactoryTemplate<
        webrtc::MppH265DecoderTemplateAdapter,
        webrtc::MppH264DecoderTemplateAdapter,
        webrtc::OpenH264DecoderTemplateAdapter,
        webrtc::LibvpxVp8DecoderTemplateAdapter>>();
  }
  RTC_LOG(LS_INFO) << "MPP available, using MppH264 decoder";
  return std::make_unique<webrtc::VideoDecoderFactoryTemplate<
      webrtc::MppH264DecoderTemplateAdapter,
      webrtc::MppH265DecoderTemplateAdapter,
      webrtc::OpenH264DecoderTemplateAdapter,
      webrtc::LibvpxVp8DecoderTemplateAdapter>>();
}

}  // namespace webrtc_media
