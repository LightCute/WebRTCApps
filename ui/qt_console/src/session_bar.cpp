#include "session_bar.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>

namespace {

QLabel* MakeChip() {
  auto* chip = new QLabel();
  chip->setStyleSheet(
      "QLabel { color:#8B98A5; background:#161B22; border:1px solid #2B3542;"
      " border-radius:8px; padding:0px 5px; font-size:12px; }");
  return chip;
}

}  // namespace

SessionBar::SessionBar(QWidget* parent) : QWidget(parent) {
  auto* layout = new QHBoxLayout(this);
  layout->setContentsMargins(8, 4, 8, 4);
  layout->setSpacing(4);

  dot_ = new QLabel(QStringLiteral("●"));
  dot_->setObjectName(QStringLiteral("connectionDot"));
  dot_->setStyleSheet("QLabel { color:#F85149; }");
  layout->addWidget(dot_);

  socket_edit_ = new QLineEdit(this);
  socket_edit_->setObjectName(QStringLiteral("socketEdit"));
  socket_edit_->setPlaceholderText(QStringLiteral("/tmp/webrtc_engine.sock"));
  socket_edit_->setMinimumWidth(200);
  socket_edit_->setMaximumWidth(320);
  layout->addWidget(socket_edit_);

  connect_button_ = new QPushButton(QStringLiteral("连接"), this);
  connect_button_->setObjectName(QStringLiteral("connectButton"));
  layout->addWidget(connect_button_);

  layout->addStretch(1);

  log_toggle_ = new QPushButton(QStringLiteral("日志"), this);
  log_toggle_->setObjectName(QStringLiteral("toggleLogPane"));
  log_toggle_->setCheckable(true);
  log_toggle_->setChecked(true);
  log_toggle_->setToolTip(QStringLiteral("收起/展开日志栏（F9）"));
  layout->addWidget(log_toggle_);
  tabs_toggle_ = new QPushButton(QStringLiteral("配置"), this);
  tabs_toggle_->setObjectName(QStringLiteral("toggleTabsPane"));
  tabs_toggle_->setCheckable(true);
  tabs_toggle_->setChecked(true);
  tabs_toggle_->setToolTip(QStringLiteral("收起/展开配置页（F10）"));
  layout->addWidget(tabs_toggle_);

  connect(log_toggle_, &QPushButton::toggled, this,
          &SessionBar::logPaneToggled);
  connect(tabs_toggle_, &QPushButton::toggled, this,
          &SessionBar::tabsPaneToggled);

  signaling_chip_ = MakeChip();
  dc_chip_ = MakeChip();
  video_chip_ = MakeChip();
  audio_chip_ = MakeChip();
  speaker_chip_ = MakeChip();
  layout->addWidget(signaling_chip_);
  layout->addWidget(dc_chip_);
  layout->addWidget(video_chip_);
  layout->addWidget(audio_chip_);
  layout->addWidget(speaker_chip_);

  connect(connect_button_, &QPushButton::clicked, this,
          &SessionBar::OnConnectClicked);

  applyState(AppStateData{});
}

void SessionBar::setLogPaneVisible(bool visible) {
  if (log_toggle_ == nullptr) return;
  const QSignalBlocker blocker(log_toggle_);
  log_toggle_->setChecked(visible);
}

void SessionBar::setTabsPaneVisible(bool visible) {
  if (tabs_toggle_ == nullptr) return;
  const QSignalBlocker blocker(tabs_toggle_);
  tabs_toggle_->setChecked(visible);
}

QString SessionBar::socketPath() const {
  return socket_edit_->text().trimmed();
}

void SessionBar::setSocketPath(const QString& path) {
  socket_edit_->setText(path);
}

void SessionBar::OnConnectClicked() {
  if (connected_) {
    emit disconnectRequested();
  } else {
    emit connectRequested(socketPath());
  }
}

void SessionBar::applyState(const AppStateData& state) {
  connected_ = state.socketConnected;

  dot_->setStyleSheet(connected_ ? "QLabel { color:#3FB950; }"
                                 : "QLabel { color:#F85149; }");
  connect_button_->setText(connected_ ? QStringLiteral("断开")
                                      : QStringLiteral("连接"));
  socket_edit_->setEnabled(!connected_);

  if (!connected_) {
    SetChip(signaling_chip_, QStringLiteral("信令 –"), "#8B98A5");
  } else if (state.signedIn) {
    SetChip(signaling_chip_,
            QStringLiteral("信令 #%1").arg(state.myId), "#3FB950");
  } else {
    SetChip(signaling_chip_, QStringLiteral("信令 未登录"), "#D29922");
  }
  SetChip(dc_chip_, state.dcOpen ? QStringLiteral("DC open")
                                 : QStringLiteral("DC –"),
          state.dcOpen ? "#3FB950" : "#8B98A5");
  SetChip(video_chip_,
          state.videoEnabled ? QStringLiteral("视频 on")
                             : QStringLiteral("视频 off"),
          state.videoEnabled ? "#3FB950" : "#8B98A5");
  SetChip(audio_chip_,
          state.audioEnabled ? QStringLiteral("音频 on")
                             : QStringLiteral("音频 off"),
          state.audioEnabled ? "#3FB950" : "#8B98A5");
  if (!state.speakerEnabled) {
    SetChip(speaker_chip_, QStringLiteral("扬声 off"), "#8B98A5");
  } else if (state.speakerMuted) {
    SetChip(speaker_chip_, QStringLiteral("扬声 静音"), "#D29922");
  } else {
    SetChip(speaker_chip_, QStringLiteral("扬声 on"), "#3FB950");
  }
}

void SessionBar::SetChip(QLabel* chip, const QString& text, const char* color) {
  chip->setText(text);
  chip->setStyleSheet(
      QStringLiteral(
          "QLabel { color:%1; background:#161B22; border:1px solid #2B3542;"
          " border-radius:8px; padding:0px 5px; font-size:12px; }")
          .arg(QLatin1String(color)));
}
