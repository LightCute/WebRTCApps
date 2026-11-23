#ifndef APPS_UI_COMMON_SHM_VIDEO_VIDEO_CANVAS_H_
#define APPS_UI_COMMON_SHM_VIDEO_VIDEO_CANVAS_H_

#include <QImage>
#include <QPoint>
#include <QRect>
#include <QString>
#include <QWidget>

#include "video_view.h"

// 单画布双路渲染：整个视频舞台只有一个视频控件，内部维护 local/remote 两个槽位。
// 0 路：黑底/等待文字；1 路：铺满；2 路：主路铺满 + 副路 PiP。
class VideoCanvas {
 public:
  enum Channel { kLocal = 0, kRemote = 1 };

  virtual ~VideoCanvas() = default;

  virtual QWidget* asWidget() = 0;
  virtual void SetFrame(Channel ch, const VideoFrameData& frame) = 0;
  virtual void SetActive(Channel ch, bool active) = 0;
  virtual void SetMainChannel(Channel ch) = 0;
  virtual void SetStale(Channel ch, bool stale, int stale_ms) = 0;
  virtual void SetPipEnabled(bool on) = 0;
  virtual void SetWaitingText(const QString& text) = 0;

  // 布局（控件局部坐标）。
  virtual QRect MainRect() const = 0;
  virtual QRect PipRect() const = 0;
  virtual bool PipVisible() const = 0;
  virtual QPoint GlobalOrigin() const = 0;
};

VideoCanvas* CreateVideoCanvas(QWidget* parent, bool prefer_gl);

#endif  // APPS_UI_COMMON_SHM_VIDEO_VIDEO_CANVAS_H_
