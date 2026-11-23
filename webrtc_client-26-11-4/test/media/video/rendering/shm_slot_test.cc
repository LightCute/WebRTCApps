// shm_slot_test — 验证 SHM 槽容量能容纳大分辨率帧（2592×1944 I420）。
// ABI v3：4 槽 × 8MB；本测试直接写一帧 7.2MB，再 mmap 控制块校验。
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunsafe-buffer-usage"
#pragma clang diagnostic ignored "-Wunsafe-buffer-usage"

#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

#include "media/shm_video_common.h"
#include "media/shm_video_writer.h"

using namespace webrtc_media;

namespace {

int Fail(const char* msg) {
  std::fprintf(stderr, "FAIL: %s\n", msg);
  return 1;
}

}  // namespace

int main(int argc, char* argv[]) {
  const int width = argc > 1 ? std::atoi(argv[1]) : 2592;
  const int height = argc > 2 ? std::atoi(argv[2]) : 1944;
  const size_t frame_len =
      static_cast<size_t>(width) * height * 3 / 2;

  ShmVideoChannel channel;
  if (!channel.Start("/wc_slot_test")) {
    return Fail("channel.Start");
  }
  if (channel.slot_data_bytes() < frame_len) {
    std::fprintf(stderr, "FAIL: slot_data_bytes=%u < frame_len=%zu\n",
                 channel.slot_data_bytes(), frame_len);
    return 1;
  }
  channel.StartWriting();

  std::vector<uint8_t> data(frame_len, 0x42);
  ShmFrameHeader head{};
  head.frame_len = static_cast<uint32_t>(frame_len);
  head.width = static_cast<uint16_t>(width);
  head.height = static_cast<uint16_t>(height);
  head.format = static_cast<uint8_t>(ShmPixelFormat::kI420);
  for (int i = 0; i < 3; ++i) {
    channel.SubmitFrame(head, data);
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
  }

  int fd = shm_open("/wc_slot_test", O_RDONLY, 0);
  if (fd < 0) return Fail("shm_open");
  const size_t map_size =
      ShmTotalSize(channel.slot_data_bytes(), channel.slot_count());
  void* base = mmap(nullptr, map_size, PROT_READ, MAP_SHARED, fd, 0);
  if (base == MAP_FAILED) return Fail("mmap");
  auto* ctl = static_cast<const ShmControl*>(base);

  // 等 writer 线程把三帧写完（最多 2s）。
  uint64_t written = 0;
  for (int i = 0; i < 100; ++i) {
    written = ctl->write_frames.load(std::memory_order_acquire);
    if (written >= 3) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  if (written < 3) {
    std::fprintf(stderr, "FAIL: write_frames=%llu\n",
                 static_cast<unsigned long long>(written));
    return 1;
  }
  if (ctl->dropped_frames.load(std::memory_order_acquire) != 0) {
    std::fprintf(stderr, "FAIL: dropped_frames=%llu\n",
                 static_cast<unsigned long long>(
                     ctl->dropped_frames.load(std::memory_order_acquire)));
    return 1;
  }

  const uint64_t seq = ctl->latest_seq.load(std::memory_order_acquire);
  const uint32_t slot = ctl->latest_slot.load(std::memory_order_acquire);
  if (seq == 0 || slot >= ctl->slot_count) return Fail("latest slot");
  const size_t off =
      ShmSlotOffset(ctl->control_size, ctl->slot_data_bytes, slot);
  const auto* sh = reinterpret_cast<const ShmSlotHeader*>(
      static_cast<const uint8_t*>(base) + off);
  const auto* payload =
      static_cast<const uint8_t*>(base) + off + sizeof(ShmSlotHeader);
  if (sh->head.frame_len != frame_len || sh->head.width != width ||
      sh->head.height != height) {
    std::fprintf(stderr, "FAIL: header %ux%u len=%u\n", sh->head.width,
                 sh->head.height, sh->head.frame_len);
    return 1;
  }
  // 抽查首/中/尾，确认写的是我们的数据而不是别的槽。
  if (payload[0] != 0x42 || payload[frame_len / 2] != 0x42 ||
      payload[frame_len - 1] != 0x42) {
    return Fail("payload content");
  }

  std::printf(
      "PASS slot_data_bytes=%u slots=%u frame_len=%zu write_frames=%llu "
      "dropped=0\n",
      ctl->slot_data_bytes, ctl->slot_count, frame_len,
      static_cast<unsigned long long>(written));
  munmap(base, map_size);
  close(fd);
  // 让 writer 线程干净退出（析构里 Destroy）。
  return 0;
}
