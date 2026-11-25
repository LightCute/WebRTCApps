#include "remote_agent.h"

#include <QJsonValue>
#include <QTimer>

#include "app_state.h"

RemoteAgent::RemoteAgent(RemoteCommandSink* sink, AppState* state,
                         QObject* parent)
    : QObject(parent), sink_(sink), state_(state) {
  state_timer_ = new QTimer(this);
  state_timer_->setSingleShot(true);
  connect(state_timer_, &QTimer::timeout, this, [this] {
    if (!ReadyForRequests()) return;
    QJsonObject extra;
    extra[QStringLiteral("status")] = BuildStatus();
    SendEvent(QStringLiteral("state"), extra);
  });
  devices_timer_ = new QTimer(this);
  devices_timer_->setSingleShot(true);
  connect(devices_timer_, &QTimer::timeout, this, [this] {
    if (!ReadyForRequests()) return;
    SendEvent(QStringLiteral("devices_changed"));
  });
}

bool RemoteAgent::HandleDcMessage(const QString& text) {
  const QJsonObject rc = remote_protocol::ParseEnvelope(text);
  if (rc.isEmpty() || !remote_protocol::IsRequest(rc)) return false;
  HandleRequest(rc);
  return true;
}

bool RemoteAgent::ReadyForRequests() const {
  if (dc_open_) return true;
  if (state_ == nullptr) return false;
  const AppStateData& data = state_->data();
  return data.inCall && data.dcOpen;
}

void RemoteAgent::SetDcOpen(bool open) { dc_open_ = open; }

