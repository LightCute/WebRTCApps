#include "remote_controller.h"

#include <QJsonArray>
#include <QTimer>

namespace {

QJsonObject FieldsForResult(const QString& op, bool ok, const QString& code,
                            const QString& msg) {
  QJsonObject out;
  out[QStringLiteral("cmd")] = remote_protocol::OpToCommand(op);
  out[QStringLiteral("ok")] = ok;
  if (!code.isEmpty()) out[QStringLiteral("code")] = code;
  if (!msg.isEmpty()) out[QStringLiteral("msg")] = msg;
  return out;
}

}  // namespace

RemoteController::RemoteController(RemoteCommandSink* sink, QObject* parent)
    : QObject(parent), sink_(sink) {}

bool RemoteController::Request(const QString& op, const QVariantMap& params,
                               bool report) {
  if (!remote_protocol::IsKnownOp(op)) {
    if (report) {
      EmitResult(op, false, QStringLiteral("unsupported_op"),
                 QStringLiteral("未知操作 %1").arg(op));
    }
    return false;
  }
  if (!dc_open_) {
    if (report) {
      EmitResult(op, false, QStringLiteral("not_in_call"),
                 QStringLiteral("数据通道未打开"));
    }
    return false;
  }
  QJsonObject json_params;
  QString error;
  if (!remote_protocol::BuildParams(op, params, &json_params, &error)) {
    if (report) {
      EmitResult(op, false, QStringLiteral("bad_request"), error);
    }
    return false;
  }
  Send(op, json_params, report);
  return true;
}

void RemoteController::Send(const QString& op, const QJsonObject& params,
                            bool report) {
  const int id = next_id_++;
  auto* timer = new QTimer(this);
  timer->setSingleShot(true);
  connect(timer, &QTimer::timeout, this, [this, id, op] {
    auto it = pending_.find(id);
    if (it == pending_.end()) return;
    const bool should_report = it.value().report;
    it.value().timer->deleteLater();
    pending_.erase(it);
    if (should_report) {
      EmitResult(op, false, QStringLiteral("timeout"),
                 QStringLiteral("远端 3 秒内无响应"));
      emit eventReceived(QJsonObject{
          {"event", "dc.control"},
          {"msg", QStringLiteral("%1 超时").arg(
                      remote_protocol::OpToCommand(op))}});
    }
    if (op == QStringLiteral("hello")) {
      supported_known_ = true;
      supported_ = false;
      hello_sent_ = false;  // 允许切页/刷新时重试
      QJsonObject fields;
      fields[QStringLiteral("supported")] = false;
      fields[QStringLiteral("reason")] = QStringLiteral("no_agent");
      Emit(QStringLiteral("remote_supported"), fields);
    }
  });
  timer->start(request_timeout_ms_);
  pending_.insert(id, Pending{op, timer, report});

  const QString text =
      remote_protocol::ToText(remote_protocol::MakeRequest(id, op, params));
  int ipc_id = -1;
  const bool sent = sink_->Send(QStringLiteral("data_channel_msg"),
                                {{QStringLiteral("text"), text}}, &ipc_id);
  if (sent && ipc_id >= 0) {
    internal_ids_.insert(ipc_id);
    if (internal_ids_.size() > 256) internal_ids_.clear();
  }
  if (report) {
    emit eventReceived(QJsonObject{
        {"event", "dc.control"},
        {"msg", QStringLiteral("发送 %1").arg(remote_protocol::OpToCommand(op))}});
  }
  if (!sent) {
    auto it = pending_.find(id);
    if (it != pending_.end()) {
      it.value().timer->deleteLater();
      pending_.erase(it);
    }
    if (report) {
      EmitResult(op, false, QStringLiteral("command_failed"),
                 QStringLiteral("命令未发送"));
    }
  }
}

void RemoteController::OnDcOpen() {
  dc_open_ = true;
  hello_sent_ = false;
  supported_known_ = false;
  supported_ = false;
  EnsureHandshake();
}

void RemoteController::SetDcOpen(bool open) {
  if (open == dc_open_) {
    if (open) EnsureHandshake();
    return;
  }
  if (open) {
    OnDcOpen();
  } else {
    OnDcClosed();
  }
}

void RemoteController::OnDcClosed() {
  dc_open_ = false;
  hello_sent_ = false;
  supported_known_ = true;
  supported_ = false;
  last_caps_id_.clear();
  last_status_device_id_.clear();
  ClearPending();
  QJsonObject supported;
  supported[QStringLiteral("supported")] = false;
  supported[QStringLiteral("reason")] = QStringLiteral("dc_closed");
  Emit(QStringLiteral("remote_supported"), supported);
  QJsonObject empty;
  empty[QStringLiteral("video_devices")] = QJsonArray();
  empty[QStringLiteral("audio_in")] = QJsonArray();
  empty[QStringLiteral("audio_out")] = QJsonArray();
  Emit(QStringLiteral("remote_devices"), empty);
}

void RemoteController::EnsureHandshake() {
  if (!dc_open_ || hello_sent_) return;
  hello_sent_ = true;
  Request(QStringLiteral("hello"), {}, false);
}

bool RemoteController::HandleDcMessage(const QString& text) {
  const QJsonObject rc = remote_protocol::ParseEnvelope(text);
  if (rc.isEmpty()) return false;
  if (remote_protocol::IsEvent(rc)) {
    HandleEvent(rc);
    return true;
  }
  if (remote_protocol::IsResponse(rc)) {
    HandleResponse(rc);
    return true;
  }
  return false;  // 请求交给 agent
}

