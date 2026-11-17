#ifndef QT_CONSOLE_SPARKLINE_H_
#define QT_CONSOLE_SPARKLINE_H_

#include <QColor>
#include <QVector>
#include <QWidget>

// 60 点环形趋势条（自绘，无第三方依赖）。
class Sparkline : public QWidget {
  Q_OBJECT

 public:
  explicit Sparkline(QWidget* parent = nullptr);

  void setColor(const QColor& color);
  void push(double value);
  void clear();

  QSize sizeHint() const override;

 protected:
  void paintEvent(QPaintEvent* event) override;

 private:
  QVector<double> values_;
  QColor color_;
  int capacity_ = 60;
};

#endif  // QT_CONSOLE_SPARKLINE_H_
