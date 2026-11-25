#include "robot_controller.h"

#include <QJsonArray>
#include <QTimer>

#include "robot_protocol.h"

RobotController::RobotController(RemoteCommandSink* sink, QObject* parent)
    : QObject(parent), sink_(sink) {
  heartbeat_ = new QTimer(this);
  heartbeat_->setSingleShot(false);
  connect(heartbeat_, &QTimer::timeout, this, [this] {
    if (!enabled_ || !dc_open_) return;
    if (keys_.isEmpty()) {
      SendStop(false);
    } else {
      Recompute();
    }
  });
  ack_watch_ = new QTimer(this);
  ack_watch_->setSingleShot(true);
  ack_watch_->setInterval(800);
  connect(ack_watch_, &QTimer::timeout, this, [this] {
    if (!enabled_ || !dc_open_) return;
    enabled_ = false;
    keys_.clear();
    heartbeat_->stop();
    SendStop(true);
    last_error_ = QStringLiteral("板卡 800ms 无响应");
    EmitLog(QStringLiteral("板卡 800ms 无响应，已停止键盘控制"));
    EmitState();
  });
}

void RobotController::EmitLog(const QString& msg) {
  emit eventReceived(QJsonObject{{"event", "dc.robot"}, {"msg", msg}});
}

void RobotController::StartAckWatch() {
  if (enabled_ && dc_open_ && !ack_watch_->isActive()) {
    ack_watch_->start();
  }
}

void RobotController::StopAckWatch() { ack_watch_->stop(); }

bool RobotController::Enable(bool on) {
  if (on == enabled_) return true;
  if (on) {
    if (!dc_open_) {
      last_error_ = QStringLiteral("数据通道未打开");
      EmitState();
      return false;
    }
    enabled_ = true;
    window_active_ = true;
    last_was_stop_ = true;
    last_error_.clear();
    EmitLog(QStringLiteral("键盘控制已启用（速度 %1%）")
                .arg(speed_percent_));
    EmitState();
    return true;
  }
  SendStop(true);
  enabled_ = false;
  keys_.clear();
  heartbeat_->stop();
  StopAckWatch();
  EmitLog(QStringLiteral("键盘控制已停止"));
  EmitState();
  return true;
}

void RobotController::SetDcOpen(bool open) {
  if (dc_open_ == open) return;
  if (!open) {
    if (enabled_) SendStop(true);
    dc_open_ = false;
    enabled_ = false;
    keys_.clear();
    heartbeat_->stop();
    StopAckWatch();
    last_was_stop_ = true;
    EmitLog(QStringLiteral("数据通道关闭，键盘控制停止"));
    EmitState();
    return;
  }
  dc_open_ = true;
  EmitState();
}

void RobotController::SetSpeedPercent(int percent) {
  percent = qBound(10, percent, 100);
  if (speed_percent_ == percent) return;
  speed_percent_ = percent;
  if (enabled_ && dc_open_ && !keys_.isEmpty()) Recompute();
  EmitState();
}

void RobotController::KeyDown(const QString& key) {
  if (!enabled_ || !dc_open_ || !window_active_) return;
  const QString k = key.toLower();
  if (k != QStringLiteral("w") && k != QStringLiteral("a") &&
      k != QStringLiteral("s") && k != QStringLiteral("d")) {
    return;
  }
  if (keys_.contains(k)) return;
  keys_.insert(k);
  EmitLog(QStringLiteral("按下 %1").arg(k.toUpper()));
  Recompute();
}

void RobotController::KeyUp(const QString& key) {
  const QString k = key.toLower();
  if (!keys_.remove(k)) return;
  EmitLog(QStringLiteral("松开 %1").arg(k.toUpper()));
  if (enabled_ && dc_open_) Recompute();
  EmitState();
}

void RobotController::ClearKeys() {
  if (keys_.isEmpty()) return;
  keys_.clear();
  if (enabled_ && dc_open_) SendStop(false);
  EmitState();
}

void RobotController::FocusLost() {
  window_active_ = false;
  if (enabled_) ClearKeys();
}

void RobotController::SetWindowActive(bool active) { window_active_ = active; }

void RobotController::EmergencyStop() {
  keys_.clear();
  if (dc_open_) SendStop(true);
  enabled_ = false;
  heartbeat_->stop();
  StopAckWatch();
  EmitLog(QStringLiteral("急停"));
  EmitState();
}

