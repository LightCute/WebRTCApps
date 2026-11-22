#include "media/rockchip/video_codec_rockchip.h"

namespace webrtc_media {

// x64 / 非 Rockchip 平台：不提供硬件工厂，调用方回退软件编解码。
std::unique_ptr<webrtc::VideoEncoderFactory>
CreateRockchipEncoderFactory() {
  return nullptr;
}

std::unique_ptr<webrtc::VideoDecoderFactory>
CreateRockchipDecoderFactory() {
  return nullptr;
}

}  // namespace webrtc_media
