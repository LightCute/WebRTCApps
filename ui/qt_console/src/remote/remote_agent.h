#ifndef QT_CONSOLE_REMOTE_AGENT_H_
#define QT_CONSOLE_REMOTE_AGENT_H_

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVariantMap>

#include "remote_protocol.h"

class AppState;
class QTimer;

// 板卡侧：接收 rc 请求，用现有 IPC 命令执行，并按 command.result 回执。
// 只消费请求（带 op），不消费回执/事件。
class RemoteAgent : public QObject {
  Q_OBJECT

 public:
  RemoteAgent(RemoteCommandSink* sink, AppState* state,
              QObject* parent = nullptr);

  // 返回 true 表示该文本是 rc 请求，已被消费。
  bool HandleDcMessage(const QString& text);
  // MainWindow 对每条后端事件调用（AppState 已先 apply）。
  void OnBackendEvent(const QJsonObject& event);

  // DC 状态由 MainWindow 维护；engine.error 会清 AppState 的 inCall，
  // 这里用独立标志避免误判 not_in_call。
  void SetDcOpen(bool open);
  void SetAllowed(bool allowed);
  bool allowed() const { return allowed_; }
  // agent 内部 IPC 请求/回执 id（用于外层过滤 command.result 动作）。
  bool IsInternalIpcId(int id) const { return internal_ids_.contains(id); }

  void setReplyTimeoutMs(int ms) { reply_timeout_ms_ = ms; }

 signals:
  // 本地策略变化（用于诊断页回显/日志）。
  void eventReceived(const QJsonObject& event);

 private:
  struct OpPending {
    int rc_id = -1;
    QString op;
    QString command;
    QString device_id;  // video.caps 用
    QTimer* timer = nullptr;
  };
  struct Collect {
    int rc_id = -1;
    QString op;
    QSet<int> waiting;  // 未完成的 IPC 请求 id
    QTimer* timer = nullptr;
  };

  void HandleRequest(const QJsonObject& rc);
  void StartOp(int rc_id, const QString& op, const QString& command,
               const QVariantMap& params, const QString& device_id = {});
  void StartCollect(int rc_id, const QString& op,
                    const QStringList& commands, int timeout_ms);
  bool MarkCollect(int ipc_id);
  void FinishCollect(const Collect& collect);
  void FinishOp(int ipc_id, const QJsonObject& result);
  void Reply(int rc_id, bool ok, const QString& code, const QString& msg,
             const QJsonObject& extra = {});
  void SendEvent(const QString& ev, const QJsonObject& extra = {});
  void LogMessage(const QString& msg);
  QJsonObject BuildStatus() const;
  QJsonObject BuildDevices() const;
  QJsonArray BuildVideoDevices() const;
  QJsonArray BuildAudioDevices(bool output) const;
  bool ReadyForRequests() const;
  void ScheduleState();
  void ScheduleDevices();

  RemoteCommandSink* sink_ = nullptr;
  AppState* state_ = nullptr;
  QHash<int, OpPending> pending_;      // key: IPC 请求 id
  QHash<int, Collect> collecting_;     // key: rc id
  QHash<QString, QJsonArray> caps_;    // device id -> formats
  bool allowed_ = true;
  bool dc_open_ = false;
  int reply_timeout_ms_ = 2000;
  QTimer* state_timer_ = nullptr;
  QTimer* devices_timer_ = nullptr;
  QSet<int> internal_ids_;

  void TrackInternal(int id);
};

#endif  // QT_CONSOLE_REMOTE_AGENT_H_
