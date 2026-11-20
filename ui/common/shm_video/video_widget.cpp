#include "video_widget.h"

#include <QFont>
#include <QPainter>
#include <QPaintEvent>

VideoWidget::VideoWidget(QWidget* parent) : QWidget(parent) {
  setMinimumSize(320, 240);
  setAutoFillBackground(false);
  // paintEvent 每次都铺满黑底，省掉 Qt 的背景擦除。
  setAttribute(Qt::WA_OpaquePaintEvent, true);
}

void VideoWidget::setFrame(const QImage& frame) {
  frame_ = frame;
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
