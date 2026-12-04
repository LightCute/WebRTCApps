#ifndef APPS_UI_COMMON_SHM_VIDEO_VIDEO_VIEW_H_
#define APPS_UI_COMMON_SHM_VIDEO_VIDEO_VIEW_H_

#include <QImage>
#include <QString>
#include <QWidget>

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

// 渲染器输入：紧凑 I420 或 NV12（Y 后跟 UV）。
// 数据用 shared_ptr 共享，避免每帧在 GUI 线程再拷贝。
struct VideoFrameData {
  enum class Format { kI420, kNV12 };
  Format format = Format::kI420;
  int width = 0;
  int height = 0;
  // 写端 ntp_time_ms；0 表示无时间戳。
  int64_t ntp_time_ms = 0;
  uint64_t write_time_ms = 0;  // 写端 CLOCK_MONOTONIC 毫秒
  uint64_t frame_id = 0;
  uint64_t decode_done_ms = 0;
  uint64_t recv_first_ms = 0;    // 首包到达（写端单调时钟）
  uint64_t recv_last_ms = 0;     // 末包到达
  uint64_t decode_start_ms = 0;  // 解码开始
  uint64_t decode_finish_ms = 0; // 解码完成
  // I420: data = Y(w*h) + U(cw*ch) + V(cw*ch)，stride_y=w, stride_u/v=cw。
  // NV12: data = Y(w*h) + UV(cw*ch*2)，stride_y=w, stride_u=w。
  std::shared_ptr<const std::vector<uint8_t>> data;

  // 可选零拷贝路径：直接指向 DMA-BUF mmap（或 SHM 内部缓冲）。
  // GL 上传完成后必须调用 release()（用于 DmaAck）；若控件决定丢弃该帧，
  // 也要调用 release()，否则 producer 会一直等 ack。
  const uint8_t* planes[3] = {nullptr, nullptr, nullptr};
  int strides[3] = {0, 0, 0};
  // 可选 DMA-BUF fd（同一 buffer 的各平面，-1 表示无）。有效期内可用 EGL 导入。
  int dma_fds[3] = {-1, -1, -1};
  int plane_offsets[3] = {0, 0, 0};  // dma_fds 内的平面偏移
  std::function<void()> release;
};

// 视频渲染控件接口：GPU（VideoGLWidget）与软件（VideoWidget）两套实现。
class VideoView {
 public:
  virtual ~VideoView() = default;
  virtual QWidget* asWidget() = 0;

  virtual void setFrame(const QImage& frame) = 0;
  virtual void setFrameData(const VideoFrameData& frame) = 0;
  virtual void setStats(int width, int height, double source_fps,
                        double display_fps, uint64_t skipped, uint64_t drops,
                        uint64_t frames) = 0;
  virtual void setStale(bool stale, int stale_ms) = 0;
  virtual void setCompact(bool compact) = 0;
  virtual void setWaitingText(const QString& text) = 0;
  virtual void setNoSignalText(const QString& text) = 0;
};

#endif  // APPS_UI_COMMON_SHM_VIDEO_VIDEO_VIEW_H_
