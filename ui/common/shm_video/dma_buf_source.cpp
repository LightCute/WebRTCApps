#include "dma_buf_source.h"

#include <fcntl.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <thread>
#include <cstring>

#include <libyuv/convert.h>

#include "media/gst_dma_ack.h"
#include "media/gst_dma_protocol.h"

using namespace webrtc_media;

namespace {
int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
}  // namespace

DmaBufSource::DmaBufSource(QObject* parent) : QThread(parent) {}

DmaBufSource::~DmaBufSource() {
  Stop();
}

void DmaBufSource::Start(const QString& dma_socket) {
  if (running_) return;
  socket_path_ = dma_socket;
  running_ = true;
  QThread::start();
}

void DmaBufSource::Stop() {
  running_ = false;
  cv_.notify_all();
  if (isRunning()) wait(3000);
  Close();
}

bool DmaBufSource::Open(const QString& socket_path) {
  int sock = socket(AF_UNIX, SOCK_STREAM, 0);
  if (sock < 0) return false;
  struct sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  std::strncpy(addr.sun_path, socket_path.toUtf8().constData(),
               sizeof(addr.sun_path) - 1);
  bool connected = false;
  for (int i = 0; i < 50; ++i) {
    if (::connect(sock, reinterpret_cast<struct sockaddr*>(&addr),
                sizeof(addr)) == 0) {
      connected = true;
      break;
    }
    if (!running_) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  if (!connected) {
    close(sock);
    return false;
  }

  GstDmaHandshake hs{};
  struct iovec iov{};
  iov.iov_base = &hs;
  iov.iov_len = sizeof(hs);
  char cbuf[CMSG_SPACE(sizeof(int) * 16)] = {};
  struct msghdr mh{};
  mh.msg_iov = &iov;
  mh.msg_iovlen = 1;
  mh.msg_control = cbuf;
  mh.msg_controllen = sizeof(cbuf);
  if (recvmsg(sock, &mh, 0) != static_cast<ssize_t>(sizeof(hs)) ||
      hs.magic != kGstDmaMagic || hs.version != kGstDmaVersion ||
      hs.ack_name[0] == '\0') {
    close(sock);
    return false;
  }
  consumer_id_ = static_cast<int>(hs.consumer_id);
  slots_ = hs.slot_count;
  width_ = hs.width;
  height_ = hs.height;
  stride_ = hs.stride;
  frame_size_ = hs.frame_size;
  if (slots_ == 0 || slots_ > 16 || frame_size_ == 0 ||
      stride_ * height_ * 3 / 2 > frame_size_) {
    close(sock);
    return false;
  }

  for (struct cmsghdr* c = CMSG_FIRSTHDR(&mh); c; c = CMSG_NXTHDR(&mh, c)) {
    if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS) {
      const int n = static_cast<int>((c->cmsg_len - CMSG_LEN(0)) / sizeof(int));
      const int* got = reinterpret_cast<const int*>(CMSG_DATA(c));
      for (int i = 0; i < n; ++i) fds_.push_back(got[i]);
    }
  }
  if (fds_.size() != slots_) {
    close(sock);
    return false;
  }
  for (int fd : fds_) {
    void* p = mmap(nullptr, frame_size_, PROT_READ, MAP_SHARED, fd, 0);
    maps_.push_back(p == MAP_FAILED ? nullptr : p);
  }

  const std::string ack_path = "/dev/shm/" + std::string(hs.ack_name);
  ack_fd_ = open(ack_path.c_str(), O_RDWR);
  if (ack_fd_ < 0) {
    close(sock);
    return false;
  }
  ack_ = static_cast<DmaAckBlock*>(
      mmap(nullptr, sizeof(DmaAckBlock), PROT_READ | PROT_WRITE, MAP_SHARED,
           ack_fd_, 0));
  if (ack_ == MAP_FAILED) {
    ack_ = nullptr;
    close(sock);
    return false;
  }
  sock_fd_ = sock;
  // DmaLatestSeq 内部处理 robust mutex 的 EOWNERDEAD：producer 崩溃时
  // 不会把 reader 永远卡在锁上。
  last_seq_ = DmaLatestSeq(ack_);
  fprintf(stderr, "DmaBufSource: consumer=%d slots=%u %ux%u stride=%u\n",
          consumer_id_, slots_, width_, height_, stride_);
  return true;
}

