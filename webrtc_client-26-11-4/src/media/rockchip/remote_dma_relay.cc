// RemoteDmaRelay：解码 NV12 → daemon DMA 池 → UI fd 零拷贝（方案 A）。
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunsafe-buffer-usage"
#pragma clang diagnostic ignored "-Wunsafe-buffer-usage"

#include "media/rockchip/remote_dma_relay.h"

#include <fcntl.h>
#include <poll.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <vector>

#include "media/gst_dma_protocol.h"
#include "rtc_base/logging.h"

namespace webrtc_media {
namespace {

constexpr int kRelaySlots = DmaBufPool::kNumSlots;

int SendHandshake(int client, const GstDmaHandshake& hs, const int* fds,
                  int n) {
  struct iovec iov{};
  iov.iov_base = const_cast<GstDmaHandshake*>(&hs);
  iov.iov_len = sizeof(hs);
  char cbuf[CMSG_SPACE(sizeof(int) * kRelaySlots)] = {};
  struct msghdr mh{};
  mh.msg_iov = &iov;
  mh.msg_iovlen = 1;
  mh.msg_control = cbuf;
  mh.msg_controllen = CMSG_SPACE(sizeof(int) * n);
  struct cmsghdr* c = CMSG_FIRSTHDR(&mh);
  c->cmsg_level = SOL_SOCKET;
  c->cmsg_type = SCM_RIGHTS;
  c->cmsg_len = CMSG_LEN(sizeof(int) * n);
  std::memcpy(CMSG_DATA(c), fds, sizeof(int) * n);
  return sendmsg(client, &mh, 0) == static_cast<ssize_t>(sizeof(hs)) ? 0 : -1;
}

}  // namespace

RemoteDmaRelay* RemoteDmaRelay::Instance() {
  static RemoteDmaRelay* relay = new RemoteDmaRelay();
  return relay;
}

RemoteDmaRelay::RemoteDmaRelay() = default;

RemoteDmaRelay::~RemoteDmaRelay() {
  stop_ = true;
  if (thread_.joinable()) thread_.join();
  if (listen_fd_ >= 0) close(listen_fd_);
  if (ack_) munmap(ack_, sizeof(DmaAckBlock));
  if (ack_fd_ >= 0) close(ack_fd_);
}

bool RemoteDmaRelay::EnsureStarted(int width, int height) {
  if (started_) {
    return width_ == width && height_ == height;
  }
  width_ = width;
  height_ = height;
  frame_size_ = static_cast<size_t>(width) * height * 3 / 2;
  if (pool_.Allocate(frame_size_) != 0) {
    RTC_LOG(LS_ERROR) << "RemoteDmaRelay: pool allocate failed";
    return false;
  }
  const int pid = static_cast<int>(getpid());
  ack_path_ = "wc_remote_dma_" + std::to_string(pid) + ".ack";
  shm_unlink(("/" + ack_path_).c_str());
  const std::string shm = "/dev/shm/" + ack_path_;
  ack_fd_ = open(shm.c_str(), O_CREAT | O_RDWR, 0666);
  if (ack_fd_ < 0 ||
      ftruncate(ack_fd_, sizeof(DmaAckBlock)) != 0) {
    RTC_LOG(LS_ERROR) << "RemoteDmaRelay: ack shm failed";
    return false;
  }
  ack_ = static_cast<DmaAckBlock*>(
      mmap(nullptr, sizeof(DmaAckBlock), PROT_READ | PROT_WRITE, MAP_SHARED,
           ack_fd_, 0));
  if (ack_ == MAP_FAILED || !InitDmaAck(ack_)) {
    ack_ = nullptr;
    RTC_LOG(LS_ERROR) << "RemoteDmaRelay: ack mmap/init failed";
    return false;
  }
  socket_path_ = "/tmp/wc_remote_" + std::to_string(pid) + ".dma";
  unlink(socket_path_.c_str());
  listen_fd_ = socket(AF_UNIX, SOCK_STREAM, 0);
  struct sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  std::strncpy(addr.sun_path, socket_path_.c_str(), sizeof(addr.sun_path) - 1);
  if (listen_fd_ < 0 ||
      bind(listen_fd_, reinterpret_cast<struct sockaddr*>(&addr),
           sizeof(addr)) != 0 ||
      listen(listen_fd_, 4) != 0) {
    RTC_LOG(LS_ERROR) << "RemoteDmaRelay: socket failed: "
                      << std::strerror(errno);
    return false;
  }
  stop_ = false;
  thread_ = std::thread(&RemoteDmaRelay::ServerLoop, this);
  started_ = true;
  RTC_LOG(LS_INFO) << "RemoteDmaRelay: " << socket_path_ << " " << width
                   << "x" << height;
  return true;
}

bool RemoteDmaRelay::Publish(const uint8_t* y, int stride_y, const uint8_t* uv,
                             int stride_uv, int width, int height) {
  if (!EnsureStarted(width, height)) {
    return false;
  }
  const uint32_t slot = frame_index_ % kRelaySlots;
  if (!DmaCanWrite(ack_, static_cast<int>(slot))) {
    return false;  // 所有槽都还没被 consumer ack，丢帧
  }
  auto* dst = static_cast<uint8_t*>(pool_.GetPtr(slot));
  if (dst == nullptr) return false;
  uint8_t* d = dst;
  for (int row = 0; row < height; ++row) {
    std::memcpy(d, y + static_cast<size_t>(row) * stride_y, width);
    d += width;
  }
  for (int row = 0; row < (height + 1) / 2; ++row) {
    std::memcpy(d, uv + static_cast<size_t>(row) * stride_uv, width);
    d += width;
  }
  ++frame_index_;
  DmaFinishWrite(ack_, static_cast<int>(slot),
                 static_cast<uint32_t>(frame_index_ * 2));
  return true;
}

std::string RemoteDmaRelay::socket_path() const {
  return started_ ? socket_path_ : std::string();
}

void RemoteDmaRelay::ServerLoop() {
  std::vector<std::pair<int, int>> clients;  // fd, consumer_id
  while (!stop_) {
    struct pollfd pfd{};
    pfd.fd = listen_fd_;
    pfd.events = POLLIN;
    const int pr = poll(&pfd, 1, 200);
    if (pr > 0 && (pfd.revents & POLLIN)) {
      const int client = accept(listen_fd_, nullptr, nullptr);
      if (client >= 0) {
        const int cid = RegisterDmaConsumer(ack_);
        if (cid < 0) {
          close(client);
          continue;
        }
        GstDmaHandshake hs{};
        hs.magic = kGstDmaMagic;
        hs.version = kGstDmaVersion;
        hs.consumer_id = static_cast<uint32_t>(cid);
        hs.slot_count = kRelaySlots;
        hs.width = static_cast<uint32_t>(width_);
        hs.height = static_cast<uint32_t>(height_);
        hs.stride = static_cast<uint32_t>(width_);
        hs.frame_size = frame_size_;
        hs.format = 3;  // GstPixelFormat::kNV12DmaBuf
        std::strncpy(hs.ack_name, ack_path_.c_str(), sizeof(hs.ack_name) - 1);
        int fds[kRelaySlots];
        for (int i = 0; i < kRelaySlots; ++i) fds[i] = pool_.GetFd(i);
        if (SendHandshake(client, hs, fds, kRelaySlots) != 0) {
          UnregisterDmaConsumer(ack_, cid);
          close(client);
          continue;
        }
        RTC_LOG(LS_INFO) << "RemoteDmaRelay: consumer " << cid << " connected";
        clients.emplace_back(client, cid);
      }
    }
    for (size_t i = 0; i < clients.size();) {
      char dummy;
      const ssize_t n = recv(clients[i].first, &dummy, 1,
                             MSG_PEEK | MSG_DONTWAIT);
      if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) {
        UnregisterDmaConsumer(ack_, clients[i].second);
        close(clients[i].first);
        clients.erase(clients.begin() + i);
        continue;
      }
      ++i;
    }
  }
}

}  // namespace webrtc_media

#pragma GCC diagnostic pop
