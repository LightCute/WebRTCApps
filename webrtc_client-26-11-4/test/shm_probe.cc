// shm_probe — 读取 SHM 视频环，输出 JSON 统计（测试用，不依赖 Qt/WebRTC）。
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunsafe-buffer-usage"
#pragma clang diagnostic ignored "-Wunsafe-buffer-usage"

#include <fcntl.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

#include "media/shm_video_common.h"

using namespace webrtc_media;

namespace {

std::string ParseArg(int argc, char* argv[], const char* name,
                     const std::string& def) {
  const std::string prefix = std::string("--") + name + "=";
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (a.rfind(prefix, 0) == 0) return a.substr(prefix.size());
    if (a == std::string("--") + name && i + 1 < argc) return argv[i + 1];
  }
  return def;
}

void PrintJson(int frames, int width, int height, double fps, uint64_t drops,
               uint64_t first_ntp, uint64_t last_ntp, uint64_t checksum,
               int format, uint32_t slot_size, uint32_t slots) {
  std::printf(
      "{\"frames\":%d,\"width\":%d,\"height\":%d,\"fps\":%.2f,"
      "\"drops\":%llu,\"first_ntp\":%llu,\"last_ntp\":%llu,"
      "\"checksum\":%llu,\"format\":%d,\"slot_size\":%u,\"slots\":%u}\n",
      frames, width, height, fps,
      static_cast<unsigned long long>(drops),
      static_cast<unsigned long long>(first_ntp),
      static_cast<unsigned long long>(last_ntp),
      static_cast<unsigned long long>(checksum), format, slot_size, slots);
}

}  // namespace

int main(int argc, char* argv[]) {
  const std::string name = ParseArg(argc, argv, "shm-name", "");
  const int want = std::atoi(ParseArg(argc, argv, "frames", "30").c_str());
  const double timeout_s =
      std::atof(ParseArg(argc, argv, "timeout", "10").c_str());
  const int slow_ms = std::atoi(ParseArg(argc, argv, "slow-ms", "0").c_str());
  if (name.empty()) {
    std::fprintf(stderr, "usage: shm_probe --shm-name /wc_video_remote_x "
                         "[--frames N] [--timeout S] [--slow-ms MS]\n");
    return 2;
  }
  const std::string path =
      (name[0] == '/') ? ("/dev/shm" + name) : ("/dev/shm/" + name);

  int fd = open(path.c_str(), O_RDWR);
  if (fd < 0) {
    std::fprintf(stderr, "shm_probe: open %s failed: %s\n", path.c_str(),
                 std::strerror(errno));
    return 3;
  }
  struct stat st{};
  if (fstat(fd, &st) != 0 || st.st_size <= 0) {
    std::fprintf(stderr, "shm_probe: fstat failed\n");
    close(fd);
    return 3;
  }
  void* base = mmap(nullptr, static_cast<size_t>(st.st_size),
                    PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  if (base == MAP_FAILED) {
    std::fprintf(stderr, "shm_probe: mmap failed\n");
    close(fd);
    return 3;
  }
  auto* ctl = static_cast<ShmControl*>(base);
  if (ctl->magic != kShmMagic || ctl->version != kShmVersion) {
    std::fprintf(stderr, "shm_probe: bad magic/version\n");
    munmap(base, static_cast<size_t>(st.st_size));
    close(fd);
    return 4;
  }
  const uint32_t control_size = ctl->control_size;
  const uint32_t slot_data_bytes = ctl->slot_data_bytes;
  const uint32_t slot_count = ctl->slot_count;
  if (control_size != sizeof(ShmControl) || slot_count == 0 ||
      slot_data_bytes == 0) {
    std::fprintf(stderr, "shm_probe: bad layout\n");
    munmap(base, static_cast<size_t>(st.st_size));
    close(fd);
    return 4;
  }

  const auto start = std::chrono::steady_clock::now();
  const auto deadline = start + std::chrono::milliseconds(
                                    static_cast<int64_t>(timeout_s * 1000));
  int frames = 0;
  int width = 0;
  int height = 0;
  int format = -1;
  uint64_t first_ntp = 0;
  uint64_t last_ntp = 0;
  uint64_t checksum = 0;

  while (frames < want && std::chrono::steady_clock::now() < deadline) {
    pthread_mutex_lock(&ctl->mutex);
    while (ctl->frame_count.load() == 0 &&
           std::chrono::steady_clock::now() < deadline) {
      struct timespec ts;
      clock_gettime(CLOCK_REALTIME, &ts);
      ts.tv_nsec += 100 * 1000 * 1000;
      if (ts.tv_nsec >= 1000000000) {
        ts.tv_sec += 1;
        ts.tv_nsec -= 1000000000;
      }
      pthread_cond_timedwait(&ctl->can_read, &ctl->mutex, &ts);
    }
    if (ctl->frame_count.load() == 0) {
      pthread_mutex_unlock(&ctl->mutex);
      break;
    }
    const uint32_t index = ctl->read_index.load();
    const size_t offset = ShmSlotOffset(control_size, slot_data_bytes, index);
    auto* head = reinterpret_cast<ShmFrameHeader*>(
        static_cast<uint8_t*>(base) + offset);
    const uint8_t* data = static_cast<uint8_t*>(base) + offset +
                          sizeof(ShmFrameHeader);
    const uint32_t frame_len = head->frame_len;
    if (frame_len > slot_data_bytes || head->width == 0 ||
        head->height == 0) {
      std::fprintf(stderr, "shm_probe: bad frame header\n");
      ctl->read_index.store((index + 1) % slot_count);
      ctl->frame_count.fetch_sub(1);
      ctl->read_frames.fetch_add(1);
      pthread_cond_signal(&ctl->can_write);
      pthread_mutex_unlock(&ctl->mutex);
      continue;
    }
    width = head->width;
    height = head->height;
    format = head->format;
    if (frames == 0) {
      first_ntp = head->ntp_time_ms;
      // 粗略内容校验：对 luma 每 16 字节求和，非全黑则 > 0。
      const size_t y_size = static_cast<size_t>(width) * height;
      for (size_t i = 0; i < y_size; i += 16) checksum += data[i];
    }
    last_ntp = head->ntp_time_ms;
    frames++;

    ctl->read_index.store((index + 1) % slot_count);
    ctl->frame_count.fetch_sub(1);
    ctl->read_frames.fetch_add(1);
    pthread_cond_signal(&ctl->can_write);
    pthread_mutex_unlock(&ctl->mutex);

    if (slow_ms > 0) {
      std::this_thread::sleep_for(std::chrono::milliseconds(slow_ms));
    }
  }

  const double elapsed =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
          .count();
  const double fps = elapsed > 0 ? frames / elapsed : 0.0;
  const uint64_t drops = ctl->dropped_frames.load();

  PrintJson(frames, width, height, fps, drops, first_ntp, last_ntp, checksum,
            format, slot_data_bytes, slot_count);

  munmap(base, static_cast<size_t>(st.st_size));
  close(fd);
  return frames > 0 ? 0 : 5;
}

#pragma GCC diagnostic pop
