#ifndef APPS_UI_QT_SHM_VIEWER_VIDEO_WIDGET_H_
#define APPS_UI_QT_SHM_VIEWER_VIDEO_WIDGET_H_

#include <QImage>
#include <QWidget>

#include <cstdint>

// 最小渲染控件：黑色背景 + 等比缩放画面 + 左上角统计叠加 + 无信号覆盖层。
class VideoWidget : public QWidget {
 public:
  explicit VideoWidget(QWidget* parent = nullptr);

  void setFrame(const QImage& frame);
  void setStats(int width, int height, double source_fps, double display_fps,
                uint64_t skipped, uint64_t drops, uint64_t frames);
  void setStale(bool stale, int stale_ms);

  // 紧凑模式：不画内置统计/等待文案，由外层舞台自绘（控制台用）。
  void setCompact(bool compact);
  void setWaitingText(const QString& text);
  void setNoSignalText(const QString& text);

  QSize sizeHint() const override { return QSize(960, 540); }

 protected:
  void paintEvent(QPaintEvent* event) override;

 private:
  QImage frame_;
  int width_ = 0;
  int height_ = 0;
  double source_fps_ = 0.0;
  double display_fps_ = 0.0;
  uint64_t skipped_ = 0;
  uint64_t drops_ = 0;
  uint64_t frames_ = 0;
  bool stale_ = false;
  int stale_ms_ = 0;
  int stale_tick_ = -1;  // stale_ms / 100，用于限制覆盖层重绘频率
  bool compact_ = false;
  QString waiting_text_ = QStringLiteral("waiting for video...");
  QString no_signal_text_ = QStringLiteral("NO SIGNAL");
};

#endif  // APPS_UI_QT_SHM_VIEWER_VIDEO_WIDGET_H_
