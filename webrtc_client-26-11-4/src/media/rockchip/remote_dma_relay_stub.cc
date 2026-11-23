// 非 arm64：远端 DMA relay 不可用。
#include "media/rockchip/remote_dma_relay.h"

namespace webrtc_media {

RemoteDmaRelay* RemoteDmaRelay::Instance() { return nullptr; }

bool RemoteDmaRelay::Publish(const uint8_t*, int, const uint8_t*, int, int,
                             int) {
  return false;
}

std::string RemoteDmaRelay::socket_path() const { return std::string(); }

}  // namespace webrtc_media
