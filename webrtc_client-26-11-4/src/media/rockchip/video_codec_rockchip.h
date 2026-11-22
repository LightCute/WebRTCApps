#ifndef APPS_WEBRTC_CLIENT_MEDIA_ROCKCHIP_VIDEO_CODEC_ROCKCHIP_H_
#define APPS_WEBRTC_CLIENT_MEDIA_ROCKCHIP_VIDEO_CODEC_ROCKCHIP_H_

#include <memory>

namespace webrtc {
class VideoDecoderFactory;
class VideoEncoderFactory;
}  // namespace webrtc

namespace webrtc_media {

// arm64 且 MPP 库可用时返回硬件工厂；否则返回 nullptr，由调用方回退软件。
std::unique_ptr<webrtc::VideoEncoderFactory> CreateRockchipEncoderFactory();
std::unique_ptr<webrtc::VideoDecoderFactory> CreateRockchipDecoderFactory();

}  // namespace webrtc_media

#endif  // APPS_WEBRTC_CLIENT_MEDIA_ROCKCHIP_VIDEO_CODEC_ROCKCHIP_H_
