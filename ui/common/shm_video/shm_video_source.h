#ifndef APPS_UI_QT_SHM_VIEWER_SHM_VIDEO_SOURCE_H_
#define APPS_UI_QT_SHM_VIEWER_SHM_VIDEO_SOURCE_H_

#include <QImage>
#include <QString>
#include <QThread>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <vector>

#include "rate_meter.h"
#include "shm_video_reader.h"
#include "video_view.h"

// 独立线程读 SHM：显示节拍驱动的 latest-image 模型。
// 读者等 GUI 取走上一张后才读下一帧；I420/ARGB 缓冲复用；只保留一张最新图。
class ShmVideoSource : public QThread {
  Q_OBJECT
 public:
  struct Stats {
    int width = 0;
    int height = 0;
    double source_fps = 0.0;   // 写端发布帧率（write_frames / 1s 窗口）
    double display_fps = 0.0;  // 本 viewer 实际显示帧率
    uint64_t skipped = 0;      // 读者跳过的帧
    uint64_t writer_drops = 0; // 写端 dropped_frames
    uint64_t displayed_frames = 0;
    int pending = 0;           // 待 GUI 取走的最新图数量（本设计恒为 0/1）
    bool stale = false;        // 写端超过 stale_ms 没有新帧
    int stale_ms = 0;          // 距最近一次写端活动的毫秒数
  };

  explicit ShmVideoSource(QObject* parent = nullptr);
  ~ShmVideoSource() override;

  ShmVideoSource(const ShmVideoSource&) = delete;
  ShmVideoSource& operator=(const ShmVideoSource&) = delete;

  void Start(const QString& name);
  // 进程内线程名（≤15 字符），用于性能剖析按线程归属。
  void setThreadName(const QString& name) { thread_name_ = name; }
  void Stop();

  // GUI 显示节拍调用：有最新图就取走（非阻塞），并返回统计快照。
  bool TakeLatest(QImage* image, Stats* stats);
  // GPU 路径：取原始 I420/NV12 平面，跳过 libyuv 转换。
  bool TakeLatestFrame(VideoFrameData* frame, Stats* stats);
  void SetRawOutput(bool on) { raw_output_ = on; }
  // 统计定时器调用：只取快照，不消费图像。
  void SnapshotStats(Stats* stats) const;
  void set_stale_ms(int ms) { stale_ms_ = ms; }

 protected:
  void run() override;

 private:
  void SampleSourceProgressLocked(int64_t now_ms, uint64_t writes);
  Stats BuildStatsLocked(int64_t now_ms) const;

  ShmVideoReader reader_;
  QString name_;
  QString thread_name_;
  std::atomic<bool> running_{false};
  int stale_ms_ = 1000;

  mutable std::mutex mutex_;
  std::condition_variable cv_;
  QImage latest_;
  VideoFrameData latest_frame_;
  bool has_new_ = false;
  bool latest_is_raw_ = false;
  std::atomic<bool> raw_output_{false};
  Stats stats_;  // width/height/skipped/writer_drops 由读者更新
  uint64_t displayed_frames_ = 0;
  uint64_t total_skipped_ = 0;  // 跨段 reopen 累计的读者跳过数
  uint64_t last_write_frames_ = 0;
  int64_t last_source_activity_ms_ = 0;
  RateMeter display_meter_;
  RateMeter source_meter_;

  // 读者线程私有：复用缓冲。
  std::vector<uint8_t> data_;
  std::vector<uint8_t> argb_;
  int buf_w_ = 0;
  int buf_h_ = 0;
};

#endif  // APPS_UI_QT_SHM_VIEWER_SHM_VIDEO_SOURCE_H_
