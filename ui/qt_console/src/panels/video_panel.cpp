#include "video_panel.h"

#include "device_label.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

VideoPanel::VideoPanel(QWidget* parent) : QWidget(parent) {
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(8, 8, 8, 8);
  layout->setSpacing(8);

  status_ = new QLabel(this);
  status_->setObjectName(QStringLiteral("videoStatus"));
  status_->setStyleSheet(
      "QLabel { color:#E6EDF3; font-size:15px; padding:6px 8px;"
      " background:#161B22; border:1px solid #2B3542; border-radius:4px; }");
  layout->addWidget(status_);

  toggle_ = new QPushButton(QStringLiteral("开启视频"), this);
  toggle_->setObjectName(QStringLiteral("videoToggle"));
  layout->addWidget(toggle_);

  auto* capture_box = new QGroupBox(QStringLiteral("采集"), this);
  auto* capture_form = new QFormLayout(capture_box);
  device_ = new QComboBox(capture_box);
  device_->setObjectName(QStringLiteral("videoDeviceCombo"));
  capture_form->addRow(QStringLiteral("设备"), device_);

  auto* profile_row = new QHBoxLayout();
  profile_combo_ = new QComboBox(capture_box);
  profile_combo_->setObjectName(QStringLiteral("profileCombo"));
  profile_apply_ = new QPushButton(QStringLiteral("应用档位"), capture_box);
  profile_apply_->setObjectName(QStringLiteral("profileApply"));
  profile_row->addWidget(profile_combo_, 1);
  profile_row->addWidget(profile_apply_);
  capture_form->addRow(QStringLiteral("档位"), profile_row);
  layout->addWidget(capture_box);

  auto* encode_box = new QGroupBox(QStringLiteral("编码"), this);
  auto* encode_form = new QFormLayout(encode_box);
  auto* bitrate_row = new QHBoxLayout();
  bitrate_ = new QSpinBox(encode_box);
  bitrate_->setObjectName(QStringLiteral("bitrateSpin"));
  bitrate_->setRange(50, 20000);
  bitrate_->setSuffix(QStringLiteral(" kbps"));
  bitrate_apply_ = new QPushButton(QStringLiteral("应用"), encode_box);
  bitrate_apply_->setObjectName(QStringLiteral("bitrateApply"));
  bitrate_row->addWidget(bitrate_);
  bitrate_row->addWidget(bitrate_apply_);
  bitrate_row->addStretch(1);
  encode_form->addRow(QStringLiteral("码率"), bitrate_row);

  auto* fps_row = new QHBoxLayout();
  encode_fps_ = new QSpinBox(encode_box);
  encode_fps_->setObjectName(QStringLiteral("framerateSpin"));
  encode_fps_->setRange(1, 120);
  encode_fps_->setSuffix(QStringLiteral(" fps"));
  framerate_apply_ = new QPushButton(QStringLiteral("应用"), encode_box);
  framerate_apply_->setObjectName(QStringLiteral("framerateApply"));
  fps_row->addWidget(encode_fps_);
  fps_row->addWidget(framerate_apply_);
  fps_row->addStretch(1);
  encode_form->addRow(QStringLiteral("帧率"), fps_row);

  auto* deg_row = new QHBoxLayout();
  degradation_ = new QComboBox(encode_box);
  degradation_->setObjectName(QStringLiteral("degradationCombo"));
  degradation_->addItems({"balanced", "maintain_framerate",
                          "maintain_resolution"});
  degradation_apply_ = new QPushButton(QStringLiteral("应用"), encode_box);
  degradation_apply_->setObjectName(QStringLiteral("degradationApply"));
  deg_row->addWidget(degradation_);
  deg_row->addWidget(degradation_apply_);
  deg_row->addStretch(1);
  encode_form->addRow(QStringLiteral("降级"), deg_row);
  layout->addWidget(encode_box);

  auto* misc_box = new QGroupBox(QStringLiteral("统计与渲染"), this);
  auto* misc_layout = new QVBoxLayout(misc_box);
  auto* stats_row = new QHBoxLayout();
  keyframe_ = new QPushButton(QStringLiteral("强制关键帧"), misc_box);
  keyframe_->setObjectName(QStringLiteral("keyframeButton"));
  render_refresh_ = new QPushButton(QStringLiteral("刷新段名"), misc_box);
  render_refresh_->setObjectName(QStringLiteral("renderRefresh"));
  stats_row->addWidget(keyframe_);
  stats_row->addWidget(render_refresh_);
  stats_row->addStretch(1);
  misc_layout->addLayout(stats_row);
  render_info_ = new QLabel(QStringLiteral("渲染段：未接入"), misc_box);
  render_info_->setObjectName(QStringLiteral("renderInfo"));
  render_info_->setWordWrap(true);
  render_info_->setStyleSheet("QLabel { color:#8B98A5; }");
  misc_layout->addWidget(render_info_);
  stats_info_ = new QLabel(QString(), misc_box);
  stats_info_->setObjectName(QStringLiteral("videoStatsInfo"));
  stats_info_->setStyleSheet("QLabel { color:#8B98A5; font-size:12px; }");
  misc_layout->addWidget(stats_info_);
  layout->addWidget(misc_box);
  layout->addStretch(1);

  connect(toggle_, &QPushButton::clicked, this, [this] {
    Emit(video_enabled_ ? "video_off" : "video_on");
  });
  connect(device_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
          [this](int) {
            if (syncing_) return;
            const QString id = device_->currentData().toString();
            if (id.isEmpty()) return;
            Emit("set_video_device", {{"id", id}});
            // 选定摄像头后立即拉能力，档位列表由能力决定。
            Emit("get_video_device_capabilities", {{"id", id}});
          });
  connect(profile_apply_, &QPushButton::clicked, this, [this] {
    const QVariantList option = profile_combo_->currentData().toList();
    if (option.size() != 3) return;
    Emit("set_video_profile", {{"width", option.at(0).toInt()},
                               {"height", option.at(1).toInt()},
                               {"fps", option.at(2).toInt()}});
  });
  connect(bitrate_apply_, &QPushButton::clicked, this, [this] {
    Emit("set_bitrate", {{"kbps", bitrate_->value()}});
  });
  connect(framerate_apply_, &QPushButton::clicked, this, [this] {
    Emit("set_framerate", {{"fps", encode_fps_->value()}});
  });
  connect(degradation_apply_, &QPushButton::clicked, this, [this] {
    Emit("set_degradation", {{"mode", degradation_->currentText()}});
  });
  connect(keyframe_, &QPushButton::clicked, this,
          [this] { Emit("request_keyframe"); });
  connect(render_refresh_, &QPushButton::clicked, this, [this] {
    Emit("get_video_render", {{"channel", QStringLiteral("remote")}});
    Emit("get_video_render", {{"channel", QStringLiteral("local")}});
  });

  applyState(AppStateData{});
}

