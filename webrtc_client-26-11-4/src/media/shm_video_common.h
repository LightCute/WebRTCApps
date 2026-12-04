#ifndef APPS_WEBRTC_CLIENT_MEDIA_SHM_VIDEO_COMMON_H_
#define APPS_WEBRTC_CLIENT_MEDIA_SHM_VIDEO_COMMON_H_

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <pthread.h>

namespace webrtc_media {

// SHM ABI v4：单写者、多读者、最新帧语义。
// 改动布局/尺寸必须提升 kShmVersion。
// v3：槽数 8→4、槽大小 4MB→8MB，覆盖 2592×1944 I420（7.2MB）。
// v4：新增 NV12 帧格式（解码器不再 CPU 解交织）。
//     ShmControl 内嵌 slot_mutexes[kShmSlots]，槽数变化会改布局；
//     v4 布局与 v3 相同，但 reader 必须理解 NV12，故升版本拒绝旧 reader。
// v7：帧头增加 recv/decode 时间戳，供 per-frame e2e/分段诊断。
inline constexpr uint32_t kShmMagic = 0x57455631;  // "WEV1"（魔数沿用）
inline constexpr uint32_t kShmVersion = 7;
inline constexpr uint32_t kShmSlots = 4;
inline constexpr uint32_t kShmSlotDataBytes = 8 * 1024 * 1024;  // 覆盖 2592×1944

enum class ShmPixelFormat : uint8_t {
  kI420 = 0,
  kRgba = 1,  // 预留，v2 不使用
  kNV12 = 2,  // v4：Y 平面 + 交织 UV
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
  // v5：写端 CLOCK_MONOTONIC 毫秒，用于诊断采集→UI 的端到端年龄。
  uint64_t write_time_ms;
  uint64_t frame_id;       // RTP timestamp / 写端帧标识
  uint64_t decode_done_ms; // PC 解码完成（CLOCK_MONOTONIC）
  // v7：per-frame 生命周期分段（CLOCK_MONOTONIC ms；0 = 未知）。
  uint64_t recv_first_ms;    // 首包到达
  uint64_t recv_last_ms;     // 末包到达
  uint64_t decode_start_ms;  // 解码开始
  uint64_t decode_finish_ms; // 解码完成
};

// 每个槽的头部：定宽字段（Python ctypes 可直接解析），后接 I420 数据。
// seq == 0 表示该槽尚未写入；每次成功写入 +1。
struct ShmSlotHeader {
  ShmFrameHeader head;
  std::atomic<uint64_t> seq;
};

static_assert(std::atomic<uint64_t>::is_always_lock_free,
              "SHM slot seq must be lock-free");
static_assert(std::atomic<uint32_t>::is_always_lock_free,
              "SHM control atomics must be lock-free");

// 定宽字段在前（Python ctypes/探针不用猜 pthread 结构大小）；
// 每槽一个进程共享 robust mutex；control_size 由写者填。
struct ShmControl {
  uint32_t magic;
  uint32_t version;
  uint32_t control_size;      // = sizeof(ShmControl)
  uint32_t slot_data_bytes;
  uint32_t slot_count;
  uint32_t slot_header_size;  // = sizeof(ShmSlotHeader)
  uint32_t reserved0;
  uint32_t reserved1;

  std::atomic<uint64_t> latest_seq;   // 最新已发布帧序号（0 = 尚无帧）
  std::atomic<uint32_t> latest_slot;  // latest_seq 所在槽
  uint32_t reserved2;
  std::atomic<uint64_t> write_frames;    // 成功写入帧数
  std::atomic<uint64_t> dropped_frames;  // 写端找不到空闲槽/超槽而丢弃

  pthread_mutex_t slot_mutexes[kShmSlots];  // PTHREAD_PROCESS_SHARED|ROBUST
};

inline size_t ShmSlotStride(uint32_t slot_data_bytes) {
  return sizeof(ShmSlotHeader) + slot_data_bytes;
}

inline size_t ShmSlotOffset(uint32_t control_size, uint32_t slot_data_bytes,
                            uint32_t index) {
  return control_size + static_cast<size_t>(index) *
                            ShmSlotStride(slot_data_bytes);
}

inline size_t ShmSlotDataOffset(uint32_t control_size,
                                uint32_t slot_data_bytes, uint32_t index) {
  return ShmSlotOffset(control_size, slot_data_bytes, index) +
         sizeof(ShmSlotHeader);
}

inline size_t ShmTotalSize(uint32_t slot_data_bytes,
                           uint32_t slot_count) {
  return sizeof(ShmControl) +
         static_cast<size_t>(slot_count) * ShmSlotStride(slot_data_bytes);
}

}  // namespace webrtc_media

#endif  // APPS_WEBRTC_CLIENT_MEDIA_SHM_VIDEO_COMMON_H_
