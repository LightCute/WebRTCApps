#ifndef APPS_UI_QT_SHM_VIEWER_VIDEO_WIDGET_H_
#define APPS_UI_QT_SHM_VIEWER_VIDEO_WIDGET_H_

#include <QImage>
#include <QWidget>

#include <cstdint>

// 最小渲染控件：黑色背景 + 等比缩放画面 + 左上角统计叠加。
class VideoWidget : public QWidget {
 public:
  explicit VideoWidget(QWidget* parent = nullptr);

  void setFrame(const QImage& frame);
  void setStats(int width, int height, double fps, uint64_t drops,
                int frames);

  QSize sizeHint() const override { return QSize(960, 540); }

 protected:
  void paintEvent(QPaintEvent* event) override;

 private:
  QImage frame_;
  int width_ = 0;
  int height_ = 0;
  double fps_ = 0.0;
  uint64_t drops_ = 0;
  int frames_ = 0;
};

#endif  // APPS_UI_QT_SHM_VIEWER_VIDEO_WIDGET_H_
