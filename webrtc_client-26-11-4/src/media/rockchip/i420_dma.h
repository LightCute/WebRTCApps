#ifndef APPS_WEBRTC_CLIENT_MEDIA_ROCKCHIP_I420_DMA_H_
#define APPS_WEBRTC_CLIENT_MEDIA_ROCKCHIP_I420_DMA_H_

#include "api/scoped_refptr.h"
#include "api/video/video_frame_buffer.h"

namespace webrtc {
class VideoFrame;

// Wraps an I420 DMA-BUF fd as an I420BufferInterface. The fd is not owned.
scoped_refptr<VideoFrameBuffer> CreateI420DmaBufBuffer(int width,
                                                       int height,
                                                       int fd,
                                                       int stride);

// Returns the DMA-BUF fd behind an I420 VideoFrame, or -1.
int GetI420DmaBufFd(const VideoFrame& frame);

}  // namespace webrtc

#endif  // APPS_WEBRTC_CLIENT_MEDIA_ROCKCHIP_I420_DMA_H_