void RemoteAgent::HandleRequest(const QJsonObject& rc) {
  const int rc_id = rc.value(QStringLiteral("id")).toInt(-1);
  const QString op = rc.value(QStringLiteral("op")).toString();
  LogMessage(QStringLiteral("收到 %1").arg(remote_protocol::OpToCommand(op)));
  if (op == QStringLiteral("hello")) {
    QJsonObject extra;
    extra[QStringLiteral("proto")] = remote_protocol::kVersion;
    extra[QStringLiteral("allowed")] = allowed_;
    QJsonArray caps;
    caps.append(QStringLiteral("video"));
    caps.append(QStringLiteral("audio"));
    extra[QStringLiteral("caps")] = caps;
    Reply(rc_id, true, QString(), QString(), extra);
    LogMessage(QStringLiteral("回执 remote_hello ok"));
    return;
  }
  if (!allowed_) {
    Reply(rc_id, false, QStringLiteral("denied"),
          QStringLiteral("remote control disabled"));
    LogMessage(QStringLiteral("回执 %1 denied").arg(
        remote_protocol::OpToCommand(op)));
    return;
  }
  if (!ReadyForRequests()) {
    Reply(rc_id, false, QStringLiteral("not_in_call"),
          QStringLiteral("no active data channel"));
    LogMessage(QStringLiteral("回执 %1 not_in_call").arg(
        remote_protocol::OpToCommand(op)));
    return;
  }

  if (!remote_protocol::IsKnownOp(op)) {
    Reply(rc_id, false, QStringLiteral("unsupported_op"),
          QStringLiteral("unknown op: %1").arg(op));
    LogMessage(QStringLiteral("回执 %1 unsupported").arg(
        remote_protocol::OpToCommand(op)));
    return;
  }
  const QVariantMap params =
      rc.value(QStringLiteral("params")).toObject().toVariantMap();
  QJsonObject json_params;
  QString error;
  if (!remote_protocol::BuildParams(op, params, &json_params, &error)) {
    Reply(rc_id, false, QStringLiteral("bad_request"), error);
    return;
  }

  if (op == QStringLiteral("list")) {
    StartCollect(rc_id, op,
                 {QStringLiteral("get_video_devices"),
                  QStringLiteral("get_video_status"),
                  QStringLiteral("get_audio_devices"),
                  QStringLiteral("get_audio_output_devices"),
                  QStringLiteral("get_audio_status")},
                 2500);
    return;
  }
  if (op == QStringLiteral("status")) {
    StartCollect(rc_id, op,
                 {QStringLiteral("get_video_status"),
                  QStringLiteral("get_audio_status")},
                 1000);
    return;
  }
  if (op == QStringLiteral("video.caps")) {
    const QString id = json_params.value(QStringLiteral("id")).toString();
    StartOp(rc_id, op, QStringLiteral("get_video_device_capabilities"),
            {{QStringLiteral("id"), id}}, id);
    return;
  }

  QString command;
  QVariantMap command_params;
  if (op == QStringLiteral("video.on")) {
    command = QStringLiteral("video_on");
  } else if (op == QStringLiteral("video.off")) {
    command = QStringLiteral("video_off");
  } else if (op == QStringLiteral("video.device")) {
    command = QStringLiteral("set_video_device");
    command_params[QStringLiteral("id")] =
        json_params.value(QStringLiteral("id")).toString();
  } else if (op == QStringLiteral("video.profile")) {
    command = QStringLiteral("set_video_profile");
    command_params[QStringLiteral("width")] =
        json_params.value(QStringLiteral("width")).toInt();
    command_params[QStringLiteral("height")] =
        json_params.value(QStringLiteral("height")).toInt();
    command_params[QStringLiteral("fps")] =
        json_params.value(QStringLiteral("fps")).toInt();
  } else if (op == QStringLiteral("audio.on")) {
    command = QStringLiteral("audio_on");
  } else if (op == QStringLiteral("audio.off")) {
    command = QStringLiteral("audio_off");
  } else if (op == QStringLiteral("audio.in")) {
    command = QStringLiteral("set_audio_device");
    command_params[QStringLiteral("id")] =
        json_params.value(QStringLiteral("id")).toString();
  } else if (op == QStringLiteral("audio.out")) {
    command = QStringLiteral("set_audio_output_device");
    command_params[QStringLiteral("id")] =
        json_params.value(QStringLiteral("id")).toString();
  } else if (op == QStringLiteral("video.bitrate")) {
    command = QStringLiteral("set_bitrate");
    command_params[QStringLiteral("kbps")] =
        json_params.value(QStringLiteral("kbps")).toInt();
  } else if (op == QStringLiteral("video.framerate")) {
    command = QStringLiteral("set_framerate");
    command_params[QStringLiteral("fps")] =
        json_params.value(QStringLiteral("fps")).toInt();
  } else if (op == QStringLiteral("video.degradation")) {
    command = QStringLiteral("set_degradation");
    command_params[QStringLiteral("mode")] =
        json_params.value(QStringLiteral("mode")).toString();
  } else if (op == QStringLiteral("video.keyframe")) {
    command = QStringLiteral("request_keyframe");
  } else if (op == QStringLiteral("audio.volume")) {
    command = QStringLiteral("set_audio_config");
    command_params[QStringLiteral("key")] = QStringLiteral("speaker_volume");
    command_params[QStringLiteral("value")] =
        QString::number(json_params.value(QStringLiteral("percent")).toInt());
  } else if (op == QStringLiteral("audio.speaker_mute")) {
    command = QStringLiteral("speaker_mute");
    command_params[QStringLiteral("muted")] =
        json_params.value(QStringLiteral("on")).toBool();
  } else if (op == QStringLiteral("audio.mic_mute")) {
    command = QStringLiteral("set_audio_config");
    command_params[QStringLiteral("key")] = QStringLiteral("mic_muted");
    command_params[QStringLiteral("value")] =
        json_params.value(QStringLiteral("on")).toBool()
            ? QStringLiteral("on")
            : QStringLiteral("off");
  } else if (op == QStringLiteral("audio.speaker_power")) {
    const bool on = json_params.value(QStringLiteral("on")).toBool();
    command = on ? QStringLiteral("speaker_on") : QStringLiteral("speaker_off");
  } else if (op == QStringLiteral("audio.processing")) {
    command = QStringLiteral("set_audio_processing");
    command_params[QStringLiteral("flag")] =
        json_params.value(QStringLiteral("flag")).toString();
    command_params[QStringLiteral("enabled")] =
        json_params.value(QStringLiteral("on")).toBool();
  } else {
    Reply(rc_id, false, QStringLiteral("unsupported_op"),
          QStringLiteral("unknown op: %1").arg(op));
    LogMessage(QStringLiteral("回执 %1 unsupported").arg(
        remote_protocol::OpToCommand(op)));
    return;
  }
  StartOp(rc_id, op, command, command_params);
}

