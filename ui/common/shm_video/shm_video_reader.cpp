#include "shm_video_reader.h"

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunsafe-buffer-usage"
#pragma clang diagnostic ignored "-Wunsafe-buffer-usage"

#include <fcntl.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <thread>

#include <QDebug>

using webrtc_media::ShmControl;
using webrtc_media::ShmFrameHeader;
using webrtc_media::ShmSlotHeader;

namespace {
constexpr auto kPollInterval = std::chrono::milliseconds(1);
}  // namespace

ShmVideoReader::~ShmVideoReader() { Close(); }

bool ShmVideoReader::Open(const std::string& name) {
  Close();
  if (name.empty()) {
    return false;
  }
  name_ = (name[0] == '/') ? name : ("/" + name);
  fd_ = shm_open(name_.c_str(), O_RDWR, 0);
  if (fd_ < 0) {
    return false;
  }
  struct stat st{};
  if (fstat(fd_, &st) != 0 || st.st_size <= 0) {
    Close();
    return false;
  }
  base_ = mmap(nullptr, static_cast<size_t>(st.st_size),
               PROT_READ | PROT_WRITE, MAP_SHARED, fd_, 0);
  if (base_ == MAP_FAILED) {
    base_ = nullptr;
    Close();
    return false;
  }
  mapped_size_ = static_cast<size_t>(st.st_size);
  control_ = static_cast<ShmControl*>(base_);
  if (control_->magic != webrtc_media::kShmMagic ||
      control_->version != webrtc_media::kShmVersion ||
      control_->control_size != sizeof(ShmControl) ||
      control_->slot_header_size != sizeof(ShmSlotHeader) ||
      control_->slot_count == 0 || control_->slot_data_bytes == 0) {
    qWarning() << "ShmVideoReader: ABI mismatch for"
               << QString::fromStdString(name_);
    Close();
    return false;
  }
  qInfo() << "ShmVideoReader opened" << QString::fromStdString(name_)
          << "slots" << control_->slot_count << "slot_bytes"
          << control_->slot_data_bytes << "abi" << control_->version;
  return true;
}

void ShmVideoReader::Close() {
  if (control_ != nullptr) {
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
  last_seq_ = 0;
  primed_ = false;
  skipped_ = 0;
}

bool ShmVideoReader::ReadFrame(ShmFrameHeader* head,
                               std::vector<uint8_t>* data, int timeout_ms) {
  if (control_ == nullptr || head == nullptr || data == nullptr) {
    return false;
  }
  const auto deadline =
      std::chrono::steady_clock::now() +
      std::chrono::milliseconds(std::max(1, timeout_ms));
  while (std::chrono::steady_clock::now() < deadline) {
    const uint64_t seq = control_->latest_seq.load(std::memory_order_acquire);
    if (seq == 0 || seq == last_seq_) {
      std::this_thread::sleep_for(kPollInterval);
      continue;
    }
    const uint32_t slot = control_->latest_slot.load(std::memory_order_acquire);
    if (slot >= control_->slot_count) {
      std::this_thread::sleep_for(kPollInterval);
      continue;
    }

    pthread_mutex_t* m = &control_->slot_mutexes[slot];
    int rc = pthread_mutex_trylock(m);
    if (rc == EOWNERDEAD) {
      // 持锁进程崩溃：恢复一致性后跳过该槽。
      pthread_mutex_consistent(m);
      pthread_mutex_unlock(m);
      std::this_thread::sleep_for(kPollInterval);
      continue;
    }
    if (rc != 0) {  // EBUSY：写端正写该槽或有其他读者在拷贝
      std::this_thread::sleep_for(kPollInterval);
      continue;
    }

    const size_t off = webrtc_media::ShmSlotOffset(
        control_->control_size, control_->slot_data_bytes, slot);
    auto* sh =
        reinterpret_cast<ShmSlotHeader*>(static_cast<uint8_t*>(base_) + off);
    const uint64_t slot_seq = sh->seq.load(std::memory_order_acquire);
    if (slot_seq != seq) {
      // 读 latest_seq/latest_slot 之间被写端覆盖，重试最新序号。
      pthread_mutex_unlock(m);
      std::this_thread::sleep_for(kPollInterval);
      continue;
    }
    const ShmFrameHeader h = sh->head;
    if (h.frame_len > control_->slot_data_bytes || h.width == 0 ||
        h.height == 0) {
      pthread_mutex_unlock(m);
      if (!primed_) {
        primed_ = true;
        last_seq_ = seq;
      } else {
        skipped_ += seq - last_seq_;
        last_seq_ = seq;
      }
      std::this_thread::sleep_for(kPollInterval);
      continue;
    }

    *head = h;
    data->resize(h.frame_len);
    std::memcpy(data->data(),
                static_cast<uint8_t*>(base_) + off + sizeof(ShmSlotHeader),
                h.frame_len);
    if (!primed_) {
      primed_ = true;
      last_seq_ = seq;  // 首帧只建立基线
    } else {
      skipped_ += seq - last_seq_ - 1;
      last_seq_ = seq;
    }
    pthread_mutex_unlock(m);
    return true;
  }
  return false;
}

uint64_t ShmVideoReader::dropped_frames() const {
  if (control_ == nullptr) {
    return 0;
  }
  return control_->dropped_frames.load();
}

uint64_t ShmVideoReader::write_frames() const {
  if (control_ == nullptr) {
    return 0;
  }
  return control_->write_frames.load();
}

#pragma GCC diagnostic pop
