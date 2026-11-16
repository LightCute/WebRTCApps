#ifndef APPS_UI_QT_SHM_VIEWER_SHM_VIDEO_SOURCE_H_
#define APPS_UI_QT_SHM_VIEWER_SHM_VIDEO_SOURCE_H_

#include <QImage>
#include <QThread>
#include <QString>

#include <atomic>
#include <cstdint>

#include "shm_video_reader.h"

// 独立线程读 SHM，I420→ARGB 后把 QImage 抛给 GUI 线程。
class ShmVideoSource : public QThread {
  Q_OBJECT
 public:
  explicit ShmVideoSource(QObject* parent = nullptr);
  ~ShmVideoSource() override;

  void Start(const QString& name);
  void Stop();

  void set_target_frames(int frames) { target_frames_ = frames; }
  int frame_count() const { return frames_.load(); }
  double fps() const { return fps_.load(); }
  int last_width() const { return width_.load(); }
  int last_height() const { return height_.load(); }
  uint64_t drops() const { return drops_.load(); }

 signals:
  void frameReady(const QImage& image);
  void finishedFrames();

 protected:
  void run() override;

 private:
  ShmVideoReader reader_;
  QString name_;
  std::atomic<bool> running_{false};
  std::atomic<int> frames_{0};
  std::atomic<double> fps_{0.0};
  std::atomic<int> width_{0};
  std::atomic<int> height_{0};
  std::atomic<uint64_t> drops_{0};
  int target_frames_ = 0;
};

#endif  // APPS_UI_QT_SHM_VIEWER_SHM_VIDEO_SOURCE_H_
