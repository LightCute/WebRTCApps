#ifndef QT_CONSOLE_ROBOT_CONTROLLER_H_
#define QT_CONSOLE_ROBOT_CONTROLLER_H_

#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>

#include "remote/remote_protocol.h"

class QTimer;

// PC 侧：WASD 状态机、速度缩放、心跳与停止帧。
class RobotController : public QObject {
  Q_OBJECT

 public:
  explicit RobotController(RemoteCommandSink* sink, QObject* parent = nullptr);

  bool Enable(bool on);
  bool enabled() const { return enabled_; }
  void SetDcOpen(bool open);
  void SetSpeedPercent(int percent);
  int speedPercent() const { return speed_percent_; }
  void KeyDown(const QString& key);
  void KeyUp(const QString& key);
  void ClearKeys();
  void FocusLost();
  void SetWindowActive(bool active);
  void EmergencyStop();

  // 返回 true 表示该文本是 robot 回执/事件，已被消费。
  bool HandleDcMessage(const QString& text);
  bool IsInternalIpcId(int id) const { return internal_ids_.contains(id); }

  void setHeartbeatMs(int ms);  // 测试可缩短
  QStringList keys() const;

 signals:
  void eventReceived(const QJsonObject& event);

 private:
  void Recompute();
  void SendMove(int x, int z);
  void SendStop(bool force);
  void SendText(const QString& text);
  void EmitState();
  void Emit(const QString& name, const QJsonObject& fields);
  void EmitLog(const QString& msg);
  void StartAckWatch();
  void StopAckWatch();

  RemoteCommandSink* sink_ = nullptr;
  QSet<QString> keys_;
  QTimer* heartbeat_ = nullptr;
  QTimer* ack_watch_ = nullptr;
  bool enabled_ = false;
  bool dc_open_ = false;
  bool window_active_ = true;
  bool last_was_stop_ = true;
  int speed_percent_ = 30;
  int heartbeat_ms_ = 100;
  int seq_ = 0;
  int sent_ = 0;
  int ack_ = 0;
  bool acked_ = false;
  bool serial_open_ = false;
  QString serial_path_;
  QString serial_error_;
  QString last_error_;
  QSet<int> internal_ids_;
};

#endif  // QT_CONSOLE_ROBOT_CONTROLLER_H_
