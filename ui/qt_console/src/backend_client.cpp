#include "backend_client.h"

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
  if (!isConnected()) return false;
  if (json_supported_) {
    QJsonObject object;
    QString error;
    if (!CommandRegistry::encodeJson(cmd, params, next_id_++, &object,
                                     &error)) {
      emit localError(error);
      return false;
    }
    const QByteArray line =
        QJsonDocument(object).toJson(QJsonDocument::Compact) + '\n';
    const bool ok = socket_.write(line) == line.size();
    socket_.flush();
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

bool BackendClient::sendText(const QString& line) {
  if (!isConnected()) return false;
  const QByteArray bytes = line.toUtf8() + '\n';
  const bool ok = socket_.write(bytes) == bytes.size();
  socket_.flush();
  return ok;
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
