#include "media/shm_video_writer.h"

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunsafe-buffer-usage"
#pragma clang diagnostic ignored "-Wunsafe-buffer-usage"

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <new>

#include "rtc_base/logging.h"

namespace webrtc_media {

ShmVideoChannel::~ShmVideoChannel() { Destroy(); }

bool ShmVideoChannel::Start(const std::string& name) {
  Destroy();
  if (name.empty()) {
    return false;
  }
  name_ = (name[0] == '/') ? name : ("/" + name);

  // 同名残留段先清掉，避免读者 attach 到旧段。
  shm_unlink(name_.c_str());
  fd_ = shm_open(name_.c_str(), O_CREAT | O_RDWR, 0600);
  if (fd_ < 0) {
    RTC_LOG(LS_ERROR) << "ShmVideoChannel: shm_open(" << name_
                      << ") failed: " << std::strerror(errno);
    return false;
  }
  const size_t total = ShmTotalSize(kShmSlotDataBytes, kShmSlots);
  if (ftruncate(fd_, static_cast<off_t>(total)) != 0) {
    RTC_LOG(LS_ERROR) << "ShmVideoChannel: ftruncate failed: "
                      << std::strerror(errno);
    ::close(fd_);
    fd_ = -1;
    shm_unlink(name_.c_str());
    return false;
  }
  base_ = mmap(nullptr, total, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, 0);
  if (base_ == MAP_FAILED) {
    RTC_LOG(LS_ERROR) << "ShmVideoChannel: mmap failed: "
                      << std::strerror(errno);
    base_ = nullptr;
    ::close(fd_);
    fd_ = -1;
    shm_unlink(name_.c_str());
    return false;
  }
  mapped_size_ = total;

  // 值初始化定宽字段/原子；pthread 对象随后显式 init。
  control_ = new (base_) ShmControl{};
  control_->magic = kShmMagic;
  control_->version = kShmVersion;
  control_->control_size = static_cast<uint32_t>(sizeof(ShmControl));
  control_->slot_data_bytes = kShmSlotDataBytes;
  control_->slot_count = kShmSlots;
  control_->slot_header_size = static_cast<uint32_t>(sizeof(ShmSlotHeader));

  pthread_mutexattr_t mtx_attr;
  pthread_mutexattr_init(&mtx_attr);
  pthread_mutexattr_setpshared(&mtx_attr, PTHREAD_PROCESS_SHARED);
  pthread_mutexattr_setrobust(&mtx_attr, PTHREAD_MUTEX_ROBUST);
  for (uint32_t i = 0; i < kShmSlots; ++i) {
    pthread_mutex_init(&control_->slot_mutexes[i], &mtx_attr);
    const size_t off = ShmSlotOffset(control_->control_size,
                                     control_->slot_data_bytes, i);
    new (static_cast<uint8_t*>(base_) + off) ShmSlotHeader{};
  }
  pthread_mutexattr_destroy(&mtx_attr);

  next_slot_ = 0;
  next_seq_ = 0;
  first_frame_sent_ = false;

  RTC_LOG(LS_INFO) << "ShmVideoChannel started: " << name_
                   << " slot=" << kShmSlotDataBytes << " x " << kShmSlots
                   << " abi=v" << kShmVersion;
  return true;
}

void ShmVideoChannel::Destroy() {
  StopWriting();
  if (control_ != nullptr) {
    for (uint32_t i = 0; i < control_->slot_count; ++i) {
      pthread_mutex_destroy(&control_->slot_mutexes[i]);
    }
    control_ = nullptr;
  }
  if (base_ != nullptr) {
    munmap(base_, mapped_size_);
    base_ = nullptr;
    mapped_size_ = 0;
  }
  if (fd_ >= 0) {
    ::close(fd_);
    fd_ = -1;
  }
  if (!name_.empty()) {
    shm_unlink(name_.c_str());
    RTC_LOG(LS_INFO) << "ShmVideoChannel destroyed: " << name_;
    name_.clear();
  }
  first_frame_sent_ = false;
  std::lock_guard<std::mutex> lock(mailbox_mutex_);
  pending_.reset();
}

void ShmVideoChannel::StartWriting() {
  if (!control_) {
    return;
  }
  {
    std::lock_guard<std::mutex> lock(mailbox_mutex_);
    publish_enabled_ = true;
    if (writing_) {
      return;  // writer 线程已在运行（video_on / 重呼复用）
    }
    writing_ = true;
    stop_thread_ = false;
  }
  writer_thread_ = std::thread(&ShmVideoChannel::WriterLoop, this);
}

void ShmVideoChannel::Unpublish() {
  if (control_ == nullptr) {
    return;
  }
  std::lock_guard<std::mutex> lock(mailbox_mutex_);
  publish_enabled_ = false;
  pending_.reset();
  // 停止后复位首帧标记：重新 StartWriting 的第一帧要再次触发回调，
  // 否则 ready 永远回不到 true，UI 收不到新的 video_render。
  first_frame_sent_ = false;
  control_->latest_seq.store(0, std::memory_order_release);
}

void ShmVideoChannel::StopWriting() {
  bool was_writing = false;
  {
    std::lock_guard<std::mutex> lock(mailbox_mutex_);
    publish_enabled_ = false;
    if (!writing_) {
      return;
    }
    writing_ = false;
    stop_thread_ = true;
    pending_.reset();
    was_writing = true;
  }
  mailbox_cv_.notify_all();
  if (writer_thread_.joinable()) {
    writer_thread_.join();
  }
  // 停止发布：新读者 attach 时不应再拿到上一段视频的最后一帧
  // （video_off / PC 重建后等待新帧）。
  if (was_writing && control_ != nullptr) {
    control_->latest_seq.store(0, std::memory_order_release);
  }
}

bool ShmVideoChannel::writing() const {
  std::lock_guard<std::mutex> lock(mailbox_mutex_);
  return writing_;
}

void ShmVideoChannel::SubmitFrame(const ShmFrameHeader& head,
                                  std::vector<uint8_t> data) {
  std::lock_guard<std::mutex> lock(mailbox_mutex_);
  if (!writing_ || !publish_enabled_) {
    return;
  }
  last_format_.store(head.format);
  pending_ = Frame{head, std::move(data)};
  mailbox_cv_.notify_one();
}

void ShmVideoChannel::SetFirstFrameCallback(
    std::function<void(uint32_t, uint32_t)> cb) {
  first_frame_cb_ = std::move(cb);
}

void ShmVideoChannel::WriterLoop() {
  while (true) {
    Frame frame;
    {
      std::unique_lock<std::mutex> lock(mailbox_mutex_);
      mailbox_cv_.wait(lock, [this] { return stop_thread_ || pending_; });
      if (stop_thread_ && !pending_) {
        return;
      }
      if (pending_) {
        frame = std::move(*pending_);
        pending_.reset();
      } else {
        continue;
      }
    }
    WriteFrame(frame);
  }
}

void ShmVideoChannel::WriteFrame(const Frame& frame) {
  if (control_ == nullptr) {
    return;
  }
  if (frame.head.frame_len > control_->slot_data_bytes) {
    control_->dropped_frames.fetch_add(1, std::memory_order_relaxed);
    RTC_LOG(LS_WARNING) << "ShmVideoChannel: frame too large: "
                        << frame.head.frame_len << " > "
                        << control_->slot_data_bytes;
    return;
  }

  // 广播环：找一个当前没被读者占用的槽。trylock 失败就换下一个，
  // 全部忙则丢当前帧——写端永不因读者阻塞。
  for (uint32_t i = 0; i < control_->slot_count; ++i) {
    const uint32_t slot = (next_slot_ + i) % control_->slot_count;
    pthread_mutex_t* m = &control_->slot_mutexes[slot];
    int rc = pthread_mutex_trylock(m);
    if (rc == EOWNERDEAD) {
      // 上个持有者（读者）崩溃：恢复一致性后继续使用该槽。
      pthread_mutex_consistent(m);
      rc = 0;
    }
    if (rc != 0) {
      continue;  // EBUSY：这个槽正被读者拷贝，试下一个
    }

    const size_t off = ShmSlotOffset(control_->control_size,
                                     control_->slot_data_bytes, slot);
    auto* sh =
        reinterpret_cast<ShmSlotHeader*>(static_cast<uint8_t*>(base_) + off);
    sh->head = frame.head;
    std::memcpy(static_cast<uint8_t*>(base_) + off + sizeof(ShmSlotHeader),
                frame.data.data(), frame.head.frame_len);
    const uint64_t seq = ++next_seq_;
    sh->seq.store(seq, std::memory_order_release);
    {
      // 与 Unpublish 串行：停止发布后不再更新 latest_seq。
      std::lock_guard<std::mutex> lock(mailbox_mutex_);
      if (!publish_enabled_) {
        pthread_mutex_unlock(m);
        return;
      }
      control_->latest_slot.store(slot, std::memory_order_release);
      control_->latest_seq.store(seq, std::memory_order_release);
      control_->write_frames.fetch_add(1, std::memory_order_relaxed);
    }
    next_slot_ = (slot + 1) % control_->slot_count;
    pthread_mutex_unlock(m);

    last_width_.store(frame.head.width);
    last_height_.store(frame.head.height);
    const bool layout_changed =
        !first_frame_sent_ || last_cb_width_ != frame.head.width ||
        last_cb_height_ != frame.head.height;
    if (layout_changed) {
      first_frame_sent_ = true;
      last_cb_width_ = frame.head.width;
      last_cb_height_ = frame.head.height;
      if (first_frame_cb_) {
        first_frame_cb_(frame.head.width, frame.head.height);
      }
    }
    return;
  }

  control_->dropped_frames.fetch_add(1, std::memory_order_relaxed);
}

}  // namespace webrtc_media

#pragma GCC diagnostic pop
