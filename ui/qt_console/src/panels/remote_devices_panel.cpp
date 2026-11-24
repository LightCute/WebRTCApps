#include "remote_devices_panel.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include "device_label.h"

namespace {

QString CapText(const QString& name, const QString& id) {
  const QString label = name.isEmpty() ? id : name;
  return label.isEmpty() ? QStringLiteral("未选择") : label;
}

}  // namespace

RemoteDevicesPanel::RemoteDevicesPanel(QWidget* parent) : QWidget(parent) {
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(8, 8, 8, 8);
  layout->setSpacing(8);

  auto* top = new QHBoxLayout();
  state_ = new QLabel(this);
  state_->setObjectName(QStringLiteral("remoteStateLabel"));
  state_->setWordWrap(true);
  state_->setStyleSheet("QLabel { color:#8B98A5; }");
  refresh_ = new QPushButton(QStringLiteral("刷新"), this);
  refresh_->setObjectName(QStringLiteral("remoteRefreshButton"));
  top->addWidget(state_, 1);
  top->addWidget(refresh_);
  layout->addLayout(top);

  body_ = new QWidget(this);
  auto* body_layout = new QVBoxLayout(body_);
  body_layout->setContentsMargins(0, 0, 0, 0);
  body_layout->setSpacing(8);
  layout->addWidget(body_);

  auto* video_box = new QGroupBox(QStringLiteral("摄像头"), body_);
  auto* video_layout = new QVBoxLayout(video_box);
  auto* video_form = new QFormLayout();
  video_device_ = new QComboBox(video_box);
  video_device_->setObjectName(QStringLiteral("remoteVideoDeviceCombo"));
  video_form->addRow(QStringLiteral("设备"), video_device_);
  profile_combo_ = new QComboBox(video_box);
  profile_combo_->setObjectName(QStringLiteral("remoteVideoProfileCombo"));
  video_form->addRow(QStringLiteral("档位"), profile_combo_);
  video_layout->addLayout(video_form);
  auto* video_row = new QHBoxLayout();
  profile_apply_ = new QPushButton(QStringLiteral("应用档位"), video_box);
  profile_apply_->setObjectName(QStringLiteral("remoteVideoApply"));
  video_toggle_ = new QPushButton(QStringLiteral("开启视频"), video_box);
  video_toggle_->setObjectName(QStringLiteral("remoteVideoToggle"));
  video_row->addWidget(profile_apply_);
  video_row->addWidget(video_toggle_);
  video_row->addStretch(1);
  video_layout->addLayout(video_row);
  video_status_ = new QLabel(video_box);
  video_status_->setObjectName(QStringLiteral("remoteVideoStatus"));
  video_status_->setWordWrap(true);
  video_status_->setStyleSheet("QLabel { color:#8B98A5; }");
  video_layout->addWidget(video_status_);
  body_layout->addWidget(video_box);

  auto* encode_box = new QGroupBox(QStringLiteral("编码参数"), body_);
  auto* encode_layout = new QVBoxLayout(encode_box);
  auto* encode_form = new QFormLayout();
  auto* bitrate_row = new QHBoxLayout();
  bitrate_ = new QSpinBox(encode_box);
  bitrate_->setObjectName(QStringLiteral("remoteBitrateSpin"));
  bitrate_->setRange(100, 8000);
  bitrate_->setSingleStep(100);
  bitrate_->setSuffix(QStringLiteral(" kbps"));
  bitrate_apply_ = new QPushButton(QStringLiteral("应用码率"), encode_box);
  bitrate_apply_->setObjectName(QStringLiteral("remoteBitrateApply"));
  bitrate_row->addWidget(bitrate_, 1);
  bitrate_row->addWidget(bitrate_apply_);
  encode_form->addRow(QStringLiteral("码率"), bitrate_row);

  auto* fps_row = new QHBoxLayout();
  encode_fps_ = new QSpinBox(encode_box);
  encode_fps_->setObjectName(QStringLiteral("remoteFramerateSpin"));
  encode_fps_->setRange(1, 60);
  encode_fps_->setSuffix(QStringLiteral(" fps"));
  framerate_apply_ = new QPushButton(QStringLiteral("应用帧率"), encode_box);
  framerate_apply_->setObjectName(QStringLiteral("remoteFramerateApply"));
  fps_row->addWidget(encode_fps_, 1);
  fps_row->addWidget(framerate_apply_);
  encode_form->addRow(QStringLiteral("编码帧率"), fps_row);

  auto* deg_row = new QHBoxLayout();
  degradation_ = new QComboBox(encode_box);
  degradation_->setObjectName(QStringLiteral("remoteDegradationCombo"));
  degradation_->addItem(QStringLiteral("保分辨率"),
                        QStringLiteral("maintain_resolution"));
  degradation_->addItem(QStringLiteral("保帧率"),
                        QStringLiteral("maintain_framerate"));
  degradation_->addItem(QStringLiteral("均衡"), QStringLiteral("balanced"));
  degradation_apply_ = new QPushButton(QStringLiteral("应用策略"), encode_box);
  degradation_apply_->setObjectName(QStringLiteral("remoteDegradationApply"));
  deg_row->addWidget(degradation_, 1);
  deg_row->addWidget(degradation_apply_);
  encode_form->addRow(QStringLiteral("降级策略"), deg_row);
  encode_layout->addLayout(encode_form);
  keyframe_ = new QPushButton(QStringLiteral("请求关键帧"), encode_box);
  keyframe_->setObjectName(QStringLiteral("remoteKeyframeButton"));
  encode_layout->addWidget(keyframe_, 0, Qt::AlignLeft);
  body_layout->addWidget(encode_box);

  auto* mic_box = new QGroupBox(QStringLiteral("麦克风"), body_);
  auto* mic_layout = new QVBoxLayout(mic_box);
  auto* mic_row = new QHBoxLayout();
  audio_in_ = new QComboBox(mic_box);
  audio_in_->setObjectName(QStringLiteral("remoteAudioInCombo"));
  audio_toggle_ = new QPushButton(QStringLiteral("开启音频"), mic_box);
  audio_toggle_->setObjectName(QStringLiteral("remoteAudioToggle"));
  mic_row->addWidget(new QLabel(QStringLiteral("输入"), mic_box));
  mic_row->addWidget(audio_in_, 1);
  mic_row->addWidget(audio_toggle_);
  mic_layout->addLayout(mic_row);
  audio_status_ = new QLabel(mic_box);
  audio_status_->setObjectName(QStringLiteral("remoteAudioStatus"));
  audio_status_->setWordWrap(true);
  audio_status_->setStyleSheet("QLabel { color:#8B98A5; }");
  mic_layout->addWidget(audio_status_);
  body_layout->addWidget(mic_box);

  auto* out_box = new QGroupBox(QStringLiteral("音频输出"), body_);
  auto* out_layout = new QHBoxLayout(out_box);
  audio_out_ = new QComboBox(out_box);
  audio_out_->setObjectName(QStringLiteral("remoteAudioOutCombo"));
  out_layout->addWidget(new QLabel(QStringLiteral("输出"), out_box));
  out_layout->addWidget(audio_out_, 1);
  body_layout->addWidget(out_box);

  auto* audio_ctl = new QGroupBox(QStringLiteral("音频控制"), body_);
  auto* audio_ctl_layout = new QVBoxLayout(audio_ctl);
  auto* vol_row = new QHBoxLayout();
  volume_ = new QSlider(Qt::Horizontal, audio_ctl);
  volume_->setObjectName(QStringLiteral("remoteVolumeSlider"));
  volume_->setRange(0, 100);
  volume_label_ = new QLabel(QStringLiteral("0"), audio_ctl);
  volume_label_->setObjectName(QStringLiteral("remoteVolumeLabel"));
  volume_apply_ = new QPushButton(QStringLiteral("应用音量"), audio_ctl);
  volume_apply_->setObjectName(QStringLiteral("remoteVolumeApply"));
  vol_row->addWidget(new QLabel(QStringLiteral("音量"), audio_ctl));
  vol_row->addWidget(volume_, 1);
  vol_row->addWidget(volume_label_);
  vol_row->addWidget(volume_apply_);
  audio_ctl_layout->addLayout(vol_row);
  speaker_mute_ = new QCheckBox(QStringLiteral("扬声器静音"), audio_ctl);
  speaker_mute_->setObjectName(QStringLiteral("remoteSpeakerMuteCheck"));
  mic_mute_ = new QCheckBox(QStringLiteral("麦克风静音"), audio_ctl);
  mic_mute_->setObjectName(QStringLiteral("remoteMicMuteCheck"));
  speaker_power_ = new QCheckBox(QStringLiteral("扬声器输出"), audio_ctl);
  speaker_power_->setObjectName(QStringLiteral("remoteSpeakerPowerCheck"));
  auto* mute_row = new QHBoxLayout();
  mute_row->addWidget(speaker_mute_);
  mute_row->addWidget(mic_mute_);
  mute_row->addWidget(speaker_power_);
  mute_row->addStretch(1);
  audio_ctl_layout->addLayout(mute_row);
  aec_ = new QCheckBox(QStringLiteral("回声消除 AEC"), audio_ctl);
  aec_->setObjectName(QStringLiteral("remoteAecCheck"));
  ns_ = new QCheckBox(QStringLiteral("降噪 NS"), audio_ctl);
  ns_->setObjectName(QStringLiteral("remoteNsCheck"));
  agc_ = new QCheckBox(QStringLiteral("自动增益 AGC"), audio_ctl);
  agc_->setObjectName(QStringLiteral("remoteAgcCheck"));
  auto* proc_row = new QHBoxLayout();
  proc_row->addWidget(aec_);
  proc_row->addWidget(ns_);
  proc_row->addWidget(agc_);
  proc_row->addStretch(1);
  audio_ctl_layout->addLayout(proc_row);
  body_layout->addWidget(audio_ctl);
  body_layout->addStretch(1);

  connect(refresh_, &QPushButton::clicked, this, [this] {
    Emit(QStringLiteral("list"));
    Emit(QStringLiteral("status"));
  });
  connect(video_device_,
          QOverload<int>::of(&QComboBox::currentIndexChanged), this,
          [this](int) {
            if (syncing_ || !ready_) return;
            const QString id = video_device_->currentData().toString();
            if (id.isEmpty()) return;
            Emit(QStringLiteral("video.device"), {{QStringLiteral("id"), id}});
            Emit(QStringLiteral("video.caps"), {{QStringLiteral("id"), id}});
          });
  connect(profile_apply_, &QPushButton::clicked, this, [this] {
    if (syncing_ || !ready_) return;
    const QString data = profile_combo_->currentData().toString();
    const QStringList parts = data.split(QLatin1Char('x'));
    if (parts.size() != 3) return;
    Emit(QStringLiteral("video.profile"),
         {{QStringLiteral("width"), parts.at(0).toInt()},
          {QStringLiteral("height"), parts.at(1).toInt()},
          {QStringLiteral("fps"), parts.at(2).toInt()}});
  });
  connect(video_toggle_, &QPushButton::clicked, this, [this] {
    if (!ready_) return;
    Emit(video_enabled_ ? QStringLiteral("video.off")
                        : QStringLiteral("video.on"));
  });
  connect(audio_toggle_, &QPushButton::clicked, this, [this] {
    if (!ready_) return;
    Emit(audio_enabled_ ? QStringLiteral("audio.off")
                        : QStringLiteral("audio.on"));
  });
  connect(audio_in_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
          [this](int) {
            if (syncing_ || !ready_) return;
            const QString id = audio_in_->currentData().toString();
            if (id.isEmpty()) return;
            Emit(QStringLiteral("audio.in"), {{QStringLiteral("id"), id}});
          });
  connect(audio_out_, QOverload<int>::of(&QComboBox::currentIndexChanged),
          this, [this](int) {
            if (syncing_ || !ready_) return;
            const QString id = audio_out_->currentData().toString();
            if (id.isEmpty()) return;
            Emit(QStringLiteral("audio.out"), {{QStringLiteral("id"), id}});
          });
  connect(bitrate_apply_, &QPushButton::clicked, this, [this] {
    if (syncing_ || !ready_) return;
    Emit(QStringLiteral("video.bitrate"),
         {{QStringLiteral("kbps"), bitrate_->value()}});
  });
  connect(framerate_apply_, &QPushButton::clicked, this, [this] {
    if (syncing_ || !ready_) return;
    Emit(QStringLiteral("video.framerate"),
         {{QStringLiteral("fps"), encode_fps_->value()}});
  });
  connect(degradation_apply_, &QPushButton::clicked, this, [this] {
    if (syncing_ || !ready_) return;
    Emit(QStringLiteral("video.degradation"),
         {{QStringLiteral("mode"), degradation_->currentData().toString()}});
  });
  connect(keyframe_, &QPushButton::clicked, this, [this] {
    if (!ready_) return;
    Emit(QStringLiteral("video.keyframe"));
  });
  connect(volume_, &QSlider::valueChanged, this, [this](int value) {
    volume_label_->setText(QString::number(value));
  });
  connect(volume_apply_, &QPushButton::clicked, this, [this] {
    if (syncing_ || !ready_) return;
    Emit(QStringLiteral("audio.volume"),
         {{QStringLiteral("percent"), volume_->value()}});
  });
  connect(speaker_mute_, &QCheckBox::toggled, this, [this](bool on) {
    if (syncing_ || !ready_) return;
    Emit(QStringLiteral("audio.speaker_mute"),
         {{QStringLiteral("on"), on}});
  });
  connect(mic_mute_, &QCheckBox::toggled, this, [this](bool on) {
    if (syncing_ || !ready_) return;
    Emit(QStringLiteral("audio.mic_mute"), {{QStringLiteral("on"), on}});
  });
  connect(speaker_power_, &QCheckBox::toggled, this, [this](bool on) {
    if (syncing_ || !ready_) return;
    Emit(QStringLiteral("audio.speaker_power"),
         {{QStringLiteral("on"), on}});
  });
  auto emit_processing = [this](const QString& flag, bool on) {
    if (syncing_ || !ready_) return;
    Emit(QStringLiteral("audio.processing"),
         {{QStringLiteral("flag"), flag}, {QStringLiteral("on"), on}});
  };
  connect(aec_, &QCheckBox::toggled, this,
          [emit_processing](bool on) { emit_processing("aec", on); });
  connect(ns_, &QCheckBox::toggled, this,
          [emit_processing](bool on) { emit_processing("ns", on); });
  connect(agc_, &QCheckBox::toggled, this,
          [emit_processing](bool on) { emit_processing("agc", on); });
}

