#include "shm_video_source.h"

#include <libyuv/convert.h>
#include <pthread.h>

#include <QTransform>

#include <algorithm>
#include <chrono>
#include <utility>

namespace {

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

}  // namespace

ShmVideoSource::ShmVideoSource(QObject* parent) : QThread(parent) {
  last_source_activity_ms_ = NowMs();
}

ShmVideoSource::~ShmVideoSource() { Stop(); }

void ShmVideoSource::Start(const QString& name) {
  if (running_.exchange(true)) {
    return;
  }
  name_ = name;
  QThread::start();
}

void ShmVideoSource::Stop() {
  if (!running_.exchange(false)) {
    return;
  }
  cv_.notify_all();
  // 超时说明 reader 线程仍在使用 reader_；此时不能再 Close（UAF）。
  if (!wait(3000)) {
    return;
  }
  reader_.Close();
}

bool ShmVideoSource::TakeLatest(QImage* image, Stats* stats) {
  bool got = false;
  const int64_t now = NowMs();
  {
    std::lock_guard<std::mutex> lock(mutex_);
    got = has_new_ && !latest_is_raw_;
    if (got) {
      if (image != nullptr) {
        *image = std::move(latest_);
      }
      has_new_ = false;
      ++displayed_frames_;
      display_meter_.Add(now, displayed_frames_);
    }
    if (stats != nullptr) {
      *stats = BuildStatsLocked(now);
    }
  }
  cv_.notify_all();
  return got;
}

bool ShmVideoSource::TakeLatestFrame(VideoFrameData* frame, Stats* stats) {
  bool got = false;
  const int64_t now = NowMs();
  {
    std::lock_guard<std::mutex> lock(mutex_);
    got = has_new_ && latest_is_raw_;
    if (got) {
      if (frame != nullptr) {
        *frame = latest_frame_;
      }
      has_new_ = false;
      ++displayed_frames_;
      display_meter_.Add(now, displayed_frames_);
    }
    if (stats != nullptr) {
      *stats = BuildStatsLocked(now);
    }
  }
  cv_.notify_all();
  return got;
}

void ShmVideoSource::SnapshotStats(Stats* stats) const {
  if (stats == nullptr) {
    return;
  }
  const int64_t now = NowMs();
  std::lock_guard<std::mutex> lock(mutex_);
  *stats = BuildStatsLocked(now);
}

void ShmVideoSource::SampleSourceProgressLocked(int64_t now_ms,
                                                uint64_t writes) {
  if (writes > last_write_frames_) {
    last_write_frames_ = writes;
    last_source_activity_ms_ = now_ms;
    source_meter_.Add(now_ms, writes);
  }
}

ShmVideoSource::Stats ShmVideoSource::BuildStatsLocked(int64_t now_ms) const {
  Stats s = stats_;
  s.displayed_frames = displayed_frames_;
  s.pending = has_new_ ? 1 : 0;
  s.display_fps = display_meter_.Rate(now_ms);
  s.source_fps = source_meter_.Rate(now_ms);
  const int64_t age =
      std::max<int64_t>(0, now_ms - last_source_activity_ms_);
  s.stale_ms = static_cast<int>(std::min<int64_t>(age, 2000000000LL));
  s.stale = stale_ms_ > 0 && age > stale_ms_;
  return s;
}

