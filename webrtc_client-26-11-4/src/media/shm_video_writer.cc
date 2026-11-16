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
#include <ctime>

#include "rtc_base/logging.h"

namespace webrtc_media {

namespace {
constexpr int kWriteTimeoutMs = 100;
}  // namespace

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

  pthread_mutexattr_t mtx_attr;
  pthread_mutexattr_init(&mtx_attr);
  pthread_mutexattr_setpshared(&mtx_attr, PTHREAD_PROCESS_SHARED);
  pthread_mutexattr_setrobust(&mtx_attr, PTHREAD_MUTEX_ROBUST);
  pthread_mutex_init(&control_->mutex, &mtx_attr);
  pthread_mutexattr_destroy(&mtx_attr);

  pthread_condattr_t cv_attr;
  pthread_condattr_init(&cv_attr);
  pthread_condattr_setpshared(&cv_attr, PTHREAD_PROCESS_SHARED);
  pthread_cond_init(&control_->can_read, &cv_attr);
  pthread_cond_init(&control_->can_write, &cv_attr);
  pthread_condattr_destroy(&cv_attr);

  RTC_LOG(LS_INFO) << "ShmVideoChannel started: " << name_
                   << " slot=" << kShmSlotDataBytes << " x " << kShmSlots;
  return true;
}

void ShmVideoChannel::Destroy() {
  StopWriting();
  if (control_ != nullptr) {
    pthread_cond_destroy(&control_->can_write);
    pthread_cond_destroy(&control_->can_read);
    pthread_mutex_destroy(&control_->mutex);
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
    if (writing_) {
      return;
    }
    writing_ = true;
    stop_thread_ = false;
  }
  writer_thread_ = std::thread(&ShmVideoChannel::WriterLoop, this);
}

void ShmVideoChannel::StopWriting() {
  {
    std::lock_guard<std::mutex> lock(mailbox_mutex_);
    if (!writing_) {
      return;
    }
    writing_ = false;
    stop_thread_ = true;
    pending_.reset();
  }
  mailbox_cv_.notify_all();
  if (writer_thread_.joinable()) {
    writer_thread_.join();
  }
}

bool ShmVideoChannel::writing() const {
  std::lock_guard<std::mutex> lock(mailbox_mutex_);
  return writing_;
}

void ShmVideoChannel::SubmitFrame(const ShmFrameHeader& head,
                                  std::vector<uint8_t> data) {
  std::lock_guard<std::mutex> lock(mailbox_mutex_);
  if (!writing_) {
    return;
  }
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

bool ShmVideoChannel::LockShm() {
  if (control_ == nullptr) {
    return false;
  }
  const int rc = pthread_mutex_lock(&control_->mutex);
  if (rc == EOWNERDEAD) {
    // 对端/写者崩溃时恢复到一致状态，清空可读帧。
    pthread_mutex_consistent(&control_->mutex);
    control_->write_index.store(0);
    control_->read_index.store(0);
    control_->frame_count.store(0);
    return true;
  }
  return rc == 0;
}

void ShmVideoChannel::UnlockShm() {
  if (control_ != nullptr) {
    pthread_mutex_unlock(&control_->mutex);
  }
}

void ShmVideoChannel::WriteFrame(const Frame& frame) {
  if (control_ == nullptr) {
    return;
  }
  if (frame.head.frame_len > control_->slot_data_bytes) {
    control_->dropped_frames.fetch_add(1);
    RTC_LOG(LS_WARNING) << "ShmVideoChannel: frame too large: "
                        << frame.head.frame_len << " > "
                        << control_->slot_data_bytes;
    return;
  }
  if (!LockShm()) {
    return;
  }
  if (control_->frame_count.load() >= control_->slot_count) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_nsec += kWriteTimeoutMs * 1000 * 1000;
    if (ts.tv_nsec >= 1000000000) {
      ts.tv_sec += 1;
      ts.tv_nsec -= 1000000000;
    }
    pthread_cond_timedwait(&control_->can_write, &control_->mutex, &ts);
  }
  if (control_->frame_count.load() >= control_->slot_count) {
    control_->dropped_frames.fetch_add(1);
    UnlockShm();
    return;
  }

  const uint32_t index = control_->write_index.load();
  const size_t offset =
      ShmSlotOffset(control_->control_size, control_->slot_data_bytes, index);
  auto* head = reinterpret_cast<ShmFrameHeader*>(
      static_cast<uint8_t*>(base_) + offset);
  *head = frame.head;
  std::memcpy(static_cast<uint8_t*>(base_) + offset + sizeof(ShmFrameHeader),
              frame.data.data(), frame.head.frame_len);

  control_->write_index.store((index + 1) % control_->slot_count);
  control_->frame_count.fetch_add(1);
  control_->write_frames.fetch_add(1);
  last_width_.store(frame.head.width);
  last_height_.store(frame.head.height);
  pthread_cond_signal(&control_->can_read);
  UnlockShm();

  if (!first_frame_sent_) {
    first_frame_sent_ = true;
    if (first_frame_cb_) {
      first_frame_cb_(frame.head.width, frame.head.height);
    }
  }
}

}  // namespace webrtc_media

#pragma GCC diagnostic pop
