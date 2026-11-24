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

namespace {

QString RenderLine(const QString& channel, const RenderInfo& info) {
  QString text = channel + QStringLiteral("  ");
  if (info.name.isEmpty() && !info.present) {
    return text + QStringLiteral("未接入");
  }
  text += info.name;
  if (!info.format.isEmpty()) text += QStringLiteral(" · ") + info.format;
  if (info.width > 0 && info.height > 0) {
    text += QStringLiteral(" · %1×%2").arg(info.width).arg(info.height);
  }
  if (info.slotSize > 0 && info.slotCount > 0) {
    text += QStringLiteral(" · %1MB × %2")
                .arg(info.slotSize / 1048576.0, 0, 'f', 1)
                .arg(info.slotCount);
  }
  text += info.ready ? QStringLiteral(" · ready") : QStringLiteral(" · 停止");
  return text;
}

}  // namespace

VideoPanel::VideoPanel(QWidget* parent) : QWidget(parent) {
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(8, 8, 8, 8);
  layout->setSpacing(8);

  status_ = new QLabel(this);
  status_->setObjectName(QStringLiteral("videoStatus"));
  status_->setWordWrap(true);
  status_->setStyleSheet(
      "QLabel { color:#E6EDF3; font-size:15px; padding:6px 8px;"
      " background:#161B22; border:1px solid #2B3542; border-radius:4px; }");
  layout->addWidget(status_);

  auto* capture_box = new QGroupBox(QStringLiteral("采集设置"), this);
  auto* capture_layout = new QVBoxLayout(capture_box);
  toggle_ = new QPushButton(QStringLiteral("开启视频"), capture_box);
  toggle_->setObjectName(QStringLiteral("videoToggle"));
  capture_layout->addWidget(toggle_, 0, Qt::AlignLeft);

  auto* render_row = new QHBoxLayout();
  remote_render_ = new QCheckBox(QStringLiteral("远端渲染"), capture_box);
  remote_render_->setObjectName(QStringLiteral("renderRemoteCheck"));
  remote_render_->setChecked(true);
  local_render_ = new QCheckBox(QStringLiteral("本地渲染"), capture_box);
  local_render_->setObjectName(QStringLiteral("renderLocalCheck"));
  local_render_->setChecked(true);
  render_row->addWidget(remote_render_);
  render_row->addWidget(local_render_);
  render_row->addStretch(1);
  capture_layout->addLayout(render_row);

  auto* capture_form = new QFormLayout();
  device_ = new QComboBox(capture_box);
  device_->setObjectName(QStringLiteral("videoDeviceCombo"));
  capture_form->addRow(QStringLiteral("设备"), device_);

  device_info_ = new QLabel(capture_box);
  device_info_->setObjectName(QStringLiteral("videoDeviceInfo"));
  device_info_->setWordWrap(true);
  device_info_->setStyleSheet("QLabel { color:#8B98A5; }");
  capture_form->addRow(QString(), device_info_);

  auto* profile_row = new QHBoxLayout();
  profile_combo_ = new QComboBox(capture_box);
  profile_combo_->setObjectName(QStringLiteral("profileCombo"));
  profile_apply_ = new QPushButton(QStringLiteral("应用档位"), capture_box);
  profile_apply_->setObjectName(QStringLiteral("profileApply"));
  profile_row->addWidget(profile_combo_, 1);
  profile_row->addWidget(profile_apply_);
  capture_form->addRow(QStringLiteral("档位"), profile_row);

  auto* bitrate_row = new QHBoxLayout();
  bitrate_ = new QSpinBox(capture_box);
  bitrate_->setObjectName(QStringLiteral("bitrateSpin"));
  // 后端只要求 >0，不能用 50 当下限把用户输入的 10 夹掉。
  bitrate_->setRange(1, 20000);
  bitrate_->setSuffix(QStringLiteral(" kbps"));
  bitrate_apply_ = new QPushButton(QStringLiteral("应用"), capture_box);
  bitrate_apply_->setObjectName(QStringLiteral("bitrateApply"));
  bitrate_row->addWidget(bitrate_);
  bitrate_row->addWidget(bitrate_apply_);
  bitrate_row->addStretch(1);
  capture_form->addRow(QStringLiteral("码率"), bitrate_row);

  auto* fps_row = new QHBoxLayout();
  encode_fps_ = new QSpinBox(capture_box);
  encode_fps_->setObjectName(QStringLiteral("framerateSpin"));
  encode_fps_->setRange(1, 120);
  encode_fps_->setSuffix(QStringLiteral(" fps"));
  framerate_apply_ = new QPushButton(QStringLiteral("应用"), capture_box);
  framerate_apply_->setObjectName(QStringLiteral("framerateApply"));
  fps_row->addWidget(encode_fps_);
  fps_row->addWidget(framerate_apply_);
  fps_row->addStretch(1);
  capture_form->addRow(QStringLiteral("帧率"), fps_row);

  auto* deg_row = new QHBoxLayout();
  degradation_ = new QComboBox(capture_box);
  degradation_->setObjectName(QStringLiteral("degradationCombo"));
  degradation_->addItems({"balanced", "maintain_framerate",
                          "maintain_resolution"});
  degradation_apply_ = new QPushButton(QStringLiteral("应用"), capture_box);
  degradation_apply_->setObjectName(QStringLiteral("degradationApply"));
  deg_row->addWidget(degradation_);
  deg_row->addWidget(degradation_apply_);
  deg_row->addStretch(1);
  capture_form->addRow(QStringLiteral("降级"), deg_row);
  capture_layout->addLayout(capture_form);

  keyframe_ = new QPushButton(QStringLiteral("强制关键帧"), capture_box);
  keyframe_->setObjectName(QStringLiteral("keyframeButton"));
  capture_layout->addWidget(keyframe_, 0, Qt::AlignLeft);
  layout->addWidget(capture_box);

  auto* render_box = new QGroupBox(QStringLiteral("渲染"), this);
  auto* render_layout = new QVBoxLayout(render_box);
  render_info_ = new QLabel(QStringLiteral("remote  未接入\nlocal  未接入"),
                            render_box);
  render_info_->setObjectName(QStringLiteral("renderInfo"));
  render_info_->setWordWrap(true);
  render_info_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  render_info_->setStyleSheet("QLabel { color:#8B98A5; }");
  render_layout->addWidget(render_info_);
  layout->addWidget(render_box);
  layout->addStretch(1);

  connect(toggle_, &QPushButton::clicked, this, [this] {
    Emit(video_enabled_ ? "video_off" : "video_on");
  });
  connect(remote_render_, &QCheckBox::toggled, this,
          &VideoPanel::remoteRenderToggled);
  connect(local_render_, &QCheckBox::toggled, this,
          &VideoPanel::localRenderToggled);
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

  applyState(AppStateData{});
}