void RemoteController::HandleResponse(const QJsonObject& rc) {
  const int id = rc.value(QStringLiteral("id")).toInt(-1);
  auto it = pending_.find(id);
  if (it == pending_.end()) return;  // 超时后的迟到回执：消费但忽略
  Pending pending = it.value();
  pending_.erase(it);
  if (pending.timer != nullptr) {
    pending.timer->stop();
    pending.timer->deleteLater();
  }

  const bool ok = rc.value(QStringLiteral("ok")).toBool(false);
  const QString code = rc.value(QStringLiteral("code")).toString();
  const QString msg = rc.value(QStringLiteral("msg")).toString();

  if (pending.op == QStringLiteral("hello")) {
    supported_known_ = true;
    supported_ = ok;
    if (!ok) hello_sent_ = false;
    QJsonObject fields;
    fields[QStringLiteral("supported")] = ok;
    fields[QStringLiteral("proto")] = rc.value(QStringLiteral("proto")).toInt(1);
    fields[QStringLiteral("allowed")] =
        rc.value(QStringLiteral("allowed")).toBool(true);
    if (!ok) {
      fields[QStringLiteral("reason")] =
          code.isEmpty() ? QStringLiteral("unsupported") : code;
    }
    Emit(QStringLiteral("remote_supported"), fields);
    if (ok) Request(QStringLiteral("list"), {}, false);
    return;
  }

  const QJsonObject status = rc.value(QStringLiteral("status")).toObject();
  if (!status.isEmpty()) {
    EmitStatus(status);
    MaybeRequestCaps(status);
    UpdateStatusDevice(status, pending.op != QStringLiteral("list"));
  }

  if (!ok) {
    if (pending.report) {
      EmitResult(pending.op, false,
                 code.isEmpty() ? QStringLiteral("command_failed") : code, msg);
      emit eventReceived(QJsonObject{
          {"event", "dc.control"},
          {"msg", QStringLiteral("%1 失败 %2").arg(
                      remote_protocol::OpToCommand(pending.op), code)}});
    }
    return;
  }

  if (pending.op == QStringLiteral("list")) {
    QJsonObject fields;
    fields[QStringLiteral("video_devices")] =
        rc.value(QStringLiteral("video_devices")).toArray();
    fields[QStringLiteral("audio_in")] =
        rc.value(QStringLiteral("audio_in")).toArray();
    fields[QStringLiteral("audio_out")] =
        rc.value(QStringLiteral("audio_out")).toArray();
    fields[QStringLiteral("status")] = status;
    Emit(QStringLiteral("remote_devices"), fields);
  } else if (pending.op == QStringLiteral("video.caps")) {
    QJsonObject fields;
    fields[QStringLiteral("id")] =
        rc.value(QStringLiteral("device_id")).toString();
    fields[QStringLiteral("formats")] =
        rc.value(QStringLiteral("formats")).toArray();
    Emit(QStringLiteral("remote_caps"), fields);
  }

  if (pending.report) {
    EmitResult(pending.op, true, QString(), QString());
    emit eventReceived(QJsonObject{
        {"event", "dc.control"},
        {"msg", QStringLiteral("%1 ok").arg(
                    remote_protocol::OpToCommand(pending.op))}});
  }
}

void RemoteController::HandleEvent(const QJsonObject& rc) {
  const QString ev = rc.value(QStringLiteral("ev")).toString();
  if (ev == QStringLiteral("state")) {
    const QJsonObject status = rc.value(QStringLiteral("status")).toObject();
    EmitStatus(status);
    MaybeRequestCaps(status);
    UpdateStatusDevice(status, true);
  } else if (ev == QStringLiteral("devices_changed")) {
    Emit(QStringLiteral("remote_devices_changed"), QJsonObject());
    Request(QStringLiteral("list"), {}, false);
  } else if (ev == QStringLiteral("policy")) {
    QJsonObject fields;
    fields[QStringLiteral("allowed")] =
        rc.value(QStringLiteral("allowed")).toBool(true);
    Emit(QStringLiteral("remote_policy"), fields);
  }
}

void RemoteController::Emit(const QString& name, const QJsonObject& fields) {
  QJsonObject out = fields;
  out[QStringLiteral("event")] = name;
  emit eventReceived(out);
}

void RemoteController::EmitStatus(const QJsonObject& status) {
  if (status.isEmpty()) return;
  Emit(QStringLiteral("remote_status"), remote_protocol::FlattenStatus(status));
}

void RemoteController::EmitResult(const QString& op, bool ok,
                                  const QString& code, const QString& msg) {
  Emit(QStringLiteral("remote_control.result"),
       FieldsForResult(op, ok, code, msg));
}

void RemoteController::MaybeRequestCaps(const QJsonObject& status) {
  const QString id = status.value(QStringLiteral("video_device_id")).toString();
  if (id.isEmpty() || id == last_caps_id_) return;
  last_caps_id_ = id;
  QJsonObject params;
  params[QStringLiteral("id")] = id;
  Send(QStringLiteral("video.caps"), params, false);
}

void RemoteController::UpdateStatusDevice(const QJsonObject& status,
                                          bool request_list) {
  const QString id = status.value(QStringLiteral("video_device_id")).toString();
  if (id.isEmpty()) return;
  if (id == last_status_device_id_) return;
  last_status_device_id_ = id;
  if (request_list) Request(QStringLiteral("list"), {}, false);
}

void RemoteController::ClearPending() {
  for (auto& pending : pending_) {
    if (pending.timer != nullptr) {
      pending.timer->stop();
      pending.timer->deleteLater();
    }
  }
  pending_.clear();
}
