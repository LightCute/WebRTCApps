#ifndef APPS_UI_COMMON_SHM_VIDEO_DMA_BUF_SOURCE_H_
#define APPS_UI_COMMON_SHM_VIDEO_DMA_BUF_SOURCE_H_

#include <QImage>
#include <QString>
#include <QThread>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <vector>

#include "media/gst_dma_ack.h"
#include "rate_meter.h"
#include "video_view.h"

// Direct DMA-BUF reader for the local helper stream. It is a second consumer
// of the same slots used by the WebRTC encoder.
class DmaBufSource : public QThread {
  Q_OBJECT
 public:
  struct Stats {
    int width = 0;
    int height = 0;
    double source_fps = 0.0;
    double display_fps = 0.0;
    uint64_t skipped = 0;
    uint64_t writer_drops = 0;
    uint64_t displayed_frames = 0;
    bool stale = false;
    int stale_ms = 0;
    bool connected = false;  // producer 在线（重连期间为 false）
  };

  explicit DmaBufSource(QObject* parent = nullptr);
  ~DmaBufSource() override;

  void Start(const QString& dma_socket);
  void Stop();
  bool TakeLatest(QImage* image, Stats* stats);
  // GPU 路径：直接交紧凑 I420/NV12 平面，跳过 libyuv。
  bool TakeLatestFrame(VideoFrameData* frame, Stats* stats);
  void SetRawOutput(bool on) { raw_output_ = on; }
  QString mode() const { return QStringLiteral("dmabuf"); }

 protected:
  void run() override;

 private:
  bool Open(const QString& socket_path);
  void Close();
  // 连接后的读循环；producer 断开或 Stop() 时返回。
  void ReadFrames();

  QString socket_path_;
  std::atomic<bool> running_{false};
  int sock_fd_ = -1;
  webrtc_media::DmaAckBlock* ack_ = nullptr;
  int ack_fd_ = -1;
  int consumer_id_ = -1;
  uint32_t slots_ = 0;
  uint32_t width_ = 0;
  uint32_t height_ = 0;
  uint32_t stride_ = 0;
  uint32_t ver_stride_ = 0;
  uint32_t format_ = 0;  // GstPixelFormat：3=NV12 DMA，0/4=I420 DMA
  size_t frame_size_ = 0;
  uint32_t last_seq_ = 0;
  std::vector<int> fds_;
  std::vector<void*> maps_;

  mutable std::mutex mutex_;
  std::condition_variable cv_;
  QImage latest_;
  VideoFrameData latest_frame_;
  bool has_new_ = false;
  bool latest_is_raw_ = false;
  std::atomic<bool> raw_output_{false};
  Stats stats_;
  RateMeter display_meter_;  // 实际投给渲染器的帧率（与 SHM 路径一致）
  uint64_t received_ = 0;
  uint64_t displayed_ = 0;
  int64_t last_frame_ms_ = 0;
  int64_t fps_window_ms_ = 0;
  uint64_t fps_window_frames_ = 0;
};

#endif  // APPS_UI_COMMON_SHM_VIDEO_DMA_BUF_SOURCE_H_