void VideoPanel::Emit(const QString& cmd, const QVariantMap& params) {
  emit commandRequested(cmd, params);
}

void VideoPanel::applyState(const AppStateData& state) {
  syncing_ = true;
  video_enabled_ = state.videoEnabled;
  socket_connected_ = state.socketConnected;
  in_call_ = state.inCall;

  toggle_->setText(video_enabled_ ? QStringLiteral("关闭视频")
                                  : QStringLiteral("开启视频"));
  toggle_->setEnabled(socket_connected_);

  const QString current_device = device_->currentData().toString();
  device_->clear();
  for (const auto& dev : state.videoDevices) {
    QString label = DeviceLabel(dev.name, dev.id);
    if (dev.synthetic) label += QStringLiteral("（合成）");
    device_->addItem(label, dev.id);
    device_->setItemData(device_->count() - 1, dev.id, Qt::ToolTipRole);
    if (dev.id == state.videoDeviceId) {
      device_->setCurrentIndex(device_->count() - 1);
    }
  }
  if (device_->currentIndex() < 0 && !current_device.isEmpty()) {
    const int index = device_->findData(current_device);
    if (index >= 0) device_->setCurrentIndex(index);
  }
  device_->setEnabled(socket_connected_);

  // 档位列表来自设备能力（selectable 的尺寸+帧率组合）。
  profile_combo_->clear();
  for (const auto& option : state.videoProfiles) {
    profile_combo_->addItem(
        QStringLiteral("%1×%2@%3")
            .arg(option.width)
            .arg(option.height)
            .arg(option.fps),
        QVariantList{option.width, option.height, option.fps});
  }
  if (state.captureWidth > 0 && profile_combo_->count() > 0) {
    for (int i = 0; i < profile_combo_->count(); ++i) {
      const QVariantList value = profile_combo_->itemData(i).toList();
      if (value.size() == 3 && value.at(0).toInt() == state.captureWidth &&
          value.at(1).toInt() == state.captureHeight &&
          value.at(2).toInt() == state.captureFps) {
        profile_combo_->setCurrentIndex(i);
        break;
      }
    }
  }
  if (state.bitrateKbps > 0) bitrate_->setValue(state.bitrateKbps);
  if (state.encodeFps > 0) encode_fps_->setValue(state.encodeFps);
  if (!state.degradation.isEmpty()) {
    const int index = degradation_->findText(state.degradation);
    if (index >= 0) degradation_->setCurrentIndex(index);
  }

  // 档位空闲可设（后端支持）；编码参数/关键帧仍需通话中。
  profile_combo_->setEnabled(socket_connected_ && profile_combo_->count() > 0);
  profile_apply_->setEnabled(socket_connected_ && profile_combo_->count() > 0);
  // 编码参数与关键帧在 daemon 侧只允许通话中设置。
  const bool encode_ok = video_enabled_ && in_call_;
  bitrate_->setEnabled(encode_ok);
  bitrate_apply_->setEnabled(encode_ok);
  encode_fps_->setEnabled(encode_ok);
  framerate_apply_->setEnabled(encode_ok);
  degradation_->setEnabled(encode_ok);
  degradation_apply_->setEnabled(encode_ok);
  keyframe_->setEnabled(encode_ok);

  QString text = video_enabled_ ? QStringLiteral("视频已开启")
                                : QStringLiteral("视频已关闭");
  if (video_enabled_ && state.captureWidth > 0) {
    text += QStringLiteral(" · 采集 %1×%2@%3")
                .arg(state.captureWidth)
                .arg(state.captureHeight)
                .arg(state.captureFps);
  }
  if (video_enabled_ && state.encodeWidth > 0) {
    text += QStringLiteral(" · 编码 %1×%2@%3 %4kbps")
                .arg(state.encodeWidth)
                .arg(state.encodeHeight)
                .arg(state.encodeFps)
                .arg(state.bitrateKbps);
  }
  status_->setText(text);

  QString render = QStringLiteral("渲染段：");
  render += state.remoteShmReady && !state.remoteShm.isEmpty()
                ? QStringLiteral("remote=%1").arg(state.remoteShm)
                : QStringLiteral("remote=未接入");
  render += QStringLiteral("  ");
  render += state.localShmReady && !state.localShm.isEmpty()
                ? QStringLiteral("local=%1").arg(state.localShm)
                : QStringLiteral("local=未接入");
  render_info_->setText(render);
  if (state.actualBitrateBps > 0 || state.actualFps > 0) {
    stats_info_->setText(
        QStringLiteral("实测 %1 kbps · %2 fps")
            .arg(state.actualBitrateBps / 1000)
            .arg(state.actualFps));
  } else {
    stats_info_->clear();
  }
  syncing_ = false;
}