void RemoteAgent::StartOp(int rc_id, const QString& op,
                          const QString& command, const QVariantMap& params,
                          const QString& device_id) {
  int ipc_id = -1;
  if (!sink_->Send(command, params, &ipc_id) || ipc_id < 0) {
    Reply(rc_id, false, QStringLiteral("command_failed"),
          QStringLiteral("failed to send %1").arg(command));
    return;
  }
  auto* timer = new QTimer(this);
  timer->setSingleShot(true);
  connect(timer, &QTimer::timeout, this, [this, ipc_id] {
    auto it = pending_.find(ipc_id);
    if (it == pending_.end()) return;
    OpPending pending = it.value();
    pending_.erase(it);
    if (pending.timer != nullptr) {
      pending.timer->stop();
      pending.timer->deleteLater();
    }
    Reply(pending.rc_id, false, QStringLiteral("timeout"),
          QStringLiteral("local command timed out"));
  });
  TrackInternal(ipc_id);
  timer->start(reply_timeout_ms_);
  OpPending pending;
  pending.rc_id = rc_id;
  pending.op = op;
  pending.command = command;
  pending.device_id = device_id;
  pending.timer = timer;
  pending_.insert(ipc_id, pending);
}

void RemoteAgent::StartCollect(int rc_id, const QString& op,
                               const QStringList& commands, int timeout_ms) {
  Collect collect;
  collect.rc_id = rc_id;
  collect.op = op;
  for (const QString& command : commands) {
    int ipc_id = -1;
    if (!sink_->Send(command, {}, &ipc_id) || ipc_id < 0) continue;
    TrackInternal(ipc_id);
    collect.waiting.insert(ipc_id);
  }
  if (collect.waiting.isEmpty()) {
    FinishCollect(collect);
    return;
  }
  auto* timer = new QTimer(this);
  timer->setSingleShot(true);
  connect(timer, &QTimer::timeout, this, [this, rc_id] {
    auto it = collecting_.find(rc_id);
    if (it == collecting_.end()) return;
    Collect collect = it.value();
    collecting_.erase(it);
    if (collect.timer != nullptr) {
      collect.timer->stop();
      collect.timer->deleteLater();
      collect.timer = nullptr;
    }
    FinishCollect(collect);
  });
  timer->start(timeout_ms);
  collect.timer = timer;
  collecting_.insert(rc_id, collect);
}

bool RemoteAgent::MarkCollect(int ipc_id) {
  int finished_rc = -1;
  for (auto it = collecting_.begin(); it != collecting_.end(); ++it) {
    if (it.value().waiting.remove(ipc_id) && it.value().waiting.isEmpty()) {
      finished_rc = it.key();
      break;
    }
  }
  if (finished_rc < 0) return false;
  Collect collect = collecting_.take(finished_rc);
  if (collect.timer != nullptr) {
    collect.timer->stop();
    collect.timer->deleteLater();
    collect.timer = nullptr;
  }
  FinishCollect(collect);
  return true;
}

void RemoteAgent::FinishCollect(const Collect& collect) {
  QJsonObject extra;
  if (collect.op == QStringLiteral("list")) {
    const QJsonObject devices = BuildDevices();
    for (auto it = devices.constBegin(); it != devices.constEnd(); ++it) {
      extra.insert(it.key(), it.value());
    }
  } else {
    extra[QStringLiteral("status")] = BuildStatus();
  }
  if (collect.timer != nullptr) {
    collect.timer->stop();
    collect.timer->deleteLater();
  }
  Reply(collect.rc_id, true, QString(), QString(), extra);
  LogMessage(QStringLiteral("回执 %1 ok").arg(
      remote_protocol::OpToCommand(collect.op)));
}

