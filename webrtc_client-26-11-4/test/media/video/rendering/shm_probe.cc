// shm_probe — 读取 SHM 视频广播环，输出 JSON 统计（测试用，不依赖 Qt/WebRTC）。
// ABI v2：单写者多读者、最新帧语义；读者只读共享内存，本地记录游标。
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunsafe-buffer-usage"
#pragma clang diagnostic ignored "-Wunsafe-buffer-usage"

#include <fcntl.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

#include "media/shm_video_common.h"

using namespace webrtc_media;

namespace {

constexpr auto kPollInterval = std::chrono::milliseconds(1);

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

void PrintJson(int frames, int width, int height, double fps, double max_gap_ms,
               uint64_t drops, uint64_t skipped, uint64_t first_ntp,
               uint64_t last_ntp, uint64_t checksum, int format,
               uint32_t slot_size, uint32_t slots, uint64_t first_seq,
               uint64_t last_seq, uint64_t write_frames,
               uint32_t frame_len) {
  std::printf(
      "{\"frames\":%d,\"width\":%d,\"height\":%d,\"fps\":%.2f,"
      "\"max_gap_ms\":%.2f,\"drops\":%llu,\"skipped\":%llu,"
      "\"first_ntp\":%llu,\"last_ntp\":%llu,\"checksum\":%llu,"
      "\"format\":%d,\"slot_size\":%u,\"slots\":%u,\"first_seq\":%llu,"
      "\"last_seq\":%llu,\"write_frames\":%llu,\"frame_len\":%u}\n",
      frames, width, height, fps, max_gap_ms,
      static_cast<unsigned long long>(drops),
      static_cast<unsigned long long>(skipped),
      static_cast<unsigned long long>(first_ntp),
      static_cast<unsigned long long>(last_ntp),
      static_cast<unsigned long long>(checksum), format, slot_size, slots,
      static_cast<unsigned long long>(first_seq),
      static_cast<unsigned long long>(last_seq),
      static_cast<unsigned long long>(write_frames), frame_len);
}

}  // namespace