void VideoPanel::Emit(const QString& cmd, const QVariantMap& params) {
  emit commandRequested(cmd, params);
}

void VideoPanel::setRemoteRenderEnabled(bool on) {
  remote_render_->blockSignals(true);
  remote_render_->setChecked(on);
  remote_render_->blockSignals(false);
}

void VideoPanel::setLocalRenderEnabled(bool on) {
  local_render_->blockSignals(true);
  local_render_->setChecked(on);
  local_render_->blockSignals(false);
}

void VideoPanel::applyState(const AppStateData& state) {
  syncing_ = true;
  video_enabled_ = state.videoEnabled;
  socket_connected_ = state.socketConnected;
  in_call_ = state.inCall;

  toggle_->setText(video_enabled_ ? QStringLiteral("关闭视频")
                                  : QStringLiteral("开启视频"));
  toggle_->setEnabled(socket_connected_);
  remote_render_->setEnabled(socket_connected_);
  local_render_->setEnabled(socket_connected_);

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

  // 当前设备信息直接来自 video_params，不依赖设备清单里刚好有这一项。
  if (state.videoDeviceId.isEmpty()) {
    device_info_->setText(QStringLiteral("–"));
  } else {
    QString info = QStringLiteral("名称 %1 · ID %2 · %3")
                       .arg(state.videoDeviceName.isEmpty()
                                ? QStringLiteral("–")
                                : state.videoDeviceName)
                       .arg(state.videoDeviceId)
                       .arg(state.videoDeviceSynthetic
                                ? QStringLiteral("合成设备")
                                : QStringLiteral("真实设备"));
    device_info_->setText(info);
    device_info_->setToolTip(state.videoDeviceId);
  }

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
  // 正在编辑时不要被无关事件回写覆盖；失焦后由下一次状态更新纠正。
  if (state.bitrateKbps > 0 && !bitrate_->hasFocus()) {
    bitrate_->setValue(state.bitrateKbps);
  }
  if (state.encodeFps > 0 && !encode_fps_->hasFocus()) {
    encode_fps_->setValue(state.encodeFps);
  }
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

  // 状态行只反映「开关 + 当前设备 + 采集档位」；编码参数在下方表单里，
  // 避免把未随采集档位变化的编码分辨率混进这一行造成“没更新”的错觉。
  QString text = video_enabled_ ? QStringLiteral("视频已开启")
                                : QStringLiteral("视频已关闭");
  const QString device_label = state.videoDeviceName.isEmpty()
                                   ? state.videoDeviceId
                                   : state.videoDeviceName;
  if (!device_label.isEmpty()) {
    text += QStringLiteral(" · ") + device_label;
  }
  if (state.captureWidth > 0) {
    text += QStringLiteral(" · 档位 %1×%2@%3")
                .arg(state.captureWidth)
                .arg(state.captureHeight)
                .arg(state.captureFps);
    if (!state.captureFormat.isEmpty()) {
      text += QStringLiteral(" · ") + state.captureFormat;
    }
  }
  if (state.inCall) {
    text += QStringLiteral(" · 通话中");
  }
  status_->setText(text);

  render_info_->setText(
      RenderLine(QStringLiteral("remote"), state.remoteRender) +
      QStringLiteral("\n") +
      RenderLine(QStringLiteral("local"), state.localRender));
  syncing_ = false;
}