void RemoteAgent::FinishOp(int ipc_id, const QJsonObject& result) {
  auto it = pending_.find(ipc_id);
  if (it == pending_.end()) return;
  OpPending pending = it.value();
  pending_.erase(it);
  if (pending.timer != nullptr) {
    pending.timer->stop();
    pending.timer->deleteLater();
  }
  const bool ok = result.value(QStringLiteral("ok")).toBool(false);
  const QString code = result.value(QStringLiteral("code")).toString();
  const QString msg = result.value(QStringLiteral("msg")).toString();
  QJsonObject extra;
  if (pending.op == QStringLiteral("video.caps")) {
    if (ok) {
      extra[QStringLiteral("device_id")] = pending.device_id;
      extra[QStringLiteral("formats")] =
          caps_.value(pending.device_id);
    }
    Reply(pending.rc_id, ok,
          ok ? QString() : (code.isEmpty() ? QStringLiteral("device_not_found")
                                           : code),
          msg, extra);
    LogMessage(QStringLiteral("回执 remote_caps %1")
                   .arg(ok ? QStringLiteral("ok")
                           : (code.isEmpty() ? QStringLiteral("failed")
                                             : code)));
    return;
  }
  extra[QStringLiteral("status")] = BuildStatus();
  Reply(pending.rc_id, ok,
        ok ? QString() : (code.isEmpty() ? QStringLiteral("command_failed")
                                         : code),
        msg, extra);
  LogMessage(QStringLiteral("回执 %1 %2")
                 .arg(remote_protocol::OpToCommand(pending.op),
                      ok ? QStringLiteral("ok")
                         : (code.isEmpty() ? QStringLiteral("failed") : code)));
}

void RemoteAgent::OnBackendEvent(const QJsonObject& event) {
  const QString name = event.value(QStringLiteral("event")).toString();
  if (name == QStringLiteral("command.result")) {
    const int id = event.value(QStringLiteral("id")).toInt(-1);
    if (id < 0) return;
    if (pending_.contains(id)) {
      FinishOp(id, event);
    } else {
      MarkCollect(id);
    }
    return;
  }
  if (name == QStringLiteral("video_device_capabilities")) {
    const QString id = event.value(QStringLiteral("id")).toString();
    if (!id.isEmpty()) {
      caps_[id] = event.value(QStringLiteral("formats")).toArray();
    }
    return;
  }
  if (name == QStringLiteral("video_devices_changed") ||
      name == QStringLiteral("audio_devices_changed") ||
      name == QStringLiteral("audio_output_devices_changed") ||
      name == QStringLiteral("video_device") ||
      name == QStringLiteral("audio_device") ||
      name == QStringLiteral("audio_output_device")) {
    ScheduleDevices();
    ScheduleState();
    return;
  }
  if (name == QStringLiteral("video.state") ||
      name == QStringLiteral("audio.state") ||
      name == QStringLiteral("video_params") ||
      name == QStringLiteral("video_profile") ||
      name == QStringLiteral("video_device") ||
      name == QStringLiteral("audio_device") ||
      name == QStringLiteral("audio_output_device")) {
    ScheduleState();
  }
}

void RemoteAgent::SetAllowed(bool allowed) {
  if (allowed_ == allowed) return;
  allowed_ = allowed;
  QJsonObject out;
  out[QStringLiteral("event")] = QStringLiteral("remote_policy");
  out[QStringLiteral("allowed")] = allowed_;
  emit eventReceived(out);
}

void RemoteAgent::LogMessage(const QString& msg) {
  emit eventReceived(
      QJsonObject{{"event", "dc.control"}, {"msg", msg}});
}

void RemoteAgent::Reply(int rc_id, bool ok, const QString& code,
                        const QString& msg, const QJsonObject& extra) {
  if (rc_id < 0) return;
  QJsonObject rc = remote_protocol::MakeResponse(rc_id, ok);
  if (!code.isEmpty()) rc[QStringLiteral("code")] = code;
  if (!msg.isEmpty()) rc[QStringLiteral("msg")] = msg;
  for (auto it = extra.constBegin(); it != extra.constEnd(); ++it) {
    rc.insert(it.key(), it.value());
  }
  int ignored = -1;
  sink_->Send(QStringLiteral("data_channel_msg"),
              {{QStringLiteral("text"), remote_protocol::ToText(rc)}},
              &ignored);
  TrackInternal(ignored);
}

void RemoteAgent::SendEvent(const QString& ev, const QJsonObject& extra) {
  QJsonObject rc = remote_protocol::MakeEvent(ev);
  for (auto it = extra.constBegin(); it != extra.constEnd(); ++it) {
    rc.insert(it.key(), it.value());
  }
  int ignored = -1;
  sink_->Send(QStringLiteral("data_channel_msg"),
              {{QStringLiteral("text"), remote_protocol::ToText(rc)}},
              &ignored);
  TrackInternal(ignored);
}