int main(int argc, char* argv[]) {
  const std::string name = ParseArg(argc, argv, "shm-name", "");
  const int want = std::atoi(ParseArg(argc, argv, "frames", "30").c_str());
  const double timeout_s =
      std::atof(ParseArg(argc, argv, "timeout", "10").c_str());
  const int slow_ms = std::atoi(ParseArg(argc, argv, "slow-ms", "0").c_str());
  const int hold_ms = std::atoi(ParseArg(argc, argv, "hold-ms", "0").c_str());
  const int kill_hold_ms =
      std::atoi(ParseArg(argc, argv, "kill-hold-ms", "0").c_str());
  if (name.empty()) {
    std::fprintf(stderr, "usage: shm_probe --shm-name /wc_video_remote_x "
                         "[--frames N] [--timeout S] [--slow-ms MS] "
                         "[--hold-ms MS] [--kill-hold-ms MS]\n");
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
      slot_data_bytes == 0 || ctl->slot_header_size != sizeof(ShmSlotHeader)) {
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
  uint32_t frame_len_out = 0;
  uint64_t first_ntp = 0;
  uint64_t last_ntp = 0;
  uint64_t checksum = 0;
  uint64_t first_seq = 0;
  uint64_t last_seq_out = 0;
  uint64_t last_seq = 0;  // 本地：最近一次交付/计入的帧序号
  bool primed = false;
  uint64_t skipped = 0;
  std::chrono::steady_clock::time_point last_delivery{};
  double max_gap_ms = 0.0;

  while (frames < want && std::chrono::steady_clock::now() < deadline) {
    const uint64_t seq = ctl->latest_seq.load(std::memory_order_acquire);
    if (seq == 0 || seq == last_seq) {
      std::this_thread::sleep_for(kPollInterval);
      continue;
    }
    const uint32_t slot = ctl->latest_slot.load(std::memory_order_acquire);
    if (slot >= slot_count) {
      std::this_thread::sleep_for(kPollInterval);
      continue;
    }

    pthread_mutex_t* m = &ctl->slot_mutexes[slot];
    int rc = pthread_mutex_trylock(m);
    if (rc == EOWNERDEAD) {
      // 上个读者/写者崩溃；恢复后跳过该槽，等下一帧。
      pthread_mutex_consistent(m);
      pthread_mutex_unlock(m);
      std::this_thread::sleep_for(kPollInterval);
      continue;
    }
    if (rc != 0) {  // EBUSY：写端正写该槽或有读者在拷贝
      std::this_thread::sleep_for(kPollInterval);
      continue;
    }

    const size_t off = ShmSlotOffset(control_size, slot_data_bytes, slot);
    auto* sh =
        reinterpret_cast<ShmSlotHeader*>(static_cast<uint8_t*>(base) + off);
    const uint64_t slot_seq = sh->seq.load(std::memory_order_acquire);
    if (slot_seq != seq) {
      // 读 latest_seq/latest_slot 之间被写端覆盖了，重试最新序号。
      pthread_mutex_unlock(m);
      std::this_thread::sleep_for(kPollInterval);
      continue;
    }
    const ShmFrameHeader head = sh->head;
    if (head.frame_len > slot_data_bytes || head.width == 0 ||
        head.height == 0) {
      pthread_mutex_unlock(m);
      if (!primed) {
        primed = true;
        last_seq = seq;
      } else {
        skipped += seq - last_seq;  // 坏帧计入跳过，避免反复重试
        last_seq = seq;
      }
      std::this_thread::sleep_for(kPollInterval);
      continue;
    }

    const uint8_t* data =
        static_cast<uint8_t*>(base) + off + sizeof(ShmSlotHeader);
    if (frames == 0) {
      first_ntp = head.ntp_time_ms;
      frame_len_out = head.frame_len;
      // 粗略内容校验：对 luma 每 16 字节求和，非全黑则 > 0。
      const size_t y_size = static_cast<size_t>(head.width) * head.height;
      for (size_t i = 0; i < y_size; i += 16) checksum += data[i];
    }
    width = head.width;
    height = head.height;
    format = head.format;
    last_ntp = head.ntp_time_ms;
    const auto delivered_at = std::chrono::steady_clock::now();
    if (frames > 0) {
      const double gap = std::chrono::duration<double, std::milli>(
                             delivered_at - last_delivery).count();
      if (gap > max_gap_ms) max_gap_ms = gap;
    }
    last_delivery = delivered_at;
    if (frames == 0) first_seq = seq;
    last_seq_out = seq;
    frames++;

    if (!primed) {
      primed = true;
      last_seq = seq;  // 首帧只建立基线，不产生跳帧
    } else {
      skipped += seq - last_seq - 1;
      last_seq = seq;
    }

    // 测试钩子：持槽锁模拟卡住读者；或在持锁状态下自杀以验证 robust mutex。
    if (kill_hold_ms > 0) {
      std::printf("{\"holding\":true,\"seq\":%llu}\n",
                  static_cast<unsigned long long>(seq));
      std::fflush(stdout);
      std::this_thread::sleep_for(std::chrono::milliseconds(kill_hold_ms));
      raise(SIGKILL);
    } else if (hold_ms > 0) {
      std::this_thread::sleep_for(std::chrono::milliseconds(hold_ms));
    }
    pthread_mutex_unlock(m);

    if (slow_ms > 0) {
      std::this_thread::sleep_for(std::chrono::milliseconds(slow_ms));
    }
  }

  const double elapsed =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
          .count();
  const double fps = elapsed > 0 ? frames / elapsed : 0.0;
  const uint64_t drops = ctl->dropped_frames.load();
  const uint64_t write_frames = ctl->write_frames.load();

  PrintJson(frames, width, height, fps, max_gap_ms, drops, skipped, first_ntp,
            last_ntp, checksum, format, slot_data_bytes, slot_count, first_seq,
            last_seq_out, write_frames, frame_len_out);

  munmap(base, static_cast<size_t>(st.st_size));
  close(fd);
  return frames > 0 ? 0 : 5;
}

#pragma GCC diagnostic pop
