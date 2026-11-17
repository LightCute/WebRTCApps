#include "sparkline.h"

#include <QPainter>
#include <QPaintEvent>
#include <algorithm>

Sparkline::Sparkline(QWidget* parent)
    : QWidget(parent), color_(0x4C, 0xC2, 0xFF) {
  setMinimumHeight(28);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

void Sparkline::setColor(const QColor& color) {
  color_ = color;
  update();
}

void Sparkline::push(double value) {
  values_.append(value);
  while (values_.size() > capacity_) values_.removeFirst();
  update();
}

void Sparkline::clear() {
  values_.clear();
  update();
}

QSize Sparkline::sizeHint() const {
  return QSize(200, 32);
}

void Sparkline::paintEvent(QPaintEvent*) {
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  const QRectF area = rect().adjusted(1, 3, -1, -3);
  if (values_.size() < 2) {
    painter.setPen(QColor(0x2B, 0x35, 0x42));
    painter.drawLine(area.bottomLeft(), area.bottomRight());
    return;
  }

  double min = values_.front();
  double max = values_.front();
  for (double value : values_) {
    min = std::min(min, value);
    max = std::max(max, value);
  }
  if (max - min < 1e-9) {
    max = min + 1.0;
  }
  const double span = max - min;

  QPolygonF line;
  const int count = values_.size();
  for (int i = 0; i < count; ++i) {
    const double x = area.left() + area.width() * i / (capacity_ - 1);
    const double y =
        area.bottom() - area.height() * (values_.at(i) - min) / span;
    line << QPointF(x, y);
  }

  QColor fill = color_;
  fill.setAlpha(40);
  QPolygonF polygon = line;
  polygon << QPointF(line.back().x(), area.bottom())
          << QPointF(line.front().x(), area.bottom());
  painter.setPen(Qt::NoPen);
  painter.setBrush(fill);
  painter.drawPolygon(polygon);

  QPen pen(color_);
  pen.setWidthF(1.5);
  painter.setPen(pen);
  painter.setBrush(Qt::NoBrush);
  painter.drawPolyline(line);
}
