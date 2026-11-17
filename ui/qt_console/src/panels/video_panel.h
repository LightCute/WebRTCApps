#ifndef QT_CONSOLE_VIDEO_PANEL_H_
#define QT_CONSOLE_VIDEO_PANEL_H_

#include <QWidget>

#include "app_state.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;
class QSpinBox;

// 视频 tab：开关、设备、采集档位、编码参数、统计、关键帧、渲染段名。
class VideoPanel : public QWidget {
  Q_OBJECT

 public:
  explicit VideoPanel(QWidget* parent = nullptr);

  void applyState(const AppStateData& state);

 signals:
  void commandRequested(const QString& cmd, const QVariantMap& params);

 private:
  void Emit(const QString& cmd, const QVariantMap& params = {});

  QPushButton* toggle_ = nullptr;
  QLabel* status_ = nullptr;
  QComboBox* device_ = nullptr;
  QSpinBox* width_ = nullptr;
  QSpinBox* height_ = nullptr;
  QSpinBox* capture_fps_ = nullptr;
  QPushButton* profile_apply_ = nullptr;
  QSpinBox* bitrate_ = nullptr;
  QPushButton* bitrate_apply_ = nullptr;
  QSpinBox* encode_fps_ = nullptr;
  QPushButton* framerate_apply_ = nullptr;
  QComboBox* degradation_ = nullptr;
  QPushButton* degradation_apply_ = nullptr;
  QCheckBox* stats_ = nullptr;
  QPushButton* keyframe_ = nullptr;
  QPushButton* render_refresh_ = nullptr;
  QLabel* render_info_ = nullptr;
  QLabel* stats_info_ = nullptr;

  bool syncing_ = false;
  bool video_enabled_ = false;
  bool socket_connected_ = false;
  bool in_call_ = false;
};

#endif  // QT_CONSOLE_VIDEO_PANEL_H_
