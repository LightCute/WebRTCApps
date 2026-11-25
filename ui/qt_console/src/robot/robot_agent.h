#ifndef QT_CONSOLE_ROBOT_AGENT_H_
#define QT_CONSOLE_ROBOT_AGENT_H_

#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QString>

#include "remote/remote_protocol.h"
#include "robot_protocol.h"
#include "robot_serial.h"

class QTimer;

// 板卡侧：解析 robot 指令、写串口、deadman 停止、回执。
class RobotAgent : public QObject {
  Q_OBJECT

 public:
  explicit RobotAgent(RemoteCommandSink* sink, QObject* parent = nullptr);

  // 返回 true 表示该文本是 robot 请求，已被消费。
  bool HandleDcMessage(const QString& text);
  void SetDcOpen(bool open);
  void Shutdown();

  bool IsInternalIpcId(int id) const { return internal_ids_.contains(id); }
  void Configure(const RobotConfig& config);  // 测试注入
  const RobotConfig& config() const { return config_; }
  QString lastError() const { return last_error_; }

 signals:
  void eventReceived(const QJsonObject& event);  // robot_serial（本地回显）

 private:
  void HandleMove(const robot_protocol::Message& message);
  void HandleStop(const robot_protocol::Message& message);
  bool EnsureSerial();
  bool WriteFrame(const QByteArray& frame, QString* error);
  void Ack(int seq, bool ok);
  void SendRobot(const QJsonObject& robot);
  void StopMotion(bool write_frame);
  void EmitSerial();
  void LogMessage(const QString& msg);

  RemoteCommandSink* sink_ = nullptr;
  RobotConfig config_;
  RobotSerial serial_;
  QTimer* deadman_ = nullptr;
  bool dc_open_ = false;
  bool moving_ = false;
  int last_seq_ = -1;
  qint64 last_open_attempt_ms_ = 0;
  QString last_error_;
  QSet<int> internal_ids_;
};

#endif  // QT_CONSOLE_ROBOT_AGENT_H_
