#ifndef APPS_WEBRTC_CLIENT_MEDIA_SHM_VIDEO_WRITER_H_
#define APPS_WEBRTC_CLIENT_MEDIA_SHM_VIDEO_WRITER_H_

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "media/shm_video_common.h"

namespace webrtc_media {

// 一个远端视频通道：POSIX SHM 段 + writer 线程 + 计数器。
// 段生命周期由宿主（引擎）控制；Start 后段一直存在，StartWriting/StopWriting
// 只控制是否写帧，Destroy 才 munmap + shm_unlink。
class ShmVideoChannel {
 public:
  ShmVideoChannel() = default;
  ~ShmVideoChannel();

  ShmVideoChannel(const ShmVideoChannel&) = delete;
  ShmVideoChannel& operator=(const ShmVideoChannel&) = delete;

  // 创建/映射 SHM 段（同名残留先 unlink）。name 必须以 '/' 开头或由本函数补。
  bool Start(const std::string& name);
  // 停止写入 + munmap + shm_unlink。
  void Destroy();

  void StartWriting();
  void StopWriting();
  // 停止发布（不 join writer 线程）：清空 latest_seq，让新读者等待新帧。
  // 用于 video_off/PC 重建等不能 join 的路径。
  void Unpublish();
  bool writing() const;

  // 由 sink（OnFrame 线程）调用：只更新“最新帧”邮箱，不碰 SHM。
  void SubmitFrame(const ShmFrameHeader& head, std::vector<uint8_t> data);

  void SetFirstFrameCallback(std::function<void(uint32_t, uint32_t)> cb);

  const std::string& name() const { return name_; }
  uint32_t slot_data_bytes() const { return kShmSlotDataBytes; }
  uint32_t slot_count() const { return kShmSlots; }
  uint32_t last_width() const { return last_width_.load(); }
  uint32_t last_height() const { return last_height_.load(); }
  uint8_t last_format() const { return last_format_.load(); }

 private:
  struct Frame {
    ShmFrameHeader head{};
    std::vector<uint8_t> data;
  };

  void WriterLoop();
  void WriteFrame(const Frame& frame);

  int fd_ = -1;
  void* base_ = nullptr;
  size_t mapped_size_ = 0;
  ShmControl* control_ = nullptr;
  std::string name_;

  mutable std::mutex mailbox_mutex_;
  std::condition_variable mailbox_cv_;
  std::optional<Frame> pending_;
  bool writing_ = false;
  bool publish_enabled_ = true;  // 由 mailbox_mutex_ 保护
  bool stop_thread_ = false;
  std::thread writer_thread_;
  // writer 线程私有：下一个待写槽 / 下一个帧序号。
  uint32_t next_slot_ = 0;
  uint64_t next_seq_ = 0;

  std::function<void(uint32_t, uint32_t)> first_frame_cb_;
  bool first_frame_sent_ = false;
  uint32_t last_cb_width_ = 0;
  uint32_t last_cb_height_ = 0;
  std::atomic<uint32_t> last_width_{0};
  std::atomic<uint32_t> last_height_{0};
  std::atomic<uint8_t> last_format_{0};
};

}  // namespace webrtc_media

#endif  // APPS_WEBRTC_CLIENT_MEDIA_SHM_VIDEO_WRITER_H_
