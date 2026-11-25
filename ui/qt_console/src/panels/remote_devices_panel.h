#ifndef QT_CONSOLE_REMOTE_DEVICES_PANEL_H_
#define QT_CONSOLE_REMOTE_DEVICES_PANEL_H_

#include <QWidget>

#include "app_state.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QSlider;
class QSpinBox;
class QPushButton;

// 远端设备页（仅 PC）：查看/控制对端摄像头、麦克风、音频输出。
// 所有操作通过 remoteRequested 交给 RemoteController，不直接发 IPC。
class RemoteDevicesPanel : public QWidget {
  Q_OBJECT

 public:
  explicit RemoteDevicesPanel(QWidget* parent = nullptr);

  void applyState(const AppStateData& state);

 signals:
  void remoteRequested(const QString& op, const QVariantMap& params);
  void robotEnableChanged(bool enabled);
  void robotSpeedChanged(int percent);
  void robotStopRequested();

 private:
  void Emit(const QString& op, const QVariantMap& params = {});
  void ApplyVideoDevices(const QVector<RemoteDeviceInfo>& devices);
  void ApplyProfiles(const QVector<VideoProfileOption>& profiles);
  void ApplyAudioDevices(QComboBox* combo, const QVector<RemoteAudioDevice>& list,
                         const QString& current, bool output);

  QLabel* state_ = nullptr;
  QPushButton* refresh_ = nullptr;
  QWidget* body_ = nullptr;
  QComboBox* video_device_ = nullptr;
  QComboBox* profile_combo_ = nullptr;
  QPushButton* profile_apply_ = nullptr;
  QPushButton* video_toggle_ = nullptr;
  QLabel* video_status_ = nullptr;
  QSpinBox* bitrate_ = nullptr;
  QPushButton* bitrate_apply_ = nullptr;
  QSpinBox* encode_fps_ = nullptr;
  QPushButton* framerate_apply_ = nullptr;
  QComboBox* degradation_ = nullptr;
  QPushButton* degradation_apply_ = nullptr;
  QPushButton* keyframe_ = nullptr;
  QComboBox* audio_in_ = nullptr;
  QPushButton* audio_toggle_ = nullptr;
  QLabel* audio_status_ = nullptr;
  QComboBox* audio_out_ = nullptr;
  QSlider* volume_ = nullptr;
  QLabel* volume_label_ = nullptr;
  QPushButton* volume_apply_ = nullptr;
  QCheckBox* speaker_mute_ = nullptr;
  QCheckBox* mic_mute_ = nullptr;
  QCheckBox* speaker_power_ = nullptr;
  QCheckBox* aec_ = nullptr;
  QCheckBox* ns_ = nullptr;
  QCheckBox* agc_ = nullptr;
  QCheckBox* robot_enable_ = nullptr;
  QSlider* robot_speed_ = nullptr;
  QLabel* robot_speed_label_ = nullptr;
  QPushButton* robot_stop_ = nullptr;
  QLabel* robot_state_ = nullptr;
  QLabel* robot_ack_ = nullptr;
  QLabel* robot_key_[4] = {nullptr, nullptr, nullptr, nullptr};

  bool syncing_ = false;
  bool ready_ = false;
  bool video_enabled_ = false;
  bool audio_enabled_ = false;
};

#endif  // QT_CONSOLE_REMOTE_DEVICES_PANEL_H_
