#ifndef QT_CONSOLE_REMOTE_CONTROLLER_H_
#define QT_CONSOLE_REMOTE_CONTROLLER_H_

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QString>
#include <QVariantMap>

#include "remote_protocol.h"

class QTimer;

// PC 侧：通过现有 data_channel_msg 发 rc 请求，按 rc id 匹配回执。
// 不依赖 AppState；结果以 event() 形式交给 MainWindow 归约。
class RemoteController : public QObject {
  Q_OBJECT

 public:
  explicit RemoteController(RemoteCommandSink* sink, QObject* parent = nullptr);

  // 返回 false 表示请求未发出（已通过 event() 给出失败结果）。
  // report=false 用于后台握手/自动刷新，不产生用户可见的 result 动作。
  bool Request(const QString& op, const QVariantMap& params = {},
               bool report = true);

  // DC 状态变化（由 MainWindow 根据 data_channel.state 调用）。
  void OnDcOpen();
  void OnDcClosed();
  // 幂等入口：DC 状态来自实时事件或重连后的状态水合。
  void SetDcOpen(bool open);
  // 若已通话且 DC 打开但尚未握手，则补发 hello（切页/刷新时调用）。
  void EnsureHandshake();

  // 返回 true 表示该文本是 rc 回执/事件，已被消费。
  bool HandleDcMessage(const QString& text);

  void setRequestTimeoutMs(int ms) { request_timeout_ms_ = ms; }
  bool supported() const { return supported_; }
  bool supportedKnown() const { return supported_known_; }
  // 内部 rc 通信产生的 IPC id（用于外层过滤 command.result 动作）。
  bool IsInternalIpcId(int id) const { return internal_ids_.contains(id); }

 signals:
  // event 名：remote_supported / remote_devices / remote_caps /
  // remote_status / remote_devices_changed / remote_policy /
  // remote_control.result
  void eventReceived(const QJsonObject& event);

 private:
  struct Pending {
    QString op;
    QTimer* timer = nullptr;
    bool report = true;
  };

  void Send(const QString& op, const QJsonObject& params, bool report);
  void HandleResponse(const QJsonObject& rc);
  void HandleEvent(const QJsonObject& rc);
  void Emit(const QString& name, const QJsonObject& fields);
  void EmitStatus(const QJsonObject& status);
  void EmitResult(const QString& op, bool ok, const QString& code,
                  const QString& msg);
  void ClearPending();
  void MaybeRequestCaps(const QJsonObject& status);
  void UpdateStatusDevice(const QJsonObject& status, bool request_list);

  RemoteCommandSink* sink_ = nullptr;
  QHash<int, Pending> pending_;
  int next_id_ = 1;
  int request_timeout_ms_ = 3000;
  bool dc_open_ = false;
  bool hello_sent_ = false;
  bool supported_known_ = false;
  bool supported_ = false;
  QString last_caps_id_;
  QString last_status_device_id_;
  QSet<int> internal_ids_;
};

#endif  // QT_CONSOLE_REMOTE_CONTROLLER_H_