void DmaBufSource::Close() {
  if (ack_ && consumer_id_ >= 0) {
    UnregisterDmaConsumer(ack_, consumer_id_);
  }
  if (ack_) {
    munmap(ack_, sizeof(DmaAckBlock));
    ack_ = nullptr;
  }
  if (ack_fd_ >= 0) {
    close(ack_fd_);
    ack_fd_ = -1;
  }
  for (size_t i = 0; i < maps_.size(); ++i) {
    if (maps_[i]) munmap(maps_[i], frame_size_);
  }
  maps_.clear();
  for (int fd : fds_) close(fd);
  fds_.clear();
  if (sock_fd_ >= 0) {
    close(sock_fd_);
    sock_fd_ = -1;
  }
  consumer_id_ = -1;
}

void DmaBufSource::run() {
  int backoff_ms = 200;
  while (running_) {
    Close();
    if (!Open(socket_path_)) {
      if (!running_) break;
      {
        std::lock_guard<std::mutex> lock(mutex_);
        stats_.connected = false;
      }
      fprintf(stderr, "DmaBufSource: connect %s failed, retry in %dms\n",
              socket_path_.toUtf8().constData(), backoff_ms);
      std::this_thread::sleep_for(std::chrono::milliseconds(backoff_ms));
      backoff_ms = std::min(backoff_ms * 2, 2000);
      continue;
    }
    backoff_ms = 200;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      stats_.connected = true;
      stats_.width = static_cast<int>(width_);
      stats_.height = static_cast<int>(height_);
    }
    ReadFrames();
    Close();
    {
      std::lock_guard<std::mutex> lock(mutex_);
      stats_.connected = false;
    }
    if (!running_) break;
    fprintf(stderr, "DmaBufSource: producer disconnected, reconnecting\n");
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
  }
  Close();
  running_ = false;
}

void DmaBufSource::ReadFrames() {
  std::vector<uint8_t> argb(static_cast<size_t>(width_) * height_ * 4);
  const int uv_stride = stride_ / 2;
  while (running_) {
    // 先查 producer 存活：helper 退出时 recv 返回 0，交给外层重连。
    {
      char dummy;
      const ssize_t n =
          recv(sock_fd_, &dummy, 1, MSG_PEEK | MSG_DONTWAIT);
      if (n == 0) {
        fprintf(stderr, "DmaBufSource: producer disconnected\n");
        break;
      }
    }
    // 不用 pthread_cond_timedwait；直接轮询最新序号，配合 recv 探活。
    const uint32_t seq = DmaLatestSeq(ack_);
    if (seq <= last_seq_) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
      continue;
    }
    last_seq_ = seq;

    const uint32_t frame_index = seq / 2 - 1;
    const uint32_t slot = frame_index % slots_;
    if (slot >= maps_.size() || !maps_[slot]) continue;
    const uint8_t* y = static_cast<const uint8_t*>(maps_[slot]);
    const uint8_t* u = y + static_cast<size_t>(stride_) * height_;
    const uint8_t* v = u + static_cast<size_t>(uv_stride) * (height_ / 2);
    libyuv::I420ToARGB(y, stride_, u, uv_stride, v, uv_stride, argb.data(),
                       width_ * 4, width_, height_);

    QImage image(argb.data(), width_, height_, width_ * 4,
                 QImage::Format_ARGB32);
    {
      std::lock_guard<std::mutex> lock(mutex_);
      latest_ = image.copy();
      has_new_ = true;
      received_++;
      const int64_t now = NowMs();
      if (fps_window_ms_ == 0) fps_window_ms_ = now;
      fps_window_frames_++;
      if (now - fps_window_ms_ >= 1000) {
        stats_.source_fps =
            fps_window_frames_ * 1000.0 / (now - fps_window_ms_);
        fps_window_ms_ = now;
        fps_window_frames_ = 0;
      }
      last_frame_ms_ = now;
      stats_.width = width_;
      stats_.height = height_;
    }
    cv_.notify_all();
    DmaAck(ack_, consumer_id_, seq);
  }
}

bool DmaBufSource::TakeLatest(QImage* image, Stats* stats) {
  std::lock_guard<std::mutex> lock(mutex_);
  const bool got = has_new_ && image != nullptr;
  if (got) {
    *image = latest_;
    has_new_ = false;
    displayed_++;
    stats_.displayed_frames = displayed_;
  }
  // 即使没有新帧也要给出最新状态（UI 用来显示“重连中/无信号”）。
  stats_.stale = !stats_.connected ||
                 (last_frame_ms_ > 0 && NowMs() - last_frame_ms_ > 1000);
  stats_.stale_ms = last_frame_ms_ > 0
                        ? static_cast<int>(NowMs() - last_frame_ms_)
                        : 0;
  if (stats) *stats = stats_;
  return got;
}
