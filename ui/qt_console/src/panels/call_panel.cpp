#include "call_panel.h"

#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>

CallPanel::CallPanel(QWidget* parent) : QWidget(parent) {
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(8, 8, 8, 8);
  layout->setSpacing(8);

  status_ = new QLabel(this);
  status_->setObjectName(QStringLiteral("callStatus"));
  status_->setStyleSheet(
      "QLabel { color:#E6EDF3; font-size:16px; padding:6px 8px;"
      " background:#161B22; border:1px solid #2B3542; border-radius:4px; }");
  layout->addWidget(status_);

  auto* roster_box = new QGroupBox(QStringLiteral("在线名单"), this);
  auto* roster_layout = new QVBoxLayout(roster_box);
  roster_ = new QListWidget(roster_box);
  roster_->setObjectName(QStringLiteral("rosterList"));
  roster_layout->addWidget(roster_);
  auto* call_row = new QHBoxLayout();
  call_ = new QPushButton(QStringLiteral("呼叫"), roster_box);
  call_->setObjectName(QStringLiteral("callPanelCall"));
  hangup_ = new QPushButton(QStringLiteral("挂断"), roster_box);
  hangup_->setObjectName(QStringLiteral("callPanelHangup"));
  call_row->addWidget(call_);
  call_row->addWidget(hangup_);
  call_row->addStretch(1);
  roster_layout->addLayout(call_row);
  layout->addWidget(roster_box);

  auto* ice_box = new QGroupBox(QStringLiteral("ICE"), this);
  auto* ice_row = new QHBoxLayout(ice_box);
  ice_mode_ = new QComboBox(ice_box);
  ice_mode_->addItems({"auto", "host", "srflx", "relay"});
  ice_apply_ = new QPushButton(QStringLiteral("应用"), ice_box);
  ice_apply_->setObjectName(QStringLiteral("iceApply"));
  reconnect_ = new QPushButton(QStringLiteral("重连"), ice_box);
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

  auto* bottom = new QHBoxLayout();
  stats_ = new QPushButton(QStringLiteral("查看连接统计"), this);
  stats_->setObjectName(QStringLiteral("statsButton"));
  bottom->addWidget(stats_);
  bottom->addStretch(1);
  layout->addLayout(bottom);
  layout->addStretch(1);

  connect(call_, &QPushButton::clicked, this, [this] {
    auto* item = roster_->currentItem();
    if (item == nullptr) return;
    Emit("call", {{"peer_id", item->data(Qt::UserRole).toInt()}});
  });
  connect(hangup_, &QPushButton::clicked, this, [this] { Emit("leave"); });
  connect(ice_apply_, &QPushButton::clicked, this, [this] {
    const QString mode = ice_mode_->currentText();
    Emit(in_call_ ? "switch_ice" : "set_ice_transports", {{"mode", mode}});
  });
  connect(reconnect_, &QPushButton::clicked, this,
          [this] { Emit("reconnect"); });
  connect(dc_send_, &QPushButton::clicked, this, [this] {
    Emit("data_channel_msg", {{"text", dc_text_->text()}});
    dc_text_->clear();
  });
  connect(signal_send_, &QPushButton::clicked, this, [this] {
    Emit("signal_msg", {{"peer_id", signal_peer_->text().toInt()},
                        {"text", signal_text_->text()}});
  });
  connect(stats_, &QPushButton::clicked, this,
          [this] { Emit("get_stats"); });
  connect(roster_, &QListWidget::currentRowChanged, this, [this](int) {
    const bool selected_idle =
        roster_->currentItem() != nullptr &&
        roster_->currentItem()->data(Qt::UserRole + 1).toString() == "idle";
    call_->setEnabled(signed_in_ && !in_call_ && selected_idle);
  });

  applyState(AppStateData{});
}

void CallPanel::Emit(const QString& cmd, const QVariantMap& params) {
  emit commandRequested(cmd, params);
}

void CallPanel::applyState(const AppStateData& state) {
  QString status;
  if (!state.socketConnected) {
    status = QStringLiteral("未连接");
  } else if (!state.signedIn) {
    status = QStringLiteral("已连接 · 未注册信令");
  } else if (state.inCall) {
    status = QStringLiteral("通话中 · peer #%1").arg(state.peerId);
  } else {
    status = QStringLiteral("空闲 · 已登录 #%1").arg(state.myId);
  }
  status_->setText(status);

  signed_in_ = state.signedIn;
  in_call_ = state.inCall;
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

  const bool selected_idle =
      roster_->currentItem() != nullptr &&
      roster_->currentItem()->data(Qt::UserRole + 1).toString() == "idle";
  call_->setEnabled(state.signedIn && !state.inCall && selected_idle);
  hangup_->setEnabled(state.inCall);
  reconnect_->setEnabled(state.inCall);
  ice_apply_->setEnabled(state.socketConnected);
  dc_send_->setEnabled(state.inCall && state.dcOpen);
  signal_send_->setEnabled(state.signedIn);
  stats_->setEnabled(state.socketConnected);

  if (!state.iceMode.isEmpty() && ice_mode_->currentText() != state.iceMode) {
    const int index = ice_mode_->findText(state.iceMode);
    if (index >= 0) ice_mode_->setCurrentIndex(index);
  }
}
