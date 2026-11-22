#ifndef APPS_WEBRTC_CLIENT_MEDIA_ROCKCHIP_NV12_DMA_H_
#define APPS_WEBRTC_CLIENT_MEDIA_ROCKCHIP_NV12_DMA_H_

namespace webrtc {
class VideoFrame;
}

namespace webrtc {

// 返回 NV12 VideoFrame 背后的 DMA-BUF fd；普通 CPU buffer 返回 -1。
// Phase 0 还没有 RGA/DMA-BUF 源，这里的实现总是 -1；Phase 2 再接入。
int GetNv12DmaBufFd(const VideoFrame& frame);

}  // namespace webrtc

#endif  // APPS_WEBRTC_CLIENT_MEDIA_ROCKCHIP_NV12_DMA_H_
