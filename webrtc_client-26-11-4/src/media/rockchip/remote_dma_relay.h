#ifndef APPS_WEBRTC_CLIENT_MEDIA_ROCKCHIP_REMOTE_DMA_RELAY_H_
#define APPS_WEBRTC_CLIENT_MEDIA_ROCKCHIP_REMOTE_DMA_RELAY_H_

#include <atomic>
#include <cstdint>
#include <string>
#include <thread>

#include "media/gst_dma_ack.h"
#include "media/rockchip/dma_buf_pool.h"

namespace webrtc_media {

// 远端解码 NV12 → daemon 自有 DMA 池 → UI 通过 fd 直接渲染（P3b 方案 A）。
// 单例：解码路径（ShmVideoSink）发布帧，UI 通过 Unix socket 订阅。
class RemoteDmaRelay {
 public:
  static RemoteDmaRelay* Instance();

  // 发布一帧 NV12。返回 false 表示未启用或无空闲槽（丢帧）。
  bool Publish(const uint8_t* y, int stride_y, const uint8_t* uv,
               int stride_uv, int width, int height);

  // 已启动时返回 socket 路径，否则空串。
  std::string socket_path() const;

 private:
  RemoteDmaRelay();
  ~RemoteDmaRelay();
  bool EnsureStarted(int width, int height);
  void ServerLoop();

  DmaBufPool pool_;
  bool started_ = false;
  int width_ = 0;
  int height_ = 0;
  size_t frame_size_ = 0;
  std::string socket_path_;
  std::string ack_path_;
  int ack_fd_ = -1;
  DmaAckBlock* ack_ = nullptr;
  int listen_fd_ = -1;
  std::atomic<bool> stop_{false};
  std::thread thread_;
  uint32_t next_slot_ = 0;
  uint32_t seq_ = 0;
};

}  // namespace webrtc_media

#endif  // APPS_WEBRTC_CLIENT_MEDIA_ROCKCHIP_REMOTE_DMA_RELAY_H_
