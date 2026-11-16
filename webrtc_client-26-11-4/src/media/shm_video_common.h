#ifndef APPS_WEBRTC_CLIENT_MEDIA_SHM_VIDEO_COMMON_H_
#define APPS_WEBRTC_CLIENT_MEDIA_SHM_VIDEO_COMMON_H_

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <pthread.h>

namespace webrtc_media {

// SHM ABI v1。改动布局/尺寸必须提升 kShmVersion。
inline constexpr uint32_t kShmMagic = 0x57455631;  // "WEV1"
inline constexpr uint32_t kShmVersion = 1;
inline constexpr uint32_t kShmSlots = 8;
inline constexpr uint32_t kShmSlotDataBytes = 4 * 1024 * 1024;  // 覆盖 1080p I420

enum class ShmPixelFormat : uint8_t {
  kI420 = 0,
  kRgba = 1,  // 预留，v1 不使用
};

enum ShmFrameFlags : uint8_t {
  kShmFlagKeyframe = 1u << 0,  // 预留（I420 流无此信息）
  kShmFlagNtpUnset = 1u << 1,  // ntp_time_ms 无效（写 0）
};

struct ShmFrameHeader {
  uint64_t ntp_time_ms;  // A/V sync 用；为 0 且置 kShmFlagNtpUnset 表示无值
  uint32_t frame_len;    // 紧凑 I420 字节数
  uint16_t width;
  uint16_t height;
  uint8_t format;    // ShmPixelFormat
  uint8_t rotation;  // 0/90/180/270
  uint8_t flags;     // ShmFrameFlags
  uint8_t reserved;
};

// 定宽字段在前（Python ctypes/探针不用猜 pthread 结构大小）；
// 同步对象在后；control_size 由写者填，用于计算槽偏移。
struct ShmControl {
  uint32_t magic;
  uint32_t version;
  uint32_t control_size;  // = sizeof(ShmControl)
  uint32_t slot_data_bytes;
  uint32_t slot_count;

  std::atomic<uint32_t> write_index;   // 下一个写槽
  std::atomic<uint32_t> read_index;    // 下一个读槽
  std::atomic<uint32_t> frame_count;   // 当前未读帧数（available）
  std::atomic<uint64_t> write_frames;  // 累计写入帧数（FPS 用）
  std::atomic<uint64_t> read_frames;   // 累计读取帧数
  std::atomic<uint64_t> dropped_frames;  // 累计丢弃（环满/超槽）

  pthread_mutex_t mutex;  // PTHREAD_PROCESS_SHARED | PTHREAD_MUTEX_ROBUST
  pthread_cond_t can_read;
  pthread_cond_t can_write;
};

inline size_t ShmTotalSize(uint32_t slot_data_bytes,
                           uint32_t slot_count) {
  return sizeof(ShmControl) +
         static_cast<size_t>(slot_count) *
             (sizeof(ShmFrameHeader) + slot_data_bytes);
}

inline size_t ShmSlotOffset(uint32_t control_size, uint32_t slot_data_bytes,
                            uint32_t index) {
  return control_size + static_cast<size_t>(index) *
                            (sizeof(ShmFrameHeader) + slot_data_bytes);
}

}  // namespace webrtc_media

#endif  // APPS_WEBRTC_CLIENT_MEDIA_SHM_VIDEO_COMMON_H_
