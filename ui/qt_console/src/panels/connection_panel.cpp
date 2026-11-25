#include "connection_panel.h"

#include <QComboBox>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>

ConnectionPanel::ConnectionPanel(QWidget* parent) : QWidget(parent) {
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(6, 6, 6, 6);
  layout->setSpacing(6);

  // 链路状态条：仅断开重试/同步时可见。
  auto* banner_row = new QHBoxLayout();
  banner_ = new QLabel(this);
  banner_->setObjectName(QStringLiteral("linkBanner"));
  banner_->setWordWrap(true);
  banner_->setStyleSheet(
      "QLabel { color:#D29922; background:#1F1A10; border:1px solid #4D3B10;"
      " border-radius:4px; padding:4px 8px; }");
  reconnect_now_ = new QPushButton(QStringLiteral("立即重连"), this);
  reconnect_now_->setObjectName(QStringLiteral("reconnectNowButton"));
  banner_row->addWidget(banner_, 1);
  banner_row->addWidget(reconnect_now_);
  layout->addLayout(banner_row);

  status_ = new QLabel(this);
  status_->setObjectName(QStringLiteral("callStatus"));
  status_->setStyleSheet(
      "QLabel { color:#E6EDF3; font-size:16px; padding:6px 8px;"
      " background:#161B22; border:1px solid #2B3542; border-radius:4px; }");
  layout->addWidget(status_);

  auto* signal_box = new QGroupBox(QStringLiteral("信令"), this);
  auto* signal_layout = new QVBoxLayout(signal_box);
  auto* signal_row = new QHBoxLayout();
  server_edit_ = new QLineEdit(signal_box);
  server_edit_->setObjectName(QStringLiteral("serverEdit"));
  server_edit_->setPlaceholderText(QStringLiteral("ip:port"));
  server_edit_->setMinimumWidth(80);
  server_edit_->setMaximumWidth(180);
  name_edit_ = new QLineEdit(signal_box);
  name_edit_->setObjectName(QStringLiteral("nameEdit"));
  name_edit_->setPlaceholderText(QStringLiteral("名字"));
  name_edit_->setMinimumWidth(60);
  name_edit_->setMaximumWidth(140);
  register_ = new QPushButton(QStringLiteral("注册"), signal_box);
  register_->setObjectName(QStringLiteral("registerButton"));
  logout_ = new QPushButton(QStringLiteral("注销"), signal_box);
  logout_->setObjectName(QStringLiteral("logoutButton"));
  signal_row->addWidget(new QLabel(QStringLiteral("服务器"), signal_box));
  signal_row->addWidget(server_edit_);
  signal_row->addWidget(new QLabel(QStringLiteral("名字"), signal_box));
  signal_row->addWidget(name_edit_);
  signal_row->addWidget(register_);
  signal_row->addWidget(logout_);
  signal_row->addStretch(1);
  signal_layout->addLayout(signal_row);
  signal_status_ = new QLabel(signal_box);
  signal_status_->setObjectName(QStringLiteral("signalStatus"));
  signal_status_->setStyleSheet("QLabel { color:#8B98A5; }");
  signal_layout->addWidget(signal_status_);
  layout->addWidget(signal_box);

  auto* roster_box = new QGroupBox(QStringLiteral("在线名单"), this);
  auto* roster_layout = new QVBoxLayout(roster_box);
  roster_ = new QListWidget(roster_box);
  roster_->setMinimumHeight(140);
  roster_->setObjectName(QStringLiteral("rosterList"));
  roster_layout->addWidget(roster_);
  auto* call_row = new QHBoxLayout();
  refresh_ = new QPushButton(QStringLiteral("刷新"), roster_box);
  refresh_->setObjectName(QStringLiteral("refreshButton"));
  call_ = new QPushButton(QStringLiteral("呼叫"), roster_box);
  call_->setObjectName(QStringLiteral("callButton"));
  hangup_ = new QPushButton(QStringLiteral("挂断"), roster_box);
  hangup_->setObjectName(QStringLiteral("hangupButton"));
  call_row->addWidget(refresh_);
  call_row->addWidget(call_);
  call_row->addWidget(hangup_);
  call_row->addStretch(1);
  roster_layout->addLayout(call_row);
  layout->addWidget(roster_box);

  auto* ice_box = new QGroupBox(QStringLiteral("ICE"), this);
  auto* ice_row = new QHBoxLayout(ice_box);
  ice_mode_ = new QComboBox(ice_box);
  ice_mode_->setObjectName(QStringLiteral("iceModeCombo"));
  ice_mode_->addItems({"auto", "host", "srflx", "relay"});
  ice_apply_ = new QPushButton(QStringLiteral("设为下次呼叫模式"), ice_box);
  ice_apply_->setObjectName(QStringLiteral("iceApply"));
  reconnect_ = new QPushButton(QStringLiteral("ICE 重连"), ice_box);
  reconnect_->setObjectName(QStringLiteral("reconnectButton"));
  ice_row->addWidget(new QLabel(QStringLiteral("模式"), ice_box));
  ice_row->addWidget(ice_mode_);
  ice_row->addWidget(ice_apply_);
  ice_row->addWidget(reconnect_);
  ice_row->addStretch(1);
  layout->addWidget(ice_box);

  auto* msg_box = new QGroupBox(QStringLiteral("消息"), this);
  auto* msg_layout = new QVBoxLayout(msg_box);
  auto* dc_row = new QHBoxLayout();
  dc_text_ = new QLineEdit(msg_box);
  dc_text_->setObjectName(QStringLiteral("dcText"));
  dc_text_->setPlaceholderText(QStringLiteral("数据通道消息"));
  dc_send_ = new QPushButton(QStringLiteral("发送"), msg_box);
  dc_send_->setObjectName(QStringLiteral("dcSend"));
  dc_row->addWidget(dc_text_, 1);
  dc_row->addWidget(dc_send_);
  msg_layout->addLayout(dc_row);
  auto* sig_row = new QHBoxLayout();
  signal_peer_ = new QLineEdit(msg_box);
  signal_peer_->setObjectName(QStringLiteral("signalPeer"));
  signal_peer_->setPlaceholderText(QStringLiteral("peer id"));
  signal_peer_->setMaximumWidth(90);
  signal_text_ = new QLineEdit(msg_box);
  signal_text_->setObjectName(QStringLiteral("signalText"));
  signal_text_->setPlaceholderText(QStringLiteral("信令消息"));
  signal_send_ = new QPushButton(QStringLiteral("发送"), msg_box);
  signal_send_->setObjectName(QStringLiteral("signalSend"));
  sig_row->addWidget(signal_peer_);
  sig_row->addWidget(signal_text_, 1);
  sig_row->addWidget(signal_send_);
  msg_layout->addLayout(sig_row);
  layout->addWidget(msg_box);
  layout->addStretch(1);

  connect(register_, &QPushButton::clicked, this,
          &ConnectionPanel::registerRequested);
  connect(logout_, &QPushButton::clicked, this,
          [this] { Emit(QStringLiteral("signal_disconnect")); });
  connect(refresh_, &QPushButton::clicked, this,
          [this] { Emit(QStringLiteral("get_roster")); });
  connect(reconnect_now_, &QPushButton::clicked, this,
          &ConnectionPanel::reconnectNowRequested);
  connect(call_, &QPushButton::clicked, this, [this] {
    auto* item = roster_->currentItem();
    if (item == nullptr) return;
    Emit(QStringLiteral("call"),
         {{"peer_id", item->data(Qt::UserRole).toInt()}});
  });
  connect(hangup_, &QPushButton::clicked, this,
          [this] { Emit(QStringLiteral("leave")); });
  connect(ice_apply_, &QPushButton::clicked, this, [this] {
    const QString mode = ice_mode_->currentText();
    Emit(in_call_ ? QStringLiteral("switch_ice")
                  : QStringLiteral("set_ice_transports"),
         {{"mode", mode}});
  });
  connect(reconnect_, &QPushButton::clicked, this,
          [this] { Emit(QStringLiteral("reconnect")); });
  connect(dc_send_, &QPushButton::clicked, this, [this] {
    Emit(QStringLiteral("data_channel_msg"), {{"text", dc_text_->text()}});
    dc_text_->clear();
  });
  connect(signal_send_, &QPushButton::clicked, this, [this] {
    Emit(QStringLiteral("signal_msg"),
         {{"peer_id", signal_peer_->text().toInt()},
          {"text", signal_text_->text()}});
  });
  connect(roster_, &QListWidget::currentRowChanged, this, [this](int) {
    const bool selected_idle =
        roster_->currentItem() != nullptr &&
        roster_->currentItem()->data(Qt::UserRole + 1).toString() == "idle";
    call_->setEnabled(signed_in_ && !in_call_ && selected_idle && !syncing_);
  });

  applyState(AppStateData{});
}