bool RobotController::HandleDcMessage(const QString& text) {
  const QJsonObject robot = robot_protocol::ParseEnvelope(text);
  if (robot.isEmpty()) return false;
  if (robot_protocol::IsResponse(robot)) {
    StopAckWatch();
    ack_ = robot.value(QStringLiteral("ack")).toInt();
    acked_ = true;
    if (robot.value(QStringLiteral("ok")).toBool()) last_error_.clear();
    QJsonObject fields;
    fields[QStringLiteral("ack")] = ack_;
    fields[QStringLiteral("ok")] = robot.value(QStringLiteral("ok")).toBool();
    fields[QStringLiteral("serial")] =
        robot.value(QStringLiteral("serial")).toBool();
    Emit(QStringLiteral("robot_ack"), fields);
    return true;
  }
  if (robot_protocol::IsEvent(robot)) {
    if (robot.value(QStringLiteral("ev")).toString() ==
        QStringLiteral("serial")) {
      serial_open_ = robot.value(QStringLiteral("open")).toBool();
      serial_path_ = robot.value(QStringLiteral("path")).toString();
      serial_error_ = robot.value(QStringLiteral("error")).toString();
      QJsonObject fields;
      fields[QStringLiteral("open")] = serial_open_;
      fields[QStringLiteral("path")] = serial_path_;
      fields[QStringLiteral("error")] = serial_error_;
      Emit(QStringLiteral("robot_serial"), fields);
    }
    return true;
  }
  return false;
}

QStringList RobotController::keys() const {
  QStringList list = keys_.values();
  list.sort();
  return list;
}

void RobotController::setHeartbeatMs(int ms) {
  heartbeat_ms_ = qMax(20, ms);
  if (heartbeat_->isActive()) heartbeat_->start(heartbeat_ms_);
}

void RobotController::Recompute() {
  if (!enabled_ || !dc_open_) return;
  int x = 0;
  int z = 0;
  if (keys_.contains(QStringLiteral("w"))) x += 1;
  if (keys_.contains(QStringLiteral("s"))) x -= 1;
  if (keys_.contains(QStringLiteral("a"))) z += 1;
  if (keys_.contains(QStringLiteral("d"))) z -= 1;
  const int speed = speed_percent_ * 10;
  if (x == 0 && z == 0) {
    SendStop(false);
    return;
  }
  SendMove(x * speed, z * speed);
}

void RobotController::SendMove(int x, int z) {
  ++seq_;
  const QString text =
      robot_protocol::ToText(robot_protocol::MakeMove(seq_, x, z));
  SendText(text);
  ++sent_;
  last_was_stop_ = false;
  if (!heartbeat_->isActive()) heartbeat_->start(heartbeat_ms_);
  StartAckWatch();
  EmitState();
}

void RobotController::SendStop(bool force) {
  if (!dc_open_) return;
  if (last_was_stop_ && !force) return;
  ++seq_;
  const QString text =
      robot_protocol::ToText(robot_protocol::MakeStop(seq_));
  SendText(text);
  ++sent_;
  last_was_stop_ = true;
  heartbeat_->stop();
  StartAckWatch();
  EmitState();
}

void RobotController::SendText(const QString& text) {
  int ipc_id = -1;
  const bool ok = sink_ != nullptr &&
                  sink_->Send(QStringLiteral("data_channel_msg"),
                              {{QStringLiteral("text"), text}}, &ipc_id);
  if (!ok) {
    last_error_ = QStringLiteral("机器人指令未发送");
    EmitLog(last_error_);
    return;
  }
  if (ipc_id >= 0) {
    internal_ids_.insert(ipc_id);
    if (internal_ids_.size() > 256) internal_ids_.clear();
  }
}

void RobotController::EmitState() {
  QJsonObject fields;
  fields[QStringLiteral("enabled")] = enabled_;
  fields[QStringLiteral("speedPercent")] = speed_percent_;
  QJsonArray key_array;
  for (const QString& key : keys()) key_array.append(key);
  fields[QStringLiteral("keys")] = key_array;
  fields[QStringLiteral("lastSeq")] = seq_;
  fields[QStringLiteral("sent")] = sent_;
  fields[QStringLiteral("ack")] = ack_;
  fields[QStringLiteral("acked")] = acked_;
  fields[QStringLiteral("serialOpen")] = serial_open_;
  fields[QStringLiteral("serialPath")] = serial_path_;
  fields[QStringLiteral("serialError")] = serial_error_;
  fields[QStringLiteral("lastError")] = last_error_;
  Emit(QStringLiteral("robot_state"), fields);
}

void RobotController::Emit(const QString& name, const QJsonObject& fields) {
  QJsonObject out = fields;
  out[QStringLiteral("event")] = name;
  emit eventReceived(out);
}
