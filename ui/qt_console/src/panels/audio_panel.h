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

// 音频 tab：开关、输入/输出设备、扬声器、音量、APM、统计。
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
  QPushButton* speaker_toggle_ = nullptr;
  QCheckBox* mute_ = nullptr;
  QSlider* volume_ = nullptr;
  QLabel* volume_label_ = nullptr;
  QCheckBox* aec_ = nullptr;
  QCheckBox* ns_ = nullptr;
  QCheckBox* agc_ = nullptr;
  QCheckBox* stats_ = nullptr;
  QTimer* volume_timer_ = nullptr;

  bool syncing_ = false;
  bool audio_enabled_ = false;
  bool socket_connected_ = false;
  bool speaker_enabled_ = true;
};

#endif  // QT_CONSOLE_AUDIO_PANEL_H_
