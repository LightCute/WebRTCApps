#ifndef APPS_WEBRTC_CLIENT_MEDIA_ROCKCHIP_NV12_DMA_H_
#define APPS_WEBRTC_CLIENT_MEDIA_ROCKCHIP_NV12_DMA_H_

#include "api/scoped_refptr.h"
#include "api/video/video_frame_buffer.h"

namespace webrtc {
class VideoFrame;
}

namespace webrtc {

// Creates an NV12 VideoFrameBuffer that carries a DMA-BUF fd. The CPU planes
// are not populated; ToI420() converts from the fd with RGA.
scoped_refptr<VideoFrameBuffer> CreateNv12DmaBufBuffer(int width,
                                                       int height,
                                                       int fd,
                                                       int stride,
                                                       int ver_stride);

// Returns the DMA-BUF fd behind an NV12 VideoFrame, or -1 for CPU buffers.
int GetNv12DmaBufFd(const VideoFrame& frame);

}  // namespace webrtc

#endif  // APPS_WEBRTC_CLIENT_MEDIA_ROCKCHIP_NV12_DMA_H_