void RemoteAgent::TrackInternal(int id) {
  if (id < 0) return;
  internal_ids_.insert(id);
  if (internal_ids_.size() > 256) internal_ids_.clear();
}

QJsonObject RemoteAgent::BuildStatus() const {
  QJsonObject status;
  if (state_ == nullptr) return status;
  const AppStateData& data = state_->data();
  status[QStringLiteral("video_enabled")] = data.videoEnabled;
  status[QStringLiteral("video_device_id")] = data.videoDeviceId;
  status[QStringLiteral("video_device_name")] = data.videoDeviceName;
  status[QStringLiteral("width")] = data.captureWidth;
  status[QStringLiteral("height")] = data.captureHeight;
  status[QStringLiteral("fps")] = data.captureFps;
  status[QStringLiteral("audio_enabled")] = data.audioEnabled;
  status[QStringLiteral("audio_device_id")] = data.audioInId;
  status[QStringLiteral("audio_device_name")] = data.audioInName;
  status[QStringLiteral("audio_output_device_id")] = data.audioOutId;
  status[QStringLiteral("audio_output_device_name")] = data.audioOutName;
  status[QStringLiteral("bitrate_kbps")] = data.bitrateKbps;
  status[QStringLiteral("encode_fps")] = data.encodeFps;
  status[QStringLiteral("degradation")] = data.degradation;
  status[QStringLiteral("speaker_volume")] = data.speakerVolume;
  status[QStringLiteral("speaker_muted")] = data.speakerMuted;
  status[QStringLiteral("mic_muted")] = data.micMuted;
  status[QStringLiteral("speaker_enabled")] = data.speakerEnabled;
  status[QStringLiteral("aec")] = data.aec;
  status[QStringLiteral("ns")] = data.ns;
  status[QStringLiteral("agc")] = data.agc;
  return status;
}

QJsonObject RemoteAgent::BuildDevices() const {
  QJsonObject out;
  out[QStringLiteral("video_devices")] = BuildVideoDevices();
  out[QStringLiteral("audio_in")] = BuildAudioDevices(false);
  out[QStringLiteral("audio_out")] = BuildAudioDevices(true);
  out[QStringLiteral("status")] = BuildStatus();
  return out;
}

QJsonArray RemoteAgent::BuildVideoDevices() const {
  QJsonArray devices;
  if (state_ != nullptr) {
    for (const VideoDeviceInfo& device : state_->data().videoDevices) {
      QJsonObject item;
      item[QStringLiteral("id")] = device.id;
      item[QStringLiteral("name")] = device.name;
      item[QStringLiteral("synthetic")] = device.synthetic;
      item[QStringLiteral("width")] = device.defaultWidth;
      item[QStringLiteral("height")] = device.defaultHeight;
      item[QStringLiteral("fps")] = device.defaultFps;
      devices.append(item);
    }
  }
  return devices;
}

QJsonArray RemoteAgent::BuildAudioDevices(bool output) const {
  QJsonArray devices;
  if (state_ != nullptr) {
    const QVector<AudioDeviceInfo>& list =
        output ? state_->data().audioOutDevices : state_->data().audioInDevices;
    for (const AudioDeviceInfo& device : list) {
      QJsonObject item;
      item[QStringLiteral("id")] = device.id;
      item[QStringLiteral("name")] = device.name;
      item[QStringLiteral("available")] = device.availability;
      item[QStringLiteral("hardware_sample_rate")] = device.hardwareSampleRate;
      item[QStringLiteral("hardware_channels")] = device.hardwareChannels;
      item[QStringLiteral("default")] = device.isDefault;
      devices.append(item);
    }
  }
  return devices;
}

void RemoteAgent::ScheduleState() {
  if (state_timer_ == nullptr || !ReadyForRequests()) return;
  state_timer_->start(150);
}

void RemoteAgent::ScheduleDevices() {
  if (devices_timer_ == nullptr || !ReadyForRequests()) return;
  devices_timer_->start(150);
}
