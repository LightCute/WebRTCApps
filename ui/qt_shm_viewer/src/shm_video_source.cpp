#include "shm_video_source.h"

#include <libyuv/convert.h>

#include <QTransform>

#include <chrono>
#include <vector>

ShmVideoSource::ShmVideoSource(QObject* parent) : QThread(parent) {}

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
  wait(3000);
  reader_.Close();
}

void ShmVideoSource::run() {
  const auto start_time = std::chrono::steady_clock::now();
  int timeouts = 0;
  while (running_) {
    if (!reader_.opened()) {
      if (!reader_.Open(name_.toStdString())) {
        msleep(500);
        continue;
      }
      timeouts = 0;
    }
    webrtc_media::ShmFrameHeader head{};
    std::vector<uint8_t> data;
    if (!reader_.ReadFrame(&head, &data, 100)) {
      if (!running_) {
        break;
      }
      // 1s 无帧：可能是 daemon 重启换了 inode，关闭后重新 open。
      if (++timeouts >= 10) {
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
    if (width <= 0 || height <= 0 ||
        data.size() < y_size + 2 * uv_size) {
      continue;
    }
    std::vector<uint8_t> argb(static_cast<size_t>(width) * height * 4);
    const uint8_t* y = data.data();
    const uint8_t* u = y + y_size;
    const uint8_t* v = u + uv_size;
    if (libyuv::I420ToARGB(y, width, u, half_w, v, half_w, argb.data(),
                           width * 4, width, height) != 0) {
      continue;
    }
    QImage image(argb.data(), width, height, QImage::Format_ARGB32);
    image = image.copy();  // 深拷贝，argb 离开作用域后仍有效
    if (head.rotation % 360 != 0) {
      image = image.transformed(QTransform().rotate(head.rotation % 360));
    }
    width_.store(image.width());
    height_.store(image.height());
    const int count = frames_.fetch_add(1) + 1;
    const double elapsed =
        std::chrono::duration<double>(std::chrono::steady_clock::now() -
                                      start_time)
            .count();
    fps_.store(elapsed > 0 ? count / elapsed : 0.0);
    drops_.store(reader_.dropped_frames());
    emit frameReady(image);
    if (target_frames_ > 0 && count >= target_frames_) {
      emit finishedFrames();
      break;
    }
  }
  reader_.Close();
}
