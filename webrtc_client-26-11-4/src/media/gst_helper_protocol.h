#ifndef APPS_WEBRTC_CLIENT_MEDIA_GST_HELPER_PROTOCOL_H_
#define APPS_WEBRTC_CLIENT_MEDIA_GST_HELPER_PROTOCOL_H_

#include <cstddef>
#include <cstdint>

// Shared-memory ABI between mjpeg_gst_helper (GStreamer process) and the
// WebRTC daemon. The helper owns the capture + MPP JPEG decode; the daemon owns
// RGA conversion and encoding.
//
// Layout:
//   [0, 64)                  GstShmGlobal
//   [64 + i*slot_size, ...)  GstShmSlotHeader + NV16 payload
//
// Slot seq is odd while the helper writes the payload and even when complete.
// The reader must only consume an even seq and should re-read the header if the
// seq changed while copying.
namespace webrtc_media {

constexpr uint32_t kGstShmMagic = 0x47535431;   // "GST1"
constexpr uint32_t kGstSlotMagic = 0x544F4C53;  // "SLOT"
// v2：slot header 增加 ver_stride。1080p 的 NV12 UV 平面不再靠 height 猜。
constexpr uint32_t kGstShmVersion = 2;
constexpr size_t kGstSlotAreaOffset = 64;

enum class GstPixelFormat : uint32_t {
  kUnknown = 0,
  kNV16 = 1,
  kNV12 = 2,
  kNV12DmaBuf = 3,
  kI420DmaBuf = 4,
};

struct GstShmGlobal {
  uint32_t magic;
  uint32_t version;
  uint32_t slots;
  uint32_t slot_size;
  uint32_t width;
  uint32_t height;
  uint32_t stride;
  uint32_t reserved;
};

struct GstShmSlotHeader {
  uint32_t magic;
  uint32_t seq;
  uint32_t width;
  uint32_t height;
  uint32_t stride;      // 每行字节数
  uint32_t format;      // GstPixelFormat
  uint64_t pts_us;
  uint32_t size;
  uint32_t reserved;    // DMA 模式下为 slot 下标
  uint32_t ver_stride;  // v2：Y/UV 平面高度（1080 -> 1088）
};

static_assert(sizeof(GstShmGlobal) == 32, "global header ABI");
static_assert(sizeof(GstShmSlotHeader) == 48, "slot header ABI");

}  // namespace webrtc_media

#endif  // APPS_WEBRTC_CLIENT_MEDIA_GST_HELPER_PROTOCOL_H_
