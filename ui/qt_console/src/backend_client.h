#ifndef QT_CONSOLE_BACKEND_CLIENT_H_
#define QT_CONSOLE_BACKEND_CLIENT_H_

#include <QByteArray>
#include <QJsonObject>
#include <QLocalSocket>
#include <QObject>
#include <QString>
#include <QVariantMap>

#include "remote/remote_protocol.h"

// 与 daemon 的 unix socket 连接：行分帧、JSON/文本双通道编码。
class BackendClient : public QObject, public RemoteCommandSink {
  Q_OBJECT

 public:
  explicit BackendClient(QObject* parent = nullptr);
  ~BackendClient() override;

  bool connectToDaemon(const QString& socketPath);
  void disconnectFromDaemon();
  bool isConnected() const;

  // daemon 握手是否声明支持 JSON；false 时 sendCommand 退回文本编码。
  void setJsonSupported(bool supported);
  bool jsonSupported() const { return json_supported_; }

  // 发送一条具名命令。JSON 模式下自动加自增 id。
  bool sendCommand(const QString& cmd, const QVariantMap& params);
  // 同上，并回填本次 JSON 请求 id（文本通道/失败为 -1）。
  bool sendCommand(const QString& cmd, const QVariantMap& params, int* out_id);
  // RemoteCommandSink
  bool Send(const QString& cmd, const QVariantMap& params,
            int* out_id) override;
  // 原样发送一行（文本通道 / 完整 JSON 对象）。
  bool sendText(const QString& line);

  // 测试可观测出口：把 UI 实际发出的命令追加到 JSONL 文件。
  void setCommandLogPath(const QString& path);

 signals:
  void connected();
  void disconnected();
  void eventReceived(const QJsonObject& event);
  // 本地编码/参数错误（未发送到 daemon）。
  void localError(const QString& message);

 private slots:
  void OnReadyRead();
  void OnConnected();
  void OnDisconnected();

 private:
  void ResetBuffer();
  void LogCommand(const QString& transport, const QString& cmd,
                  const QJsonObject& params, const QString& line, int id);

  QLocalSocket socket_;
  QByteArray buffer_;
  bool json_supported_ = true;
  int next_id_ = 1;
  QString command_log_path_;
};

#endif  // QT_CONSOLE_BACKEND_CLIENT_H_
