#ifndef APPS_WEBRTC_CLIENT_MEDIA_GST_DMA_PROTOCOL_H_
#define APPS_WEBRTC_CLIENT_MEDIA_GST_DMA_PROTOCOL_H_

#include <cstdint>

// Handshake sent by the helper's DMA-BUF server to the daemon. The fd array
// follows in the same SCM_RIGHTS message.
namespace webrtc_media {

constexpr uint32_t kGstDmaMagic = 0x444D4131;  // "DMA1"
// v3：reserved → format（GstPixelFormat），helper 输出 NV12。
// v4：增加 ver_stride（RGA 对 NV12 的 UV 平面按 16 对齐高度存放）。
constexpr uint32_t kGstDmaVersion = 4;

struct GstDmaHandshake {
  uint32_t magic;
  uint32_t version;
  uint32_t consumer_id;
  uint32_t slot_count;
  uint32_t width;
  uint32_t height;
  uint32_t stride;
  uint64_t frame_size;
  char ack_name[64];
  uint32_t format;      // GstPixelFormat（v3 起）
  uint32_t ver_stride;  // v4：NV12 的 Y/UV 平面高度（16 对齐）
};

static_assert(sizeof(GstDmaHandshake) == 112, "DMA handshake ABI");

}  // namespace webrtc_media

#endif  // APPS_WEBRTC_CLIENT_MEDIA_GST_DMA_PROTOCOL_H_
