// x64/非 arm64 构建：GStreamer MPP helper 只在板卡上可用。
// 这里提供空实现，让 video_source.cc 的引用能正常链接。
#include "media/rockchip/gst_helper_capture.h"

namespace webrtc_media {

std::unique_ptr<HelperVideoCapturer> HelperVideoCapturer::Create(
    const VideoDeviceInfo& dev) {
  (void)dev;
  return nullptr;
}

}  // namespace webrtc_media
