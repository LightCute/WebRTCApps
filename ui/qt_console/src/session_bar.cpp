#include "session_bar.h"

#include <QComboBox>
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

QLabel* MakeLabel(const QString& text) {
  auto* label = new QLabel(text);
  label->setStyleSheet("QLabel { color:#8B98A5; }");
  return label;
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
  socket_edit_->setMinimumWidth(160);
  socket_edit_->setMaximumWidth(240);
  layout->addWidget(socket_edit_);

  connect_button_ = new QPushButton(QStringLiteral("连接"), this);
  connect_button_->setObjectName(QStringLiteral("connectButton"));
  layout->addWidget(connect_button_);

  layout->addSpacing(8);
  layout->addWidget(MakeLabel(QStringLiteral("服务器")));
  server_edit_ = new QLineEdit(this);
  server_edit_->setObjectName(QStringLiteral("serverEdit"));
  server_edit_->setPlaceholderText(QStringLiteral("ip:port"));
  server_edit_->setMinimumWidth(110);
  server_edit_->setMaximumWidth(160);
  layout->addWidget(server_edit_);

  layout->addWidget(MakeLabel(QStringLiteral("名字")));
  name_edit_ = new QLineEdit(this);
  name_edit_->setObjectName(QStringLiteral("nameEdit"));
  name_edit_->setMinimumWidth(80);
  name_edit_->setMaximumWidth(120);
  layout->addWidget(name_edit_);

  register_button_ = new QPushButton(QStringLiteral("注册"), this);
  register_button_->setObjectName(QStringLiteral("registerButton"));
  layout->addWidget(register_button_);

  layout->addSpacing(8);
  roster_combo_ = new QComboBox(this);
  roster_combo_->setObjectName(QStringLiteral("rosterCombo"));
  roster_combo_->setMinimumWidth(110);
  roster_combo_->setMaximumWidth(180);
  layout->addWidget(roster_combo_);

  refresh_button_ = new QPushButton(QStringLiteral("刷新"), this);
  refresh_button_->setObjectName(QStringLiteral("refreshButton"));
  layout->addWidget(refresh_button_);

  call_button_ = new QPushButton(QStringLiteral("呼叫"), this);
  call_button_->setObjectName(QStringLiteral("callButton"));
  layout->addWidget(call_button_);

  hangup_button_ = new QPushButton(QStringLiteral("挂断"), this);
  hangup_button_->setObjectName(QStringLiteral("hangupButton"));
  layout->addWidget(hangup_button_);

  layout->addStretch(1);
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
  connect(register_button_, &QPushButton::clicked, this,
          &SessionBar::OnRegisterClicked);
  connect(call_button_, &QPushButton::clicked, this,
          &SessionBar::OnCallClicked);
  connect(hangup_button_, &QPushButton::clicked, this,
          &SessionBar::hangupRequested);
  connect(refresh_button_, &QPushButton::clicked, this,
          &SessionBar::refreshRosterRequested);
  connect(roster_combo_,
          QOverload<int>::of(&QComboBox::currentIndexChanged), this,
          [this](int) { UpdateCallEnabled(); });

  applyState(AppStateData{});
}

QString SessionBar::socketPath() const {
  return socket_edit_->text().trimmed();
}

QString SessionBar::server() const {
  return server_edit_->text().trimmed();
}

QString SessionBar::clientName() const {
  return name_edit_->text().trimmed();
}

void SessionBar::setSocketPath(const QString& path) {
  socket_edit_->setText(path);
}

void SessionBar::setServer(const QString& server) {
  server_edit_->setText(server);
}

void SessionBar::setClientName(const QString& name) {
  name_edit_->setText(name);
}

void SessionBar::OnConnectClicked() {
  if (connected_) {
    emit disconnectRequested();
  } else {
    emit connectRequested(socketPath());
  }
}

void SessionBar::OnRegisterClicked() {
  emit registerRequested(server(), clientName());
}

void SessionBar::OnCallClicked() {
  const int peer = roster_combo_->currentData().toInt();
  if (peer > 0) emit callRequested(peer);
}

void SessionBar::UpdateCallEnabled() {
  bool idle = false;
  if (roster_combo_->currentIndex() >= 0) {
    idle = roster_combo_->currentData().toInt() > 0 &&
           roster_combo_->itemData(roster_combo_->currentIndex(),
                                   Qt::UserRole + 1)
                   .toString() == "idle";
  }
  call_button_->setEnabled(connected_ && signed_in_ && !in_call_ && idle);
}

void SessionBar::UpdateRoster(const QVector<PeerInfo>& roster, int myId) {
  const int previous = roster_combo_->currentData().toInt();
  roster_combo_->blockSignals(true);
  roster_combo_->clear();
  int restore = -1;
  for (const auto& peer : roster) {
    if (peer.id == myId) continue;
    const QString text = QStringLiteral("%1 (#%2, %3)")
                             .arg(peer.name)
                             .arg(peer.id)
                             .arg(peer.state);
    roster_combo_->addItem(text, peer.id);
    roster_combo_->setItemData(roster_combo_->count() - 1, peer.state,
                               Qt::UserRole + 1);
    if (peer.id == previous) restore = roster_combo_->count() - 1;
  }
  if (restore >= 0) roster_combo_->setCurrentIndex(restore);
  roster_combo_->blockSignals(false);
  UpdateCallEnabled();
}

void SessionBar::SetChip(QLabel* chip, const QString& text, const char* color) {
  chip->setText(text);
  chip->setStyleSheet(
      QStringLiteral(
          "QLabel { color:%1; background:#161B22; border:1px solid #2B3542;"
          " border-radius:8px; padding:0px 5px; font-size:12px; }")
          .arg(QLatin1String(color)));
}

void SessionBar::applyState(const AppStateData& state) {
  connected_ = state.socketConnected;
  signed_in_ = state.signedIn;
  in_call_ = state.inCall;
  my_id_ = state.myId;

  dot_->setStyleSheet(connected_ ? "QLabel { color:#3FB950; }"
                                 : "QLabel { color:#F85149; }");
  connect_button_->setText(connected_ ? QStringLiteral("断开")
                                      : QStringLiteral("连接"));
  socket_edit_->setEnabled(!connected_);
  server_edit_->setEnabled(!signed_in_);
  name_edit_->setEnabled(!signed_in_);
  register_button_->setEnabled(connected_ && !signed_in_ &&
                               state.statusReceived);
  refresh_button_->setEnabled(connected_ && signed_in_);
  hangup_button_->setEnabled(in_call_);

  UpdateRoster(state.roster, state.myId);

  if (!connected_) {
    SetChip(signaling_chip_, QStringLiteral("信令 –"), "#8B98A5");
  } else if (signed_in_) {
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
  UpdateCallEnabled();
}
