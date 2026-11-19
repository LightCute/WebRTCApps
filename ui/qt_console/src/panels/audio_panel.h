#ifndef QT_CONSOLE_AUDIO_PANEL_H_
#define QT_CONSOLE_AUDIO_PANEL_H_

#include <QWidget>

#include "app_state.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;
class QSlider;
class QTimer;

// 音频 tab：开关、录音/播放设备与运行参数、麦克风静音、扬声器、AEC/NS/AGC。
class AudioPanel : public QWidget {
  Q_OBJECT

 public:
  explicit AudioPanel(QWidget* parent = nullptr);

  void applyState(const AppStateData& state);

 signals:
  void commandRequested(const QString& cmd, const QVariantMap& params);

 private:
  void Emit(const QString& cmd, const QVariantMap& params = {});
  void EmitVolume();

  QPushButton* toggle_ = nullptr;
  QLabel* status_ = nullptr;
  QComboBox* input_ = nullptr;
  QComboBox* output_ = nullptr;
  QLabel* in_info_ = nullptr;
  QLabel* out_info_ = nullptr;
  QLabel* runtime_info_ = nullptr;
  QCheckBox* mic_mute_ = nullptr;
  QLabel* adm_warning_ = nullptr;
  QPushButton* speaker_toggle_ = nullptr;
  QCheckBox* mute_ = nullptr;
  QSlider* volume_ = nullptr;
  QLabel* volume_label_ = nullptr;
  QCheckBox* aec_ = nullptr;
  QCheckBox* ns_ = nullptr;
  QCheckBox* agc_ = nullptr;
  QTimer* volume_timer_ = nullptr;

  bool syncing_ = false;
  bool audio_enabled_ = false;
  bool socket_connected_ = false;
  bool speaker_enabled_ = true;
  int pending_volume_ = 0;
};

#endif  // QT_CONSOLE_AUDIO_PANEL_H_
