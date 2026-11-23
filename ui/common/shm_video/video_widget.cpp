#include "video_widget.h"

#include <QFont>
#include <QPainter>
#include <QPaintEvent>

#include <libyuv/convert.h>

#include <cstdio>

VideoWidget::VideoWidget(QWidget* parent) : QWidget(parent) {
  setMinimumSize(320, 240);
  setAutoFillBackground(false);
  // paintEvent 每次都铺满黑底，省掉 Qt 的背景擦除。
  setAttribute(Qt::WA_OpaquePaintEvent, true);
}

void VideoWidget::LogFrameAvg() {
  if (debug_logged_ || !qEnvironmentVariableIsSet("WEBRTC_UI_GL_DEBUG") ||
      frame_.isNull()) {
    return;
  }
  debug_logged_ = true;
  uint64_t sr = 0, sg = 0, sb = 0, n = 0;
  for (int y = 0; y < frame_.height(); y += 8) {
    for (int x = 0; x < frame_.width(); x += 8) {
      const QRgb c = frame_.pixel(x, y);
      sr += qRed(c);
      sg += qGreen(c);
      sb += qBlue(c);
      ++n;
    }
  }
  fprintf(stderr, "VideoWidget[%s]: frame avg %llu,%llu,%llu (%dx%d)\n",
          qPrintable(objectName()), static_cast<unsigned long long>(sr / n),
          static_cast<unsigned long long>(sg / n),
          static_cast<unsigned long long>(sb / n), frame_.width(),
          frame_.height());
}

void VideoWidget::setFrame(const QImage& frame) {
  frame_ = frame;
  LogFrameAvg();
  update();
}

void VideoWidget::setFrameData(const VideoFrameData& frame) {
  if (frame.width <= 0 || frame.height <= 0) return;
  const int w = frame.width;
  const int h = frame.height;
  const int cw = (w + 1) / 2;
  const int ch = (h + 1) / 2;
  QImage image(w, h, QImage::Format_ARGB32);
  if (frame.planes[0] != nullptr) {
    if (frame.format == VideoFrameData::Format::kNV12) {
      libyuv::NV12ToARGB(frame.planes[0], frame.strides[0], frame.planes[1],
                         frame.strides[1], image.bits(), w * 4, w, h);
    } else {
      libyuv::I420ToARGB(frame.planes[0], frame.strides[0], frame.planes[1],
                         frame.strides[1], frame.planes[2], frame.strides[2],
                         image.bits(), w * 4, w, h);
    }
  } else if (frame.data) {
    const auto& buf = *frame.data;
    if (frame.format == VideoFrameData::Format::kNV12) {
      if (buf.size() < static_cast<size_t>(w) * h * 3 / 2) return;
      libyuv::NV12ToARGB(buf.data(), w, buf.data() + static_cast<size_t>(w) * h,
                         w, image.bits(), w * 4, w, h);
    } else {
      if (buf.size() < static_cast<size_t>(w) * h + 2ull * cw * ch) return;
      const uint8_t* y = buf.data();
      const uint8_t* u = y + static_cast<size_t>(w) * h;
      const uint8_t* v = u + static_cast<size_t>(cw) * ch;
      libyuv::I420ToARGB(y, w, u, cw, v, cw, image.bits(), w * 4, w, h);
    }
  } else {
    return;
  }
  if (frame.release) frame.release();
  frame_ = image;
  LogFrameAvg();
  update();
}

void VideoWidget::setStats(int width, int height, double source_fps,
                           double display_fps, uint64_t skipped,
                           uint64_t drops, uint64_t frames) {
  width_ = width;
  height_ = height;
  source_fps_ = source_fps;
  display_fps_ = display_fps;
  skipped_ = skipped;
  drops_ = drops;
  frames_ = frames;
  // 紧凑模式不显示内置统计，避免采样节拍触发无意义的整帧重绘。
  if (!compact_) update();
}

void VideoWidget::setStale(bool stale, int stale_ms) {
  // 覆盖层秒数按 1s 粒度刷新，避免 stale 期间每 100ms 重绘整帧。
  const int tick = stale ? stale_ms / 1000 : 0;
  if (stale == stale_ && tick == stale_tick_) {
    return;
  }
  stale_ = stale;
  stale_ms_ = stale ? stale_ms : 0;
  stale_tick_ = tick;
  update();
}

void VideoWidget::setCompact(bool compact) {
  if (compact_ == compact) return;
  compact_ = compact;
  update();
}

void VideoWidget::setWaitingText(const QString& text) {
  waiting_text_ = text;
  update();
}

void VideoWidget::setNoSignalText(const QString& text) {
  no_signal_text_ = text;
  update();
}

void VideoWidget::paintEvent(QPaintEvent* /*event*/) {
  QPainter painter(this);
  painter.fillRect(rect(), Qt::black);
  if (!frame_.isNull()) {
    const QSize scaled =
        frame_.size().scaled(size(), Qt::KeepAspectRatio);
    const QRect target((width() - scaled.width()) / 2,
                       (height() - scaled.height()) / 2, scaled.width(),
                       scaled.height());
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter.drawImage(target, frame_);
  } else if (!waiting_text_.isEmpty()) {
    painter.setPen(Qt::gray);
    painter.drawText(rect(), Qt::AlignCenter, waiting_text_);
  }

  if (stale_) {
    painter.fillRect(rect(), QColor(0, 0, 0, 170));
    QFont big = painter.font();
    big.setPointSize(compact_ ? 16 : 22);
    painter.setFont(big);
    painter.setPen(Qt::white);
    painter.drawText(rect(), Qt::AlignCenter,
                     QString("%1\n%2 s")
                         .arg(no_signal_text_)
                         .arg(stale_ms_ / 1000.0, 0, 'f', 1));
  }

  if (compact_) return;

  painter.setPen(Qt::white);
  QFont font = painter.font();
  font.setPointSize(11);
  painter.setFont(font);
  const QString info =
      QString("%1x%2  src %3 / disp %4 fps  skip %5  drop %6  frames %7")
          .arg(width_)
          .arg(height_)
          .arg(source_fps_, 0, 'f', 1)
          .arg(display_fps_, 0, 'f', 1)
          .arg(static_cast<qulonglong>(skipped_))
          .arg(static_cast<qulonglong>(drops_))
          .arg(static_cast<qulonglong>(frames_));
  painter.drawText(12, 24, info);
}
