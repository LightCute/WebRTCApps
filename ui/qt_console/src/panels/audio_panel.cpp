#include "audio_panel.h"

#include "device_label.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSlider>
#include <QTimer>
#include <QVBoxLayout>

namespace {

QString AvailabilityText(const QString& availability) {
  if (availability == "yes") return QStringLiteral("可用");
  if (availability == "no") return QStringLiteral("不可用");
  return QStringLiteral("未知");
}

const AudioDeviceInfo* FindDevice(const QVector<AudioDeviceInfo>& devices,
                                  const QString& id) {
  for (const auto& device : devices) {
    if (device.id == id) return &device;
  }
  return nullptr;
}

QString DeviceInfoText(const QString& name, const QString& id,
                       const QVector<AudioDeviceInfo>& devices,
                       bool is_output) {
  QString text = QStringLiteral("当前：");
  const bool system_default = id.isEmpty() || (is_output && id == "default");
  if (system_default) {
    text += is_output ? QStringLiteral("系统默认输出")
                      : QStringLiteral("系统默认");
    return text;
  }
  text += name.isEmpty() ? QStringLiteral("–") : name;
  text += QStringLiteral(" · ") + id;
  const AudioDeviceInfo* device = FindDevice(devices, id);
  text += QStringLiteral(" · ") +
          (device != nullptr ? AvailabilityText(device->availability)
                             : QStringLiteral("未知"));
  if (is_output && device != nullptr && device->isDefault) {
    text += QStringLiteral(" · 系统默认设备");
  }
  return text;
}

QString RateText(int hz) {
  return hz > 0 ? QStringLiteral("%1Hz").arg(hz) : QStringLiteral("–");
}

}  // namespace

