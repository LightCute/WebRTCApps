#include "backend_client.h"

#include <QDateTime>
#include <QFile>
#include <QJsonDocument>

#include "command_registry.h"

namespace {
constexpr int kMaxLineBytes = 1024 * 1024;
}

BackendClient::BackendClient(QObject* parent) : QObject(parent) {
  connect(&socket_, &QLocalSocket::connected, this,
          &BackendClient::OnConnected);
  connect(&socket_, &QLocalSocket::disconnected, this,
          &BackendClient::OnDisconnected);
  connect(&socket_, &QLocalSocket::readyRead, this,
          &BackendClient::OnReadyRead);
  connect(&socket_,
          QOverload<QLocalSocket::LocalSocketError>::of(
              &QLocalSocket::errorOccurred),
          this, [this](QLocalSocket::LocalSocketError) {
            // 连接尝试失败时 Qt 只发 errorOccurred（不发 disconnected）。
            // 统一上报为 disconnected，让上层按同一套重连逻辑重试。
            if (socket_.state() != QLocalSocket::ConnectedState) {
              emit disconnected();
            }
          });
}

BackendClient::~BackendClient() {
  // socket_ 是成员，析构时会发 disconnected；先断开信号，避免回调到
  // 已销毁的 buffer_。
  disconnect(&socket_, nullptr, this, nullptr);
  socket_.abort();
}

bool BackendClient::connectToDaemon(const QString& socketPath) {
  if (socket_.state() != QLocalSocket::UnconnectedState) {
    socket_.abort();
  }
  ResetBuffer();
  socket_.connectToServer(socketPath);
  return true;
}

void BackendClient::disconnectFromDaemon() {
  socket_.disconnectFromServer();
}

bool BackendClient::isConnected() const {
  return socket_.state() == QLocalSocket::ConnectedState;
}

void BackendClient::setJsonSupported(bool supported) {
  json_supported_ = supported;
}

bool BackendClient::sendCommand(const QString& cmd, const QVariantMap& params) {
  return sendCommand(cmd, params, nullptr);
}

bool BackendClient::sendCommand(const QString& cmd, const QVariantMap& params,
                                int* out_id) {
  if (out_id != nullptr) *out_id = -1;
  if (!isConnected()) return false;
  if (json_supported_) {
    QJsonObject object;
    QString error;
    const int id = next_id_;
    if (!CommandRegistry::encodeJson(cmd, params, id, &object, &error)) {
      emit localError(error);
      return false;
    }
    ++next_id_;
    const QByteArray line =
        QJsonDocument(object).toJson(QJsonDocument::Compact) + '\n';
    const bool ok = socket_.write(line) == line.size();
    socket_.flush();
    if (ok) {
      if (out_id != nullptr) *out_id = id;
      LogCommand(QStringLiteral("json"), cmd,
                 QJsonObject::fromVariantMap(params),
                 QString::fromUtf8(line).trimmed(), id);
    }
    return ok;
  }
  QString text;
  QString error;
  if (!CommandRegistry::encodeText(cmd, params, &text, &error)) {
    emit localError(error);
    return false;
  }
  return sendText(text);
}

bool BackendClient::Send(const QString& cmd, const QVariantMap& params,
                         int* out_id) {
  return sendCommand(cmd, params, out_id);
}

bool BackendClient::sendText(const QString& line) {
  if (!isConnected()) return false;
  const QByteArray bytes = line.toUtf8() + '\n';
  const bool ok = socket_.write(bytes) == bytes.size();
  socket_.flush();
  if (ok && !command_log_path_.isEmpty()) {
    const QJsonDocument doc = QJsonDocument::fromJson(line.toUtf8());
    if (doc.isObject() && doc.object().value("cmd").isString()) {
      const QJsonObject object = doc.object();
      const QJsonObject params = object.value("params").toObject();
      LogCommand(QStringLiteral("json"), object.value("cmd").toString(), params,
                 line, object.value("id").toInt(-1));
    } else {
      const QString cmd = line.trimmed().section(QLatin1Char(' '), 0, 0);
      LogCommand(QStringLiteral("text"), cmd, {}, line, -1);
    }
  }
  return ok;
}

void BackendClient::setCommandLogPath(const QString& path) {
  command_log_path_ = path;
}

void BackendClient::LogCommand(const QString& transport, const QString& cmd,
                               const QJsonObject& params, const QString& line,
                               int id) {
  if (command_log_path_.isEmpty()) return;
  QJsonObject entry;
  entry["ts"] = static_cast<double>(QDateTime::currentMSecsSinceEpoch());
  entry["transport"] = transport;
  if (id >= 0) entry["id"] = id;
  entry["cmd"] = cmd;
  if (!params.isEmpty()) entry["params"] = params;
  entry["line"] = line;
  QFile file(command_log_path_);
  if (!file.open(QIODevice::Append | QIODevice::WriteOnly)) return;
  file.write(QJsonDocument(entry).toJson(QJsonDocument::Compact));
  file.write("\n");
  file.flush();
  file.close();
}

void BackendClient::OnReadyRead() {
  buffer_.append(socket_.readAll());
  while (true) {
    const int newline = buffer_.indexOf('\n');
    if (newline < 0) {
      // 无换行的超长数据：丢弃，避免缓冲无界增长。
      if (buffer_.size() > kMaxLineBytes) buffer_.clear();
      return;
    }
    QByteArray line = buffer_.left(newline);
    buffer_.remove(0, newline + 1);
    if (line.endsWith('\r')) line.chop(1);
    if (line.size() > kMaxLineBytes) continue;

    const QJsonDocument doc = QJsonDocument::fromJson(line);
    if (!doc.isObject()) continue;
    const QJsonObject object = doc.object();
    if (!object.contains("event")) continue;
    emit eventReceived(object);
  }
}

void BackendClient::OnConnected() {
  emit connected();
}

void BackendClient::OnDisconnected() {
  ResetBuffer();
  emit disconnected();
}

void BackendClient::ResetBuffer() {
  buffer_.clear();
}
