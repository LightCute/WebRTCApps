#ifndef QT_CONSOLE_REMOTE_PROTOCOL_H_
#define QT_CONSOLE_REMOTE_PROTOCOL_H_

#include <QJsonObject>
#include <QString>
#include <QVariantMap>

// 后台命令出口。真实实现是 BackendClient；QtTest 用假实现注入。
class RemoteCommandSink {
 public:
  virtual ~RemoteCommandSink() = default;
  // 发一条现有 IPC 命令；out_id 返回本次 JSON 请求 id（用于匹配
  // command.result），文本通道或失败时写 -1。
  virtual bool Send(const QString& cmd, const QVariantMap& params,
                    int* out_id) = 0;
};

// 远端设备控制的 DataChannel JSON 信封。
// 请求：{"rc":{"v":1,"id":N,"op":"...","params":{...}}}
// 回执：{"rc":{"v":1,"id":N,"ok":bool,"code":"...","msg":"...", ...}}
// 事件：{"rc":{"v":1,"ev":"state|devices_changed","status":{...}}}
namespace remote_protocol {

constexpr int kVersion = 1;

// 不是 rc 信封时返回空对象。
QJsonObject ParseEnvelope(const QString& text);
bool IsRequest(const QJsonObject& rc);   // 有 op
bool IsResponse(const QJsonObject& rc);  // 有 id、无 op
bool IsEvent(const QJsonObject& rc);     // 有 ev

QString ToText(const QJsonObject& rc);  // 包成 {"rc":...} 的紧凑 JSON

QJsonObject MakeRequest(int id, const QString& op, const QJsonObject& params);
QJsonObject MakeResponse(int id, bool ok);
QJsonObject MakeEvent(const QString& ev);

bool IsKnownOp(const QString& op);
// 用于 UI 日志/state.json 的可读命令名（remote_list 等）；未知 op 原样返回。
QString OpToCommand(const QString& op);

// 校验并转换 params。失败返回 false 并写 error（中文，可直接展示）。
bool BuildParams(const QString& op, const QVariantMap& params,
                 QJsonObject* out, QString* error);

// 把 status 对象展开成事件字段（AppState 直接读顶层字段）。
QJsonObject FlattenStatus(const QJsonObject& status);

}  // namespace remote_protocol

#endif  // QT_CONSOLE_REMOTE_PROTOCOL_H_
