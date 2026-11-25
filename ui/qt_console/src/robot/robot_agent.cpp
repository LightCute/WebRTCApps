#include "robot_agent.h"

#include <QDateTime>
#include <QTimer>

RobotAgent::RobotAgent(RemoteCommandSink* sink, QObject* parent)
    : QObject(parent), sink_(sink), config_(LoadRobotConfig()) {
  last_error_ = config_.error;
  deadman_ = new QTimer(this);
  deadman_->setSingleShot(true);
  connect(deadman_, &QTimer::timeout, this, [this] {
    if (!moving_) return;
    LogMessage(QStringLiteral("deadman 超时，发送停止"));
    StopMotion(true);
  });
}

bool RobotAgent::HandleDcMessage(const QString& text) {
  const QJsonObject robot = robot_protocol::ParseEnvelope(text);
  if (robot.isEmpty()) return false;
  if (robot_protocol::IsResponse(robot) || robot_protocol::IsEvent(robot)) {
    return false;
  }
  if (!dc_open_) {
    Ack(robot.value(QStringLiteral("seq")).toInt(-1), false);
    return true;
  }
  const robot_protocol::Message message = robot_protocol::ParseRequest(text);
  if (!message.valid) {
    Ack(robot.value(QStringLiteral("seq")).toInt(-1), false);
    return true;
  }
  if (message.is_stop) {
    HandleStop(message);
  } else {
    HandleMove(message);
  }
  return true;
}

void RobotAgent::LogMessage(const QString& msg) {
  emit eventReceived(
      QJsonObject{{"event", "dc.robot"}, {"msg", msg}});
}

void RobotAgent::HandleMove(const robot_protocol::Message& message) {
  if (message.seq >= 0 && message.seq == last_seq_) {
    Ack(message.seq, true);  // 重复帧：幂等确认，不重复写串口
    return;
  }
  if (!EnsureSerial()) {
    Ack(message.seq, false);
    return;
  }
  QString error;
  const QByteArray frame =
      BuildMoveFrame(config_, message.x, message.z, message.seq);
  if (!WriteFrame(frame, &error)) {
    last_error_ = error;
    serial_.Close();
    EmitSerial();
    Ack(message.seq, false);
    return;
  }
  const bool was_moving = moving_;
  last_seq_ = message.seq;
  moving_ = true;
  last_error_.clear();
  deadman_->start(qMax(50, config_.deadman_ms));
  if (!was_moving) {
    LogMessage(QStringLiteral("收到 move seq=%1 x=%2 z=%3，写串口")
                   .arg(message.seq)
                   .arg(message.x)
                   .arg(message.z));
  }
  Ack(message.seq, true);
}

void RobotAgent::HandleStop(const robot_protocol::Message& message) {
  LogMessage(QStringLiteral("收到 stop seq=%1").arg(message.seq));
  StopMotion(true);
  if (message.seq >= 0) last_seq_ = message.seq;
  Ack(message.seq, true);
}

bool RobotAgent::EnsureSerial() {
  if (serial_.isOpen()) return true;
  if (!config_.valid()) {
    last_error_ = config_.error;
    EmitSerial();
    return false;
  }
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  if (now - last_open_attempt_ms_ < 1000) return false;
  last_open_attempt_ms_ = now;
  QString error;
  if (!serial_.Open(config_, &error)) {
    last_error_ = error;
    EmitSerial();
    LogMessage(QStringLiteral("串口打开失败：%1").arg(error));
    return false;
  }
  last_error_.clear();
  EmitSerial();
  LogMessage(QStringLiteral("串口已打开：%1").arg(serial_.path()));
  return true;
}

bool RobotAgent::WriteFrame(const QByteArray& frame, QString* error) {
  return serial_.Write(frame, error);
}

void RobotAgent::Ack(int seq, bool ok) {
  SendRobot(robot_protocol::MakeAck(seq, ok, serial_.isOpen()));
}

void RobotAgent::SendRobot(const QJsonObject& robot) {
  if (sink_ == nullptr) return;
  int ipc_id = -1;
  const bool ok = sink_->Send(
      QStringLiteral("data_channel_msg"),
      {{QStringLiteral("text"), robot_protocol::ToText(robot)}}, &ipc_id);
  if (!ok) return;
  if (ipc_id >= 0) {
    internal_ids_.insert(ipc_id);
    if (internal_ids_.size() > 256) internal_ids_.clear();
  }
}

void RobotAgent::StopMotion(bool write_frame) {
  deadman_->stop();
  if (write_frame && serial_.isOpen()) {
    QString error;
    if (!WriteFrame(BuildStopFrame(config_, qMax(0, last_seq_)), &error)) {
      last_error_ = error;
      serial_.Close();
      LogMessage(QStringLiteral("串口写停止帧失败：%1").arg(error));
    }
    EmitSerial();
  }
  moving_ = false;
}

void RobotAgent::EmitSerial() {
  const QJsonObject robot = robot_protocol::MakeSerialEvent(
      serial_.isOpen(), serial_.path(), last_error_);
  SendRobot(robot);
  emit eventReceived(
      QJsonObject{{"event", "robot_serial"},
                  {"open", serial_.isOpen()},
                  {"path", serial_.path()},
                  {"error", last_error_}});
}

void RobotAgent::SetDcOpen(bool open) {
  if (dc_open_ == open) return;
  dc_open_ = open;
  if (open) last_seq_ = -1;
  if (!open) {
    StopMotion(true);
    serial_.Close();
    moving_ = false;
    LogMessage(QStringLiteral("数据通道关闭，停止并关闭串口"));
  }
}

void RobotAgent::Shutdown() {
  StopMotion(true);
  serial_.Close();
}

void RobotAgent::Configure(const RobotConfig& config) {
  serial_.Close();
  config_ = config;
  last_error_ = config_.error;
  last_open_attempt_ms_ = 0;
  last_seq_ = -1;
  moving_ = false;
  deadman_->stop();
}
