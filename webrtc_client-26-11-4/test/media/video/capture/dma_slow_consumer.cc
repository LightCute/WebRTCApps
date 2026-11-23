// Slow DMA-BUF consumer used to exercise multi-reader slot ack.
//
//   ./dma_slow_consumer --socket /tmp/wc_gst_<pid>_<n>.dma \
//       --delay-ms 200 --duration 5
//
// It connects to the helper, receives the fd/ack handshake, then acks the
// latest sequence only after a delay, simulating a slow UI reader.

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

#include "media/gst_dma_ack.h"
#include "media/gst_dma_protocol.h"

using namespace webrtc_media;

int main(int argc, char** argv) {
  std::string socket_path;
  int delay_ms = 200;
  int duration = 5;
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    if (a == "--socket" && i + 1 < argc) socket_path = argv[++i];
    else if (a == "--delay-ms" && i + 1 < argc) delay_ms = std::atoi(argv[++i]);
    else if (a == "--duration" && i + 1 < argc) duration = std::atoi(argv[++i]);
  }
  if (socket_path.empty()) {
    std::fprintf(stderr, "usage: %s --socket PATH [--delay-ms 200]\n",
                 argv[0]);
    return 2;
  }

  int sock = socket(AF_UNIX, SOCK_STREAM, 0);
  struct sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  std::strncpy(addr.sun_path, socket_path.c_str(), sizeof(addr.sun_path) - 1);
  if (connect(sock, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) !=
      0) {
    std::perror("connect");
    return 1;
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
      hs.magic != kGstDmaMagic || hs.version != kGstDmaVersion) {
    std::fprintf(stderr, "bad handshake\n");
    return 1;
  }
  int fds[16];
  int num_fds = 0;
  for (struct cmsghdr* c = CMSG_FIRSTHDR(&mh); c; c = CMSG_NXTHDR(&mh, c)) {
    if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS) {
      num_fds = static_cast<int>((c->cmsg_len - CMSG_LEN(0)) / sizeof(int));
      std::memcpy(fds, CMSG_DATA(c), num_fds * sizeof(int));
    }
  }
  std::printf("slow consumer id=%u fds=%d ack=%s\n", hs.consumer_id, num_fds,
              hs.ack_name);
  std::fflush(stdout);

  const std::string ack_path = "/dev/shm/" + std::string(hs.ack_name);
  int ack_fd = open(ack_path.c_str(), O_RDWR);
  if (ack_fd < 0) {
    std::perror("open ack");
    return 1;
  }
  auto* ack = static_cast<DmaAckBlock*>(
      mmap(nullptr, sizeof(DmaAckBlock), PROT_READ | PROT_WRITE, MAP_SHARED,
           ack_fd, 0));
  if (ack == MAP_FAILED) {
    std::perror("mmap ack");
    return 1;
  }

  const auto end = std::chrono::steady_clock::now() +
                   std::chrono::seconds(duration);
  while (std::chrono::steady_clock::now() < end) {
    std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
    pthread_mutex_lock(&ack->mtx);
    const uint32_t seq = ack->latest_seq;
    pthread_mutex_unlock(&ack->mtx);
    DmaAck(ack, static_cast<int>(hs.consumer_id), seq);
    std::printf("slow consumer ack seq=%u\n", seq);
    std::fflush(stdout);
  }

  munmap(ack, sizeof(DmaAckBlock));
  close(ack_fd);
  close(sock);
  (void)fds;
  return 0;
}