void RemoteDevicesPanel::Emit(const QString& op, const QVariantMap& params) {
  emit remoteRequested(op, params);
}

void RemoteDevicesPanel::applyState(const AppStateData& state) {
  syncing_ = true;

  const bool live = state.inCall && state.dcOpen;
  const bool supported = state.remote.supportedKnown && state.remote.supported;
  ready_ = live && supported && state.remote.permitted;

  QString reason;
  if (!state.inCall) {
    reason = QStringLiteral("未通话");
  } else if (!state.dcOpen) {
    reason = QStringLiteral("数据通道未打开");
  } else if (!state.remote.supportedKnown) {
    reason = QStringLiteral("正在与对端握手…");
  } else if (!state.remote.supported) {
    reason =
        state.remote.reason.isEmpty()
            ? QStringLiteral("对端不支持远端控制（或未运行 UI）")
            : QStringLiteral("远端不可用：%1").arg(state.remote.reason);
  } else if (!state.remote.permitted) {
    reason = QStringLiteral("对端已关闭远端控制");
  }
  state_->setText(reason.isEmpty() ? QStringLiteral("远端设备就绪") : reason);
  refresh_->setEnabled(live);
  body_->setEnabled(ready_);

  ApplyVideoDevices(state.remote.videoDevices);
  ApplyProfiles(state.remote.profiles);
  ApplyAudioDevices(audio_in_, state.remote.audioIn,
                    state.remote.status.audioInId, false);
  ApplyAudioDevices(audio_out_, state.remote.audioOut,
                    state.remote.status.audioOutId, true);

  bitrate_->setValue(state.remote.status.bitrateKbps);
  encode_fps_->setValue(state.remote.status.encodeFps);
  int deg_index = degradation_->findData(state.remote.status.degradation);
  degradation_->setCurrentIndex(deg_index >= 0 ? deg_index : 2);
  volume_->setValue(state.remote.status.speakerVolume);
  volume_label_->setText(QString::number(state.remote.status.speakerVolume));
  speaker_mute_->setChecked(state.remote.status.speakerMuted);
  mic_mute_->setChecked(state.remote.status.micMuted);
  speaker_power_->setChecked(state.remote.status.speakerEnabled);
  aec_->setChecked(state.remote.status.aec);
  ns_->setChecked(state.remote.status.ns);
  agc_->setChecked(state.remote.status.agc);

  video_enabled_ = state.remote.status.videoEnabled;
  audio_enabled_ = state.remote.status.audioEnabled;
  video_toggle_->setText(video_enabled_ ? QStringLiteral("关闭视频")
                                        : QStringLiteral("开启视频"));
  audio_toggle_->setText(audio_enabled_ ? QStringLiteral("关闭音频")
                                        : QStringLiteral("开启音频"));

  QString video_text = CapText(state.remote.status.videoDeviceName,
                               state.remote.status.videoDeviceId);
  if (state.remote.status.width > 0 && state.remote.status.height > 0) {
    video_text += QStringLiteral(" · %1×%2@%3")
                      .arg(state.remote.status.width)
                      .arg(state.remote.status.height)
                      .arg(state.remote.status.fps);
  }
  video_text += video_enabled_ ? QStringLiteral(" · 已开启")
                               : QStringLiteral(" · 已关闭");
  if (state.remote.status.bitrateKbps > 0) {
    video_text += QStringLiteral(" · 编码 %1kbps@%2fps")
                      .arg(state.remote.status.bitrateKbps)
                      .arg(state.remote.status.encodeFps);
  }
  video_status_->setText(QStringLiteral("当前：%1").arg(video_text));

  QString audio_text =
      CapText(state.remote.status.audioInName, state.remote.status.audioInId);
  const QString out_text = CapText(state.remote.status.audioOutName,
                                   state.remote.status.audioOutId);
  audio_text += QStringLiteral(" · 输出 %1").arg(out_text);
  audio_text += audio_enabled_ ? QStringLiteral(" · 已开启")
                               : QStringLiteral(" · 已关闭");
  if (state.remote.status.micMuted) {
    audio_text += QStringLiteral(" · 麦克风静音");
  }
  if (state.remote.status.speakerMuted) {
    audio_text += QStringLiteral(" · 扬声器静音");
  }
  if (!state.remote.status.speakerEnabled) {
    audio_text += QStringLiteral(" · 扬声器关闭");
  }
  audio_status_->setText(QStringLiteral("当前：%1").arg(audio_text));

  syncing_ = false;
}

