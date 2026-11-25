#include "robot_protocol.h"

#include <QJsonDocument>

namespace robot_protocol {

QJsonObject ParseEnvelope(const QString& text) {
  const QJsonDocument doc = QJsonDocument::fromJson(text.toUtf8());
  if (!doc.isObject()) return {};
  const QJsonValue robot = doc.object().value(QStringLiteral("robot"));
  return robot.isObject() ? robot.toObject() : QJsonObject();
}

Message ParseRequest(const QString& text) {
  const QJsonObject robot = ParseEnvelope(text);
  Message message;
  if (robot.isEmpty()) return message;
  const QString type = robot.value(QStringLiteral("type")).toString();
  if (type != QStringLiteral("move") && type != QStringLiteral("stop")) {
    return message;
  }
  message.valid = true;
  message.is_stop = type == QStringLiteral("stop");
  message.seq = robot.value(QStringLiteral("seq")).toInt(-1);
  if (message.is_stop) return message;
  const QJsonValue x_value = robot.value(QStringLiteral("x"));
  const QJsonValue z_value = robot.value(QStringLiteral("z"));
  if ((!x_value.isDouble() && !x_value.isUndefined()) ||
      (!z_value.isDouble() && !z_value.isUndefined())) {
    message.valid = false;
    return message;
  }
  message.x = ClampAxis(robot.value(QStringLiteral("x")).toInt());
  message.z = ClampAxis(robot.value(QStringLiteral("z")).toInt());
  return message;
}

bool IsResponse(const QJsonObject& robot) {
  return robot.contains(QStringLiteral("ack"));
}

bool IsEvent(const QJsonObject& robot) {
  return robot.value(QStringLiteral("ev")).isString();
}

QJsonObject MakeMove(int seq, int x, int z) {
  QJsonObject robot;
  robot[QStringLiteral("v")] = kVersion;
  robot[QStringLiteral("seq")] = seq;
  robot[QStringLiteral("type")] = QStringLiteral("move");
  robot[QStringLiteral("x")] = ClampAxis(x);
  robot[QStringLiteral("z")] = ClampAxis(z);
  return robot;
}

QJsonObject MakeStop(int seq) {
  QJsonObject robot;
  robot[QStringLiteral("v")] = kVersion;
  robot[QStringLiteral("seq")] = seq;
  robot[QStringLiteral("type")] = QStringLiteral("stop");
  return robot;
}

QJsonObject MakeAck(int ack, bool ok, bool serial) {
  QJsonObject robot;
  robot[QStringLiteral("v")] = kVersion;
  robot[QStringLiteral("ack")] = ack;
  robot[QStringLiteral("ok")] = ok;
  robot[QStringLiteral("serial")] = serial;
  return robot;
}

QJsonObject MakeSerialEvent(bool open, const QString& path,
                            const QString& error) {
  QJsonObject robot;
  robot[QStringLiteral("v")] = kVersion;
  robot[QStringLiteral("ev")] = QStringLiteral("serial");
  robot[QStringLiteral("open")] = open;
  robot[QStringLiteral("path")] = path;
  if (!error.isEmpty()) robot[QStringLiteral("error")] = error;
  return robot;
}

QString ToText(const QJsonObject& robot) {
  QJsonObject root;
  root[QStringLiteral("robot")] = robot;
  return QString::fromUtf8(
      QJsonDocument(root).toJson(QJsonDocument::Compact));
}

int ClampAxis(int value) {
  if (value > kMaxAxis) return kMaxAxis;
  if (value < -kMaxAxis) return -kMaxAxis;
  return value;
}

}  // namespace robot_protocol