AudioPanel::AudioPanel(QWidget* parent) : QWidget(parent) {
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(8, 8, 8, 8);
  layout->setSpacing(8);

  status_ = new QLabel(this);
  status_->setObjectName(QStringLiteral("audioStatus"));
  status_->setStyleSheet(
      "QLabel { color:#E6EDF3; font-size:15px; padding:6px 8px;"
      " background:#161B22; border:1px solid #2B3542; border-radius:4px; }");
  layout->addWidget(status_);

  auto* audio_box = new QGroupBox(QStringLiteral("音频设置"), this);
  auto* audio_layout = new QVBoxLayout(audio_box);
  toggle_ = new QPushButton(QStringLiteral("开启音频"), audio_box);
  toggle_->setObjectName(QStringLiteral("audioToggle"));
  audio_layout->addWidget(toggle_, 0, Qt::AlignLeft);

  auto* device_form = new QFormLayout();
  input_ = new QComboBox(audio_box);
  input_->setObjectName(QStringLiteral("audioInCombo"));
  device_form->addRow(QStringLiteral("录音"), input_);
  in_info_ = new QLabel(audio_box);
  in_info_->setObjectName(QStringLiteral("audioInInfo"));
  in_info_->setWordWrap(true);
  in_info_->setStyleSheet("QLabel { color:#8B98A5; }");
  device_form->addRow(QString(), in_info_);

  output_ = new QComboBox(audio_box);
  output_->setObjectName(QStringLiteral("audioOutCombo"));
  device_form->addRow(QStringLiteral("播放"), output_);
  out_info_ = new QLabel(audio_box);
  out_info_->setObjectName(QStringLiteral("audioOutInfo"));
  out_info_->setWordWrap(true);
  out_info_->setStyleSheet("QLabel { color:#8B98A5; }");
  device_form->addRow(QString(), out_info_);
  audio_layout->addLayout(device_form);

  runtime_info_ = new QLabel(audio_box);
  runtime_info_->setObjectName(QStringLiteral("audioRuntime"));
  runtime_info_->setWordWrap(true);
  runtime_info_->setStyleSheet("QLabel { color:#8B98A5; }");
  audio_layout->addWidget(runtime_info_);

  mic_mute_ = new QCheckBox(
      QStringLiteral("麦克风静音（发送静音，设备不关闭）"), audio_box);
  mic_mute_->setObjectName(QStringLiteral("micMuteCheck"));
  audio_layout->addWidget(mic_mute_);

  adm_warning_ = new QLabel(
      QStringLiteral("⚠ ADM 不可用：当前为 dummy 设备，无真实采集"), audio_box);
  adm_warning_->setObjectName(QStringLiteral("admWarning"));
  adm_warning_->setWordWrap(true);
  adm_warning_->setStyleSheet("QLabel { color:#F85149; }");
  audio_layout->addWidget(adm_warning_);
  layout->addWidget(audio_box);

  auto* speaker_box = new QGroupBox(QStringLiteral("扬声器"), this);
  auto* speaker_layout = new QVBoxLayout(speaker_box);
  auto* row = new QHBoxLayout();
  speaker_toggle_ = new QPushButton(QStringLiteral("关闭扬声器"), speaker_box);
  speaker_toggle_->setObjectName(QStringLiteral("speakerToggle"));
  mute_ = new QCheckBox(QStringLiteral("静音"), speaker_box);
  mute_->setObjectName(QStringLiteral("speakerMuteCheck"));
  row->addWidget(speaker_toggle_);
  row->addWidget(mute_);
  row->addStretch(1);
  speaker_layout->addLayout(row);

  auto* volume_row = new QHBoxLayout();
  volume_ = new QSlider(Qt::Horizontal, speaker_box);
  volume_->setObjectName(QStringLiteral("volumeSlider"));
  volume_->setRange(0, 100);
  volume_label_ = new QLabel(QStringLiteral("0"), speaker_box);
  volume_label_->setObjectName(QStringLiteral("volumeLabel"));
  volume_label_->setMinimumWidth(36);
  volume_row->addWidget(new QLabel(QStringLiteral("音量"), speaker_box));
  volume_row->addWidget(volume_, 1);
  volume_row->addWidget(volume_label_);
  speaker_layout->addLayout(volume_row);
  layout->addWidget(speaker_box);

  auto* apm_box = new QGroupBox(QStringLiteral("音频处理"), this);
  auto* apm_row = new QHBoxLayout(apm_box);
  aec_ = new QCheckBox(QStringLiteral("AEC"), apm_box);
  aec_->setObjectName(QStringLiteral("aecCheck"));
  ns_ = new QCheckBox(QStringLiteral("NS"), apm_box);
  ns_->setObjectName(QStringLiteral("nsCheck"));
  agc_ = new QCheckBox(QStringLiteral("AGC"), apm_box);
  agc_->setObjectName(QStringLiteral("agcCheck"));
  apm_row->addWidget(aec_);
  apm_row->addWidget(ns_);
  apm_row->addWidget(agc_);
  apm_row->addStretch(1);
  layout->addWidget(apm_box);
  layout->addStretch(1);

  volume_timer_ = new QTimer(this);
  volume_timer_->setSingleShot(true);
  volume_timer_->setInterval(150);
  connect(volume_timer_, &QTimer::timeout, this, &AudioPanel::EmitVolume);

  connect(toggle_, &QPushButton::clicked, this, [this] {
    Emit(audio_enabled_ ? "audio_off" : "audio_on");
  });
  connect(input_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
          [this](int) {
            if (syncing_) return;
            const QString id = input_->currentData().toString();
            if (!id.isEmpty()) Emit("set_audio_device", {{"id", id}});
          });
  connect(output_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
          [this](int) {
            if (syncing_) return;
            const QString id = output_->currentData().toString();
            if (!id.isEmpty()) Emit("set_audio_output_device", {{"id", id}});
          });
  connect(mic_mute_, &QCheckBox::toggled, this, [this](bool muted) {
    if (syncing_) return;
    Emit("set_audio_config",
         {{"key", QStringLiteral("mic_muted")},
          {"value", muted ? QStringLiteral("on") : QStringLiteral("off")}});
  });
  connect(speaker_toggle_, &QPushButton::clicked, this, [this] {
    Emit(speaker_enabled_ ? "speaker_off" : "speaker_on");
  });
  connect(mute_, &QCheckBox::toggled, this, [this](bool muted) {
    if (syncing_) return;
    Emit("speaker_mute", {{"muted", muted}});
  });
  connect(volume_, &QSlider::valueChanged, this, [this](int value) {
    volume_label_->setText(QString::number(value));
    if (syncing_) return;
    // 记住用户此刻的值：防抖期间可能有其他事件把滑杆回写，
    // 定时器到点时不能再读滑杆。
    pending_volume_ = value;
    volume_timer_->start();
  });
  connect(aec_, &QCheckBox::toggled, this, [this](bool on) {
    if (syncing_) return;
    Emit("set_audio_processing", {{"flag", QStringLiteral("aec")},
                                  {"enabled", on}});
  });
  connect(ns_, &QCheckBox::toggled, this, [this](bool on) {
    if (syncing_) return;
    Emit("set_audio_processing", {{"flag", QStringLiteral("ns")},
                                  {"enabled", on}});
  });
  connect(agc_, &QCheckBox::toggled, this, [this](bool on) {
    if (syncing_) return;
    Emit("set_audio_processing", {{"flag", QStringLiteral("agc")},
                                  {"enabled", on}});
  });

  applyState(AppStateData{});
}

void AudioPanel::Emit(const QString& cmd, const QVariantMap& params) {
  emit commandRequested(cmd, params);
}