void RemoteDevicesPanel::ApplyVideoDevices(
    const QVector<RemoteDeviceInfo>& devices) {
  QStringList ids;
  for (const auto& device : devices) ids.append(device.id);
  QStringList current;
  for (int i = 0; i < video_device_->count(); ++i) {
    current.append(video_device_->itemData(i).toString());
  }
  if (ids != current) {
    video_device_->clear();
    for (const auto& device : devices) {
      video_device_->addItem(device.name.isEmpty() ? device.id : device.name,
                             device.id);
    }
  }
}

void RemoteDevicesPanel::ApplyProfiles(
    const QVector<VideoProfileOption>& profiles) {
  QStringList data;
  for (const auto& profile : profiles) {
    data.append(QStringLiteral("%1x%2x%3")
                    .arg(profile.width)
                    .arg(profile.height)
                    .arg(profile.fps));
  }
  QStringList current;
  for (int i = 0; i < profile_combo_->count(); ++i) {
    current.append(profile_combo_->itemData(i).toString());
  }
  if (data != current) {
    profile_combo_->clear();
    for (int i = 0; i < profiles.size(); ++i) {
      profile_combo_->addItem(QStringLiteral("%1×%2@%3")
                                  .arg(profiles.at(i).width)
                                  .arg(profiles.at(i).height)
                                  .arg(profiles.at(i).fps),
                              data.at(i));
    }
  }
}

void RemoteDevicesPanel::ApplyAudioDevices(QComboBox* combo,
                                           const QVector<RemoteAudioDevice>& list,
                                           const QString& current,
                                           bool output) {
  QStringList ids;
  ids.append(output ? QStringLiteral("default") : QString());
  for (const auto& device : list) ids.append(device.id);
  QStringList existing;
  for (int i = 0; i < combo->count(); ++i) {
    existing.append(combo->itemData(i).toString());
  }
  if (ids != existing) {
    combo->clear();
    combo->addItem(QStringLiteral("系统默认"),
                   output ? QStringLiteral("default") : QString());
    for (const auto& device : list) {
      QString label = DeviceLabel(device.name, device.id);
      if (device.availability == "no") {
        label += QStringLiteral("（不可用）");
      }
      if (device.isDefault) label += QStringLiteral("（默认）");
      combo->addItem(label, device.id);
    }
  }
  const QString want =
      output && current.isEmpty() ? QStringLiteral("default") : current;
  const int index = combo->findData(want);
  combo->setCurrentIndex(index >= 0 ? index : 0);
}
