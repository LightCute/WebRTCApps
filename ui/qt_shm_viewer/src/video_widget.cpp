#include "video_widget.h"

#include <QFont>
#include <QPainter>
#include <QPaintEvent>

VideoWidget::VideoWidget(QWidget* parent) : QWidget(parent) {
  setMinimumSize(320, 240);
  setAutoFillBackground(false);
}

void VideoWidget::setFrame(const QImage& frame) {
  frame_ = frame;
  update();
}

void VideoWidget::setStats(int width, int height, double fps, uint64_t drops,
                           int frames) {
  width_ = width;
  height_ = height;
  fps_ = fps;
  drops_ = drops;
  frames_ = frames;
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
  } else {
    painter.setPen(Qt::gray);
    painter.drawText(rect(), Qt::AlignCenter, "waiting for video...");
  }
  painter.setPen(Qt::white);
  QFont font = painter.font();
  font.setPointSize(11);
  painter.setFont(font);
  const QString info =
      QString("%1x%2  fps %3  frames %4  drops %5")
          .arg(width_)
          .arg(height_)
          .arg(fps_, 0, 'f', 1)
          .arg(frames_)
          .arg(static_cast<qulonglong>(drops_));
  painter.drawText(12, 24, info);
}