void AudioPanel::EmitVolume() {
  Emit("set_audio_config", {{"key", QStringLiteral("speaker_volume")},
                            {"value", QString::number(pending_volume_)}});
}

void AudioPanel::applyState(const AppStateData& state) {
  syncing_ = true;
  audio_enabled_ = state.audioEnabled;
  socket_connected_ = state.socketConnected;
  speaker_enabled_ = state.speakerEnabled;

  toggle_->setText(audio_enabled_ ? QStringLiteral("关闭音频")
                                  : QStringLiteral("开启音频"));
  toggle_->setEnabled(socket_connected_);

  const QString in_current = state.audioInId;
  input_->clear();
  input_->addItem(QStringLiteral("系统默认"), QString());
  for (const auto& dev : state.audioInDevices) {
    QString label = DeviceLabel(dev.name, dev.id);
    if (!dev.available) label += QStringLiteral("（不可用）");
    input_->addItem(label, dev.id);
    input_->setItemData(input_->count() - 1, dev.id, Qt::ToolTipRole);
  }
  int in_index = input_->findData(in_current);
  input_->setCurrentIndex(in_index >= 0 ? in_index : 0);

  const QString out_current =
      state.audioOutId.isEmpty() ? QStringLiteral("default") : state.audioOutId;
  output_->clear();
  output_->addItem(QStringLiteral("系统默认"), QStringLiteral("default"));
  for (const auto& dev : state.audioOutDevices) {
    QString label = DeviceLabel(dev.name, dev.id);
    if (!dev.available) label += QStringLiteral("（不可用）");
    if (dev.isDefault) label += QStringLiteral("（默认）");
    output_->addItem(label, dev.id);
    output_->setItemData(output_->count() - 1, dev.id, Qt::ToolTipRole);
  }
  int out_index = output_->findData(out_current);
  output_->setCurrentIndex(out_index >= 0 ? out_index : 0);

  in_info_->setText(DeviceInfoText(state.audioInName, state.audioInId,
                                   state.audioInDevices, false));
  out_info_->setText(DeviceInfoText(state.audioOutName, state.audioOutId,
                                    state.audioOutDevices, true));
  runtime_info_->setText(
      QStringLiteral("运行参数：录音 %1 · 立体声%2    播放 %3 · 立体声%4")
          .arg(RateText(state.recordingSampleRate))
          .arg(state.stereoRecording ? QStringLiteral("开")
                                     : QStringLiteral("关"))
          .arg(RateText(state.playoutSampleRate))
          .arg(state.stereoPlayout ? QStringLiteral("开")
                                   : QStringLiteral("关")));
  mic_mute_->setChecked(state.micMuted);
  adm_warning_->setVisible(!state.hasDeviceModule);

  speaker_toggle_->setText(speaker_enabled_ ? QStringLiteral("关闭扬声器")
                                            : QStringLiteral("开启扬声器"));
  mute_->setChecked(state.speakerMuted);
  // 用户刚拖动、防抖尚未发出时，不要被其他事件回写覆盖。
  if (!volume_timer_->isActive()) {
    volume_->setValue(state.speakerVolume);
    volume_label_->setText(QString::number(state.speakerVolume));
  }
  aec_->setChecked(state.aec);
  ns_->setChecked(state.ns);
  agc_->setChecked(state.agc);

  input_->setEnabled(socket_connected_);
  output_->setEnabled(socket_connected_);
  mic_mute_->setEnabled(socket_connected_);
  speaker_toggle_->setEnabled(socket_connected_);
  mute_->setEnabled(socket_connected_ && state.speakerMuteAvailable);
  volume_->setEnabled(socket_connected_ && state.speakerVolumeAvailable);
  if (!state.speakerVolumeAvailable) {
    volume_->setToolTip(QStringLiteral("当前平台不支持调节音量"));
  } else {
    volume_->setToolTip(QString());
  }
  aec_->setEnabled(socket_connected_);
  ns_->setEnabled(socket_connected_);
  agc_->setEnabled(socket_connected_);

  QString text = audio_enabled_ ? QStringLiteral("音频已开启")
                                : QStringLiteral("音频已关闭");
  const QString in_label =
      state.audioInName.isEmpty() ? state.audioInId : state.audioInName;
  if (!in_label.isEmpty()) {
    text += QStringLiteral(" · 录音 %1").arg(in_label);
  }
  const QString out_label =
      state.audioOutName.isEmpty() ? state.audioOutId : state.audioOutName;
  if (!out_label.isEmpty()) {
    text += QStringLiteral(" · 播放 %1").arg(out_label);
  }
  if (!speaker_enabled_) {
    text += QStringLiteral(" · 扬声器关闭");
  } else if (state.speakerMuted) {
    text += QStringLiteral(" · 扬声器静音");
  }
  status_->setText(text);
  syncing_ = false;
}
