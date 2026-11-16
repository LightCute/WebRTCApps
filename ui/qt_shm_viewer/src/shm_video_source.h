#ifndef APPS_UI_QT_SHM_VIEWER_SHM_VIDEO_SOURCE_H_
#define APPS_UI_QT_SHM_VIEWER_SHM_VIDEO_SOURCE_H_

#include <QImage>
#include <QString>
#include <QThread>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <utility>
#include <vector>

#include "shm_video_reader.h"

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
    bool stale = false;        // 写端超过 stale_ms 没有新帧
    int stale_ms = 0;          // 距最近一次写端活动的毫秒数
  };

  explicit ShmVideoSource(QObject* parent = nullptr);
  ~ShmVideoSource() override;

  ShmVideoSource(const ShmVideoSource&) = delete;
  ShmVideoSource& operator=(const ShmVideoSource&) = delete;

  void Start(const QString& name);
  void Stop();

  // GUI 显示节拍调用：有最新图就取走（非阻塞），并返回统计快照。
  bool TakeLatest(QImage* image, Stats* stats);
  // 统计定时器调用：只取快照，不消费图像。
  void SnapshotStats(Stats* stats) const;
  int frame_count() const;  // 已显示帧数
  void set_stale_ms(int ms) { stale_ms_ = ms; }

 protected:
  void run() override;

 private:
  // 1 秒滑动窗口：记录 (时间, 累计计数)，rate = Δcount / Δt。
  class CounterMeter {
   public:
    void Add(int64_t now_ms, uint64_t count) {
      samples_.push_back({now_ms, count});
      while (samples_.size() > 2 && now_ms - samples_[1].first > 5000) {
        samples_.pop_front();
      }
    }
    void Reset() { samples_.clear(); }
    double Rate(int64_t now_ms, int window_ms = 1000) const {
      if (samples_.size() < 2) return 0.0;
      if (now_ms - samples_.back().first > window_ms) return 0.0;
      size_t i = 0;
      while (i + 1 < samples_.size() &&
             samples_[i + 1].first <= now_ms - window_ms) {
        ++i;
      }
      const auto& a = samples_[i];
      const auto& b = samples_.back();
      const int64_t dt = b.first - a.first;
      if (dt <= 0) return 0.0;
      return static_cast<double>(b.second - a.second) * 1000.0 / dt;
    }

   private:
    std::deque<std::pair<int64_t, uint64_t>> samples_;
  };

  void SampleSourceProgressLocked(int64_t now_ms, uint64_t writes);
  Stats BuildStatsLocked(int64_t now_ms) const;

  ShmVideoReader reader_;
  QString name_;
  std::atomic<bool> running_{false};
  int stale_ms_ = 1000;

  mutable std::mutex mutex_;
  std::condition_variable cv_;
  QImage latest_;
  bool has_new_ = false;
  Stats stats_;  // width/height/skipped/writer_drops 由读者更新
  uint64_t displayed_frames_ = 0;
  uint64_t last_write_frames_ = 0;
  int64_t last_source_activity_ms_ = 0;
  CounterMeter display_meter_;
  CounterMeter source_meter_;

  // 读者线程私有：复用缓冲。
  std::vector<uint8_t> data_;
  std::vector<uint8_t> argb_;
  int buf_w_ = 0;
  int buf_h_ = 0;
};

#endif  // APPS_UI_QT_SHM_VIEWER_SHM_VIDEO_SOURCE_H_
