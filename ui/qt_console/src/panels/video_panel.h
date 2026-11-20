#ifndef QT_CONSOLE_VIDEO_PANEL_H_
#define QT_CONSOLE_VIDEO_PANEL_H_

#include <QWidget>

#include "app_state.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;
class QSpinBox;

// 视频 tab：采集设置（开关/设备/档位/编码/关键帧）+ 渲染段元数据。
class VideoPanel : public QWidget {
  Q_OBJECT

 public:
  explicit VideoPanel(QWidget* parent = nullptr);

  void applyState(const AppStateData& state);

  // 渲染开关由 MainWindow 持久化，初始化时回填（不触发信号）。
  void setRemoteRenderEnabled(bool on);
  void setLocalRenderEnabled(bool on);

 signals:
  void commandRequested(const QString& cmd, const QVariantMap& params);
  void remoteRenderToggled(bool on);
  void localRenderToggled(bool on);

 private:
  void Emit(const QString& cmd, const QVariantMap& params = {});

  QPushButton* toggle_ = nullptr;
  QLabel* status_ = nullptr;
  QCheckBox* remote_render_ = nullptr;
  QCheckBox* local_render_ = nullptr;
  QComboBox* device_ = nullptr;
  QLabel* device_info_ = nullptr;
  QComboBox* profile_combo_ = nullptr;
  QPushButton* profile_apply_ = nullptr;
  QSpinBox* bitrate_ = nullptr;
  QPushButton* bitrate_apply_ = nullptr;
  QSpinBox* encode_fps_ = nullptr;
  QPushButton* framerate_apply_ = nullptr;
  QComboBox* degradation_ = nullptr;
  QPushButton* degradation_apply_ = nullptr;
  QPushButton* keyframe_ = nullptr;
  QLabel* render_info_ = nullptr;

  bool syncing_ = false;
  bool video_enabled_ = false;
  bool socket_connected_ = false;
  bool in_call_ = false;
};

#endif  // QT_CONSOLE_VIDEO_PANEL_H_