void ShmVideoSource::run() {
  if (!thread_name_.isEmpty()) {
    const QByteArray name = thread_name_.left(15).toLatin1();
    pthread_setname_np(pthread_self(), name.constData());
  }
  {
    std::lock_guard<std::mutex> lock(mutex_);
    stats_ = Stats{};
    displayed_frames_ = 0;
    total_skipped_ = 0;
    last_write_frames_ = 0;
    last_source_activity_ms_ = NowMs();
    display_meter_.Reset();
    source_meter_.Reset();
    latest_ = QImage();
    has_new_ = false;
  }
  buf_w_ = 0;
  buf_h_ = 0;

  int timeouts = 0;
  while (running_) {
    if (!reader_.opened()) {
      if (!reader_.Open(name_.toStdString())) {
        msleep(500);
        continue;
      }
      timeouts = 0;
      const int64_t now = NowMs();
      const uint64_t writes = reader_.write_frames();
      {
        std::lock_guard<std::mutex> lock(mutex_);
        // 注意：不要在这里重置 last_source_activity_ms_。video_off 后
        // 读者会每 1s 关闭/重开段；重置活动时间会让 stale 永远到不了阈值。
        last_write_frames_ = writes;
        source_meter_.Reset();
        source_meter_.Add(now, writes);  // 重开后的基线，避免恢复瞬间的假尖峰
      }
    }

    // 采样写端进度：即使 GUI 还没取走上一张，也要知道源是否还活着。
    {
      const uint64_t writes = reader_.write_frames();
      const int64_t now = NowMs();
      std::lock_guard<std::mutex> lock(mutex_);
      SampleSourceProgressLocked(now, writes);
    }

    // 显示节拍驱动：上一张没被 GUI 取走就不读下一帧。
    {
      std::unique_lock<std::mutex> lock(mutex_);
      if (!cv_.wait_for(lock, std::chrono::milliseconds(100),
                        [this] { return !running_.load() || !has_new_; })) {
        continue;  // 超时：回到循环继续采样源进度
      }
      if (!running_) {
        break;
      }
    }

    webrtc_media::ShmFrameHeader head{};
    if (!reader_.ReadFrame(&head, &data_, 100)) {
      if (!running_) {
        break;
      }
      // 1s 无帧：可能是 daemon 重启换了 inode，关闭后重新 open。
      if (++timeouts >= 10) {
        total_skipped_ += reader_.skipped_frames();
        reader_.Close();
        timeouts = 0;
      }
      continue;
    }
    timeouts = 0;

    const int width = head.width;
    const int height = head.height;
    const int half_w = (width + 1) / 2;
    const int half_h = (height + 1) / 2;
    const size_t y_size = static_cast<size_t>(width) * height;
    const size_t uv_size = static_cast<size_t>(half_w) * half_h;
    const bool is_nv12 =
        head.format == static_cast<uint8_t>(webrtc_media::ShmPixelFormat::kNV12);
    if (width <= 0 || height <= 0 ||
        data_.size() < (is_nv12 ? y_size + y_size / 2 : y_size + 2 * uv_size)) {
      continue;
    }
    if (raw_output_) {
      // GPU 路径：直接交紧凑 I420，不做 libyuv 转换。
      const size_t frame_len = std::min<size_t>(head.frame_len, data_.size());
      auto buf = std::make_shared<std::vector<uint8_t>>(
          data_.begin(), data_.begin() + frame_len);
      VideoFrameData frame;
      frame.format = is_nv12 ? VideoFrameData::Format::kNV12
                             : VideoFrameData::Format::kI420;
      frame.width = width;
      frame.height = height;
      frame.ntp_time_ms = static_cast<int64_t>(head.ntp_time_ms);
      frame.write_time_ms = head.write_time_ms;
      frame.frame_id = head.frame_id;
      frame.decode_done_ms = head.decode_done_ms;
      frame.recv_first_ms = head.recv_first_ms;
      frame.recv_last_ms = head.recv_last_ms;
      frame.decode_start_ms = head.decode_start_ms;
      frame.decode_finish_ms = head.decode_finish_ms;
      frame.data = std::move(buf);
      const int64_t now = NowMs();
      {
        std::lock_guard<std::mutex> lock(mutex_);
        latest_frame_ = std::move(frame);
        latest_is_raw_ = true;
        has_new_ = true;
        stats_.width = width;
        stats_.height = height;
        stats_.skipped = total_skipped_ + reader_.skipped_frames();
        stats_.writer_drops = reader_.dropped_frames();
        last_source_activity_ms_ = now;
      }
      cv_.notify_all();
      continue;
    }
    if (width != buf_w_ || height != buf_h_) {
      argb_.resize(static_cast<size_t>(width) * height * 4);
      buf_w_ = width;
      buf_h_ = height;
    }
    const uint8_t* y = data_.data();
    const uint8_t* u = y + y_size;
    const uint8_t* v = u + uv_size;
    if (is_nv12) {
      if (libyuv::NV12ToARGB(y, width, u, width, argb_.data(), width * 4,
                             width, height) != 0) {
        continue;
      }
    } else if (libyuv::I420ToARGB(y, width, u, half_w, v, half_w, argb_.data(),
                                  width * 4, width, height) != 0) {
      continue;
    }
    QImage image(argb_.data(), width, height, width * 4,
                 QImage::Format_ARGB32);
    if (head.rotation % 360 != 0) {
      image = image.transformed(QTransform().rotate(head.rotation % 360));
    }
    const int64_t now = NowMs();
    {
      std::lock_guard<std::mutex> lock(mutex_);
      // 安全版：每个“显示帧”一次深拷贝；源帧不会在这里分配。
      latest_ = image.copy();
      has_new_ = true;
      stats_.width = latest_.width();
      stats_.height = latest_.height();
      stats_.skipped = total_skipped_ + reader_.skipped_frames();
      stats_.writer_drops = reader_.dropped_frames();
      last_source_activity_ms_ = now;
    }
    cv_.notify_all();
  }
  reader_.Close();
}
