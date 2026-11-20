#ifndef APPS_UI_QT_SHM_VIEWER_SHM_VIDEO_READER_H_
#define APPS_UI_QT_SHM_VIEWER_SHM_VIDEO_READER_H_

#include <cstdint>
#include <string>
#include <vector>

#include "media/shm_video_common.h"

// 读取后端写入的 POSIX SHM 视频广播环（ABI v2，latest-frame 语义）。
// 多个 viewer 进程可以同时读同一段，各自本地记录游标，落后就跳帧。
class ShmVideoReader {
 public:
  ShmVideoReader() = default;
  ~ShmVideoReader();

  ShmVideoReader(const ShmVideoReader&) = delete;
  ShmVideoReader& operator=(const ShmVideoReader&) = delete;

  bool Open(const std::string& name);
  void Close();
  bool opened() const { return control_ != nullptr; }

  // 最多等 timeout_ms 读一帧；总是取最新帧，落后跳过。超时/关闭返回 false。
  bool ReadFrame(webrtc_media::ShmFrameHeader* head,
                 std::vector<uint8_t>* data, int timeout_ms);

  uint64_t dropped_frames() const;                       // 写端累计丢帧
  uint64_t write_frames() const;                         // 写端累计写入帧数
  uint64_t skipped_frames() const { return skipped_; }   // 本读者跳过
  const std::string& name() const { return name_; }

 private:
  int fd_ = -1;
  void* base_ = nullptr;
  size_t mapped_size_ = 0;
  webrtc_media::ShmControl* control_ = nullptr;
  std::string name_;
  uint64_t last_seq_ = 0;  // 本地：最近一次交付/计入的帧序号
  bool primed_ = false;
  uint64_t skipped_ = 0;
};

#endif  // APPS_UI_QT_SHM_VIEWER_SHM_VIDEO_READER_H_
