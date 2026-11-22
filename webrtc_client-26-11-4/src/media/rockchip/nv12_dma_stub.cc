#include "media/rockchip/nv12_dma.h"

namespace webrtc {

// Phase 0：没有 DMA-BUF 源，编码器走 CPU NV12 路径。
int GetNv12DmaBufFd(const VideoFrame&) {
  return -1;
}

}  // namespace webrtc