void ConnectionPanel::Emit(const QString& cmd, const QVariantMap& params) {
  emit commandRequested(cmd, params);
}

QString ConnectionPanel::server() const {
  return server_edit_->text().trimmed();
}

QString ConnectionPanel::clientName() const {
  return name_edit_->text().trimmed();
}

void ConnectionPanel::setServer(const QString& server) {
  server_edit_->setText(server);
}

void ConnectionPanel::setClientName(const QString& name) {
  name_edit_->setText(name);
}

void ConnectionPanel::UpdateBanner() {
  if (link_ == QStringLiteral("retrying")) {
    const int seconds = (retry_in_ms_ + 999) / 1000;
    banner_->setText(QStringLiteral("后端已断开 · 第 %1 次重试中（%2s 后）")
                         .arg(attempt_)
                         .arg(seconds));
    banner_->setVisible(true);
    reconnect_now_->setVisible(true);
  } else if (link_ == QStringLiteral("syncing")) {
    banner_->setText(QStringLiteral("正在同步状态…"));
    banner_->setVisible(true);
    reconnect_now_->setVisible(false);
  } else {
    banner_->setVisible(false);
    reconnect_now_->setVisible(false);
  }
}

void ConnectionPanel::applyState(const AppStateData& state) {
  signed_in_ = state.signedIn;
  in_call_ = state.inCall;
  syncing_ = state.backendLink == QStringLiteral("syncing");
  link_ = state.backendLink;
  attempt_ = state.reconnectAttempt;
  retry_in_ms_ = state.reconnectInMs;

  QString status;
  if (!state.socketConnected) {
    status = state.callUnknown ? QStringLiteral("通话状态未知（后端断开）")
                               : QStringLiteral("未连接");
  } else if (syncing_) {
    status = QStringLiteral("已重连 · 正在同步状态…");
  } else if (!state.signedIn) {
    status = QStringLiteral("已连接 · 未注册信令");
  } else if (state.inCall) {
    status = QStringLiteral("通话中 · peer #%1").arg(state.peerId);
  } else {
    status = QStringLiteral("空闲 · 已登录 #%1").arg(state.myId);
  }
  status_->setText(status);

  if (!state.socketConnected) {
    signal_status_->setText(QStringLiteral("后端未连接"));
  } else if (state.backendLink == QStringLiteral("retrying")) {
    signal_status_->setText(QStringLiteral("后端断开，等待重连"));
  } else if (syncing_) {
    signal_status_->setText(QStringLiteral("同步中…"));
  } else if (!state.signedIn) {
    signal_status_->setText(QStringLiteral("未注册"));
  } else {
    signal_status_->setText(
        QStringLiteral("已登录 #%1").arg(state.myId));
  }

  const int selected =
      roster_->currentItem() != nullptr
          ? roster_->currentItem()->data(Qt::UserRole).toInt()
          : -1;
  roster_->blockSignals(true);
  roster_->clear();
  int restore_row = -1;
  for (const auto& peer : state.roster) {
    if (peer.id == state.myId) continue;
    auto* item = new QListWidgetItem(
        QStringLiteral("%1  (#%2, %3)")
            .arg(peer.name)
            .arg(peer.id)
            .arg(peer.state));
    item->setData(Qt::UserRole, peer.id);
    item->setData(Qt::UserRole + 1, peer.state);
    roster_->addItem(item);
    if (peer.id == selected) restore_row = roster_->count() - 1;
  }
  if (restore_row >= 0) roster_->setCurrentRow(restore_row);
  roster_->blockSignals(false);

  const bool linked = state.socketConnected;
  const bool selected_idle =
      roster_->currentItem() != nullptr &&
      roster_->currentItem()->data(Qt::UserRole + 1).toString() == "idle";
  server_edit_->setEnabled(!state.signedIn && !syncing_);
  name_edit_->setEnabled(!state.signedIn && !syncing_);
  register_->setEnabled(linked && state.statusReceived && !state.signedIn &&
                        !syncing_);
  logout_->setEnabled(state.signedIn && !syncing_);
  refresh_->setEnabled(state.signedIn && !syncing_);
  call_->setEnabled(state.signedIn && !state.inCall && selected_idle &&
                    !syncing_);
  hangup_->setEnabled(state.inCall && linked && !syncing_);
  ice_apply_->setEnabled(linked && !syncing_);
  reconnect_->setEnabled(state.inCall && linked && !syncing_);
  dc_send_->setEnabled(state.inCall && state.dcOpen && !syncing_);
  signal_send_->setEnabled(state.signedIn && !syncing_);

  ice_apply_->setText(
      state.inCall ? QStringLiteral("立即切换并重连")
                   : QStringLiteral("设为下次呼叫模式"));

  if (!state.iceMode.isEmpty() && ice_mode_->currentText() != state.iceMode) {
    const int index = ice_mode_->findText(state.iceMode);
    if (index >= 0) ice_mode_->setCurrentIndex(index);
  }

  UpdateBanner();
}
