#include "app_state.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonValue>

namespace {

qint64 NowMs() {
  return QDateTime::currentMSecsSinceEpoch();
}

void RecordAction(AppStateData* d, const QString& command, bool ok,
                  const QString& code, const QString& channel = QString()) {
  if (d == nullptr) return;
  ActionInfo action;
  action.command = command;
  action.ok = ok;
  action.code = code;
  action.channel = channel;
  action.atMs = NowMs();
  d->lastAction = action;
  d->recentActions.append(action);
  while (d->recentActions.size() > 20) d->recentActions.removeFirst();
}

QString ErrorText(const QJsonObject& event) {
  const QString code = event.value("code").toString();
  const QString msg = event.value("msg").toString();
  if (code.isEmpty()) return msg;
  if (msg.isEmpty()) return code;
  return code + ": " + msg;
}

QString AvailabilityText(const QJsonValue& v);

void ParseVideoDevices(const QJsonValue& value,
                       QVector<VideoDeviceInfo>* out) {
  out->clear();
  for (const auto& entry : value.toArray()) {
    const QJsonObject o = entry.toObject();
    VideoDeviceInfo info;
    info.id = o.value("id").toString();
    info.name = o.value("name").toString();
    info.synthetic = o.value("synthetic").toBool();
    info.defaultWidth = o.value("width").toInt();
    info.defaultHeight = o.value("height").toInt();
    info.defaultFps = o.value("fps").toInt();
    out->append(info);
  }
}

void ParseAudioDevices(const QJsonValue& value,
                       QVector<AudioDeviceInfo>* out,
                       bool with_default) {
  out->clear();
  for (const auto& entry : value.toArray()) {
    const QJsonObject o = entry.toObject();
    AudioDeviceInfo info;
    info.id = o.value("id").toString();
    info.name = o.value("name").toString();
    info.availability = AvailabilityText(o.value("available"));
    info.available = info.availability != "no";
    info.hardwareSampleRate = o.value("hardware_sample_rate").toInt();
    info.hardwareChannels = o.value("hardware_channels").toInt();
    if (with_default) info.isDefault = o.value("is_default").toBool(false);
    out->append(info);
  }
}

QString AvailabilityText(const QJsonValue& v) {
  if (v.isBool()) return v.toBool() ? "yes" : "no";
  if (v.isString() && !v.toString().isEmpty()) return v.toString();
  return "unknown";
}

void ParseStatsSnapshot(const QJsonObject& event, AppStateData* data) {
  data->hasStatsSnapshot = true;
  data->statsSnapshotAtMs = QDateTime::currentMSecsSinceEpoch();

  for (const auto& value : event.value("inbound_rtp").toArray()) {
    const QJsonObject s = value.toObject();
    const QString kind = s.value("kind").toString();
    if (kind == "video" && !data->videoInbound.present) {
      SnapshotVideoInbound& in = data->videoInbound;
      in.present = true;
      in.codec = s.value("codec").toString();
      in.width = s.value("frame_width").toInt();
      in.height = s.value("frame_height").toInt();
      in.fps = static_cast<int>(s.value("frames_per_second").toDouble());
      in.framesDecoded = s.value("frames_decoded").toInt();
      in.framesDropped = s.value("frames_dropped").toInt();
      in.packetsReceived = s.value("packets_received").toInt();
      in.bytesReceived = static_cast<qint64>(s.value("bytes_received").toDouble());
      in.packetsLost = s.value("packets_lost").toInt();
      in.jitterMs = s.value("jitter").toDouble() * 1000.0;
    } else if (kind == "audio" && !data->audioInbound.present) {
      SnapshotAudioInbound& in = data->audioInbound;
      in.present = true;
      in.codec = s.value("codec").toString();
      in.packetsReceived = s.value("packets_received").toInt();
      in.bytesReceived = static_cast<qint64>(s.value("bytes_received").toDouble());
      in.packetsLost = s.value("packets_lost").toInt();
      in.jitterMs = s.value("jitter").toDouble() * 1000.0;
      in.audioLevel = s.value("audio_level").toDouble();
    }
  }

  for (const auto& value : event.value("outbound_rtp").toArray()) {
    const QJsonObject s = value.toObject();
    const QString kind = s.value("kind").toString();
    if (kind == "video" && !data->videoOutbound.present) {
      SnapshotVideoOutbound& out = data->videoOutbound;
      out.present = true;
      out.codec = s.value("codec").toString();
      out.packetsSent = s.value("packets_sent").toInt();
      out.bytesSent = static_cast<qint64>(s.value("bytes_sent").toDouble());
      out.targetBitrateBps = s.value("target_bitrate").toDouble();
      out.framesEncoded = s.value("frames_encoded").toInt();
      out.fps = static_cast<int>(s.value("frames_per_second").toDouble());
      out.qualityLimitation =
          s.value("quality_limitation_reason").toString();
    } else if (kind == "audio" && !data->audioOutbound.present) {
      SnapshotAudioOutbound& out = data->audioOutbound;
      out.present = true;
      out.codec = s.value("codec").toString();
      out.packetsSent = s.value("packets_sent").toInt();
      out.bytesSent = static_cast<qint64>(s.value("bytes_sent").toDouble());
      out.targetBitrateBps = s.value("target_bitrate").toDouble();
    }
  }

  for (const auto& value : event.value("remote_inbound_rtp").toArray()) {
    const QJsonObject s = value.toObject();
    const QString kind = s.value("kind").toString();
    SnapshotRemoteInbound* target =
        kind == "video"    ? &data->videoRemote
        : kind == "audio"  ? &data->audioRemote
                           : nullptr;
    if (target == nullptr || target->present) continue;
    target->present = true;
    target->rttMs = s.value("round_trip_time").toDouble() * 1000.0;
    target->fractionLost = s.value("fraction_lost").toDouble();
    target->jitterMs = s.value("jitter").toDouble() * 1000.0;
  }
}

// ===== 远端设备控制 =====

void ParseRemoteVideoDevices(const QJsonValue& value,
                             QVector<RemoteDeviceInfo>* out) {
  out->clear();
  for (const auto& entry : value.toArray()) {
    const QJsonObject o = entry.toObject();
    RemoteDeviceInfo info;
    info.id = o.value("id").toString();
    info.name = o.value("name").toString();
    info.synthetic = o.value("synthetic").toBool();
    info.width = o.value("width").toInt();
    info.height = o.value("height").toInt();
    info.fps = o.value("fps").toInt();
    out->append(info);
  }
}

void ParseRemoteAudioDevices(const QJsonValue& value,
                             QVector<RemoteAudioDevice>* out) {
  out->clear();
  for (const auto& entry : value.toArray()) {
    const QJsonObject o = entry.toObject();
    RemoteAudioDevice info;
    info.id = o.value("id").toString();
    info.name = o.value("name").toString();
    info.availability = AvailabilityText(o.value("available"));
    info.hardwareSampleRate = o.value("hardware_sample_rate").toInt();
    info.hardwareChannels = o.value("hardware_channels").toInt();
    info.isDefault = o.value("default").toBool(false);
    out->append(info);
  }
}

void ParseRemoteStatus(const QJsonObject& o, RemoteStatusInfo* status) {
  status->videoEnabled = o.value("video_enabled").toBool();
  status->videoDeviceId = o.value("video_device_id").toString();
  status->videoDeviceName = o.value("video_device_name").toString();
  status->width = o.value("width").toInt();
  status->height = o.value("height").toInt();
  status->fps = o.value("fps").toInt();
  status->audioEnabled = o.value("audio_enabled").toBool();
  status->audioInId = o.value("audio_device_id").toString();
  status->audioInName = o.value("audio_device_name").toString();
  status->audioOutId = o.value("audio_output_device_id").toString();
  status->audioOutName = o.value("audio_output_device_name").toString();
  status->bitrateKbps = o.value("bitrate_kbps").toInt();
  status->encodeFps = o.value("encode_fps").toInt();
  status->degradation = o.value("degradation").toString();
  status->speakerVolume = o.value("speaker_volume").toInt();
  status->speakerMuted = o.value("speaker_muted").toBool(false);
  status->micMuted = o.value("mic_muted").toBool(false);
  status->speakerEnabled = o.value("speaker_enabled").toBool(true);
  status->aec = o.value("aec").toBool(true);
  status->ns = o.value("ns").toBool(true);
  status->agc = o.value("agc").toBool(true);
}

QVector<VideoProfileOption> ParseRemoteCaps(const QJsonValue& value) {
  QVector<VideoProfileOption> profiles;
  for (const auto& format_value : value.toArray()) {
    const QJsonObject format = format_value.toObject();
    for (const auto& size_value : format.value("sizes").toArray()) {
      const QJsonObject size = size_value.toObject();
      if (!size.value("selectable").toBool(false)) continue;
      for (const auto& fps_value : size.value("fps").toArray()) {
        profiles.append({size.value("width").toInt(),
                         size.value("height").toInt(), fps_value.toInt()});
      }
    }
  }
  return profiles;
}

void RecomputeRemoteProfiles(RemoteInfo* remote) {
  QString id = remote->status.videoDeviceId;
  if (id.isEmpty() && !remote->videoDevices.isEmpty()) {
    id = remote->videoDevices.first().id;
  }
  remote->profilesDeviceId = id;
  remote->profiles = remote->capsById.value(id);
}

}  // namespace

AppState::AppState(QObject* parent) : QObject(parent) {}

void AppState::setOutgoingCallPeer(int peer_id) {
  if (peer_id <= 0) return;
  data_.inCall = true;
  data_.callUnknown = false;
  data_.peerId = peer_id;
  call_pending_ = true;
  emit changed();
}

void AppState::setBackendLink(const QString& link, int attempt, int in_ms) {
  if (data_.backendLink == link && data_.reconnectAttempt == attempt &&
      data_.reconnectInMs == in_ms) {
    return;
  }
  data_.backendLink = link;
  data_.reconnectAttempt = attempt;
  data_.reconnectInMs = in_ms;
  emit changed();
}

void AppState::setRemoteAgentEnabled(bool enabled) {
  if (data_.remote.agentEnabled == enabled) return;
  data_.remote.agentEnabled = enabled;
  emit changed();
}

void AppState::apply(const QJsonObject& event) {
  const QString name = event.value("event").toString();
  bool known = true;
  AppStateData& d = data_;

  if (name == "ipc.connected") {
    d.socketConnected = true;
    d.jsonSupported = event.value("json").toBool(false);
    d.availableCommands.clear();
    for (const auto& cmd : event.value("commands").toArray()) {
      d.availableCommands.append(cmd.toString());
    }
    // 新连接：等 peer_connection_status 回来再允许注册，避免把已登录的
    // daemon 重注册（会挂断正在进行的通话）。
    d.statusReceived = false;
  } else if (name == "signal_client.signed_in") {
    d.signedIn = true;
    d.myId = event.value("id").toInt();
  } else if (name == "signal_client.disconnected") {
    d.signedIn = false;
    d.inCall = false;
    d.callUnknown = false;
    d.peerId = 0;
    d.pcState.clear();
    d.dcOpen = false;
    call_pending_ = false;
    d.roster.clear();
    d.remoteShm.clear();
    d.localShm.clear();
    d.remoteShmReady = false;
    d.localShmReady = false;
  } else if (name == "signal_client.roster") {
    d.roster.clear();
    for (const auto& v : event.value("peers").toArray()) {
      const QJsonObject p = v.toObject();
      PeerInfo info;
      info.id = p.value("id").toInt();
      info.name = p.value("name").toString();
      info.state = p.value("state").toString();
      d.roster.append(info);
    }
  } else if (name == "signal_client.incoming_call") {
    d.inCall = true;
    d.callUnknown = false;
    d.peerId = event.value("from").toInt();
    call_pending_ = false;
  } else if (name == "signal_client.local_sdp") {
    d.inCall = true;
    d.callUnknown = false;
    d.lastLocalSdp.type = event.value("type").toString();
    d.lastLocalSdp.sdp = event.value("sdp").toString();
    d.lastLocalSdp.atMs = NowMs();
    call_pending_ = false;
  } else if (name == "signal_client.remote_sdp") {
    d.lastRemoteSdp.type = event.value("type").toString();
    d.lastRemoteSdp.sdp = event.value("sdp").toString();
    d.lastRemoteSdp.atMs = NowMs();
  } else if (name == "signal_client.local_candidate" ||
             name == "signal_client.remote_candidate") {
    CandidateInfo info;
    info.candidate = event.value("candidate").toString();
    info.mid = event.value("mid").toString();
    info.index = event.value("index").toInt();
    info.atMs = NowMs();
    auto& list = (name == "signal_client.local_candidate")
                     ? d.recentLocalCandidates
                     : d.recentRemoteCandidates;
    list.append(info);
    while (list.size() > 20) list.removeFirst();
  } else if (name == "signal_client.call_ended") {
    d.inCall = false;
    d.callUnknown = false;
    d.peerId = 0;
    call_pending_ = false;
    d.pcState.clear();
    d.dcOpen = false;
    d.remoteShm.clear();
    d.remoteShmReady = false;
  } else if (name == "ipc.disconnected") {
    // UI 侧合成事件：socket 断开（daemon 侧状态等重连后水合）。
    // daemon 可能仍在通话，保留最后已知状态并标记“未知”，由重连后的
    // peer_connection_status 纠正。
    d.socketConnected = false;
    d.jsonSupported = false;
    d.statusReceived = false;
    d.signedIn = false;
    d.dcOpen = false;
    if (d.inCall) d.callUnknown = true;
    // 远端状态全部作废，但保留本机 agent 开关。
    const bool agent_enabled = d.remote.agentEnabled;
    const bool agent_allowed = d.remote.agentAllowed;
    d.remote = RemoteInfo{};
    d.remote.agentEnabled = agent_enabled;
    d.remote.agentAllowed = agent_allowed;
  } else if (name == "data_channel_msg") {
    MessageEntry entry;
    entry.kind = "dc";
    entry.text = event.value("text").toString();
    entry.atMs = QDateTime::currentMSecsSinceEpoch();
    d.lastInbound = entry;
    d.recentMessages.append(entry);
    while (d.recentMessages.size() > 50) d.recentMessages.removeFirst();
  } else if (name == "signal_client.message") {
    MessageEntry entry;
    entry.kind = "signal";
    entry.from = event.value("from").toInt();
    entry.text = event.value("text").toString();
    entry.atMs = QDateTime::currentMSecsSinceEpoch();
    d.lastInbound = entry;
    d.recentMessages.append(entry);
    while (d.recentMessages.size() > 50) d.recentMessages.removeFirst();
  } else if (name == "signal_client.error") {
    d.lastError = ErrorText(event);
    const QString code = event.value("code").toString();
    if (call_pending_ && (code == "peer_busy" || code == "peer_offline")) {
      d.inCall = false;
      d.callUnknown = false;
      d.peerId = 0;
      call_pending_ = false;
    }
  } else if (name == "peer_connection.state") {
    d.pcState = event.value("state").toString();
    if (d.pcState == "connected") call_pending_ = false;
    // kFailed 由引擎 Leave 后走 call_ended；kClosed 会出现在 switch_ice/
    // reconnect 重建 PC 时，都不在这里清 inCall。
  } else if (name == "data_channel.state") {
    d.dcOpen = event.value("state").toString() == "open";
  } else if (name == "peer_connection_status") {
    d.statusReceived = true;
    d.connectionParamsAtMs = NowMs();
    d.callUnknown = false;
    d.signedIn = event.value("signed_in").toBool();
    d.myId = event.value("my_id").toInt();
    d.name = event.value("name").toString();
    d.dcOpen = event.value("data_channel_open").toBool();
    const int peer = event.value("peer_id").toInt();
    d.peerId = peer > 0 ? peer : 0;
    const bool connected = event.value("connected").toBool();
    d.inCall = connected || d.peerId > 0;
    if (connected) d.pcState = "connected";
  } else if (name == "ice_config") {
    d.connectionParamsAtMs = NowMs();
    d.iceMode = event.value("mode").toString();
    d.iceStun = event.value("stun").toString();
    d.iceTurn = event.value("turn").toString();
    d.iceTurnUser = event.value("turn_user").toString();
  } else if (name == "ice_switched" || name == "reconnected") {
    if (event.value("result").toString() != "success") {
      d.lastError = name + ": " + event.value("result").toString();
    }
  } else if (name == "video.state") {
    d.videoEnabled = event.value("enabled").toBool();
  } else if (name == "video_switched") {
    d.videoEnabled = event.value("enabled").toBool();
    if (event.value("result").toString() != "success") {
      d.lastError = "video_switched: " + event.value("result").toString();
    }
  } else if (name == "video_params") {
    d.videoParamsAtMs = NowMs();
    d.videoEnabled = event.value("enabled").toBool();
    d.videoDeviceId = event.value("device_id").toString();
    d.videoDeviceName = event.value("device_name").toString();
    d.videoDeviceSynthetic = event.value("device_synthetic").toBool();
    d.captureWidth = event.value("capture_width").toInt();
    d.captureHeight = event.value("capture_height").toInt();
    d.captureFps = event.value("capture_fps").toInt();
    d.captureFormat = event.value("capture_format").toString();
    d.encodeWidth = event.value("width").toInt();
    d.encodeHeight = event.value("height").toInt();
    d.encodeFps = event.value("fps").toInt();
    d.bitrateKbps = event.value("bitrate_kbps").toInt();
    d.degradation = event.value("degradation").toString();
  } else if (name == "video_profile") {
    d.videoParamsAtMs = NowMs();
    if (event.value("result").toString() == "success") {
      d.captureWidth = event.value("width").toInt();
      d.captureHeight = event.value("height").toInt();
      d.captureFps = event.value("fps").toInt();
    } else {
      d.lastError = "video_profile failed";
    }
  } else if (name == "video_devices") {
    d.videoParamsAtMs = NowMs();
    d.videoDeviceId = event.value("current").toString();
    ParseVideoDevices(event.value("devices"), &d.videoDevices);
  } else if (name == "video_device") {
    if (event.value("result").toString() == "success") {
      d.videoDeviceId = event.value("id").toString();
    } else {
      d.lastError = "video_device failed: " + event.value("id").toString();
    }
  } else if (name == "video_device_capabilities") {
    d.videoParamsAtMs = NowMs();
    d.capabilitiesDeviceId = event.value("id").toString();
    d.capabilitiesJson = event;
    d.videoProfiles.clear();
    d.capabilities.clear();
    for (const auto& format : event.value("formats").toArray()) {
      const QJsonObject format_object = format.toObject();
      const QString pixel_format =
          format_object.value("pixel_format").toString();
      for (const auto& size_value : format_object.value("sizes").toArray()) {
        const QJsonObject size = size_value.toObject();
        const int width = size.value("width").toInt();
        const int height = size.value("height").toInt();
        const bool selectable = size.value("selectable").toBool(false);
        for (const auto& fps : size.value("fps").toArray()) {
          VideoCapabilityEntry entry;
          entry.format = pixel_format;
          entry.width = width;
          entry.height = height;
          entry.fps = fps.toInt();
          entry.selectable = selectable;
          d.capabilities.append(entry);
          if (selectable) {
            d.videoProfiles.append({width, height, entry.fps});
          }
        }
      }
    }
  } else if (name == "video_devices_changed") {
    d.videoDeviceId = event.value("current").toString();
    ParseVideoDevices(event.value("devices"), &d.videoDevices);
  } else if (name == "video_device_lost") {
    d.videoEnabled = false;
  } else if (name == "video_render") {
    d.videoParamsAtMs = NowMs();
    const QString channel = event.value("channel").toString();
    RenderInfo info;
    // 防御：停止事件之后若又收到 ready=false 的补发，不要重新挂旧段。
    info.present = event.value("ready").toBool(true);
    info.name = event.value("name").toString();
    info.format = event.value("format").toString();
    info.width = event.value("width").toInt();
    info.height = event.value("height").toInt();
    info.slotSize = event.value("slot_size").toInt();
    info.slotCount = event.value("slots").toInt();
    info.ready = event.value("ready").toBool(true);
    info.mode = event.value("mode").toString(QStringLiteral("shm"));
    info.dmaSocket = event.value("dma_socket").toString();
    if (channel == "local") {
      d.localRender = info;
      d.localShm = info.name;
      d.localShmReady = info.ready;
    } else {
      d.remoteRender = info;
      d.remoteShm = info.name;
      d.remoteShmReady = info.ready;
    }
  } else if (name == "video_render_stopped") {
    if (event.value("channel").toString() == "local") {
      d.localShm.clear();
      d.localShmReady = false;
      d.localRender = RenderInfo{};
    } else {
      d.remoteShm.clear();
      d.remoteShmReady = false;
      d.remoteRender = RenderInfo{};
    }
  } else if (name == "keyframe_requested") {
    d.keyframeResult = event.value("result").toString();
  } else if (name == "video_stats") {
    // 周期统计只进遥测字段，绝不回写可编辑参数（target_bitrate 单位是 bps）。
    VideoStatsData& stats = d.videoStats;
    stats.width = event.value("width").toInt();
    stats.height = event.value("height").toInt();
    stats.fps = event.value("fps").toInt();
    stats.targetBitrateBps = event.value("target_bitrate").toInt();
    stats.bytesSent = event.value("bytes_sent").toInt();
    stats.packetsSent = event.value("packets_sent").toInt();
    stats.packetsLost = event.value("packets_lost").toInt();
    stats.jitterMs = event.value("jitter_ms").toInt();
    stats.rttMs = event.value("rtt_ms").toInt();
    stats.availableOutgoingBps =
        event.value("available_outgoing_bitrate").toInt();
    stats.qualityLimitation = event.value("quality_limitation").toString();
    stats.framesEncoded = event.value("frames_encoded").toInt();
    stats.keyFramesEncoded = event.value("key_frames_encoded").toInt();
    stats.pliCount = event.value("pli_count").toInt();
    stats.nackCount = event.value("nack_count").toInt();
    d.actualBitrateBps = stats.targetBitrateBps;
    d.actualFps = stats.fps;
    ++d.videoStatsSeq;
  } else if (name == "audio.state") {
    d.audioEnabled = event.value("enabled").toBool();
  } else if (name == "audio_switched") {
    d.audioEnabled = event.value("enabled").toBool();
    if (event.value("result").toString() != "success") {
      d.lastError = "audio_switched failed";
    }
  } else if (name == "audio_status") {
    d.audioParamsAtMs = NowMs();
    d.audioEnabled = event.value("enabled").toBool();
    d.audioInId = event.value("device_id").toString();
    d.audioInName = event.value("device_name").toString();
    d.audioOutId = event.value("output_device_id").toString();
    d.audioOutName = event.value("output_device_name").toString();
    d.hasDeviceModule = event.value("has_device_module").toBool(true);
    d.speakerEnabled = event.value("speaker_enabled").toBool(true);
    d.speakerMuted = event.value("speaker_muted").toBool(false);
    d.aec = event.value("aec").toBool(true);
    d.ns = event.value("ns").toBool(true);
    d.agc = event.value("agc").toBool(true);
  } else if (name == "audio_devices") {
    d.audioParamsAtMs = NowMs();
    d.audioInId = event.value("current").toString();
    ParseAudioDevices(event.value("devices"), &d.audioInDevices, false);
  } else if (name == "audio_device") {
    if (event.value("result").toString() == "success") {
      d.audioInId = event.value("id").toString();
    } else {
      d.lastError = "audio_device failed: " + event.value("id").toString();
    }
  } else if (name == "audio_output_devices") {
    d.audioParamsAtMs = NowMs();
    d.audioOutId = event.value("current").toString();
    ParseAudioDevices(event.value("devices"), &d.audioOutDevices, true);
  } else if (name == "audio_output_device") {
    if (event.value("result").toString() == "success") {
      d.audioOutId = event.value("id").toString();
    } else {
      d.lastError = "audio_output_device failed";
    }
  } else if (name == "audio_devices_changed") {
    d.audioInId = event.value("current").toString();
    ParseAudioDevices(event.value("devices"), &d.audioInDevices, false);
  } else if (name == "audio_output_devices_changed") {
    d.audioOutId = event.value("current").toString();
    ParseAudioDevices(event.value("devices"), &d.audioOutDevices, true);
  } else if (name == "audio_output_device_lost") {
    d.audioOutId = "default";
  } else if (name == "speaker_state") {
    if (event.value("result").toString() == "success") {
      d.speakerEnabled = event.value("enabled").toBool();
      d.speakerMuted = event.value("muted").toBool();
    } else {
      d.lastError = "speaker_state failed";
    }
  } else if (name == "audio_processing") {
    d.aec = event.value("aec").toBool();
    d.ns = event.value("ns").toBool();
    d.agc = event.value("agc").toBool();
  } else if (name == "stats") {
    d.connStats = event;
    ParseStatsSnapshot(event, &d);
  } else if (name == "audio_stats") {
    AudioStatsData& stats = d.audioStats;
    stats.enabled = event.value("enabled").toBool();
    stats.inCall = event.value("in_call").toBool();
    const QJsonObject recv = event.value("recv").toObject();
    stats.recvCodec = recv.value("codec").toString();
    stats.recvPackets = recv.value("packets_received").toInt();
    stats.recvBytes = recv.value("bytes_received").toInt();
    stats.recvLost = recv.value("packets_lost").toInt();
    stats.recvJitterMs = recv.value("jitter_ms").toInt();
    stats.recvLevel = recv.value("audio_level").toDouble();
    const QJsonObject send = event.value("send").toObject();
    stats.sendCodec = send.value("codec").toString();
    stats.sendPackets = send.value("packets_sent").toInt();
    stats.sendBytes = send.value("bytes_sent").toInt();
    stats.sendTargetBitrate = send.value("target_bitrate").toInt();
    const QJsonObject remote = event.value("remote").toObject();
    stats.remoteRttMs = remote.value("rtt_ms").toInt();
    stats.remoteFractionLost = remote.value("fraction_lost").toDouble();
    const QJsonObject apm = event.value("apm").toObject();
    stats.residualEchoLikelihood =
        apm.value("residual_echo_likelihood").toDouble();
    stats.echoReturnLossDb = apm.value("echo_return_loss").toDouble();
    stats.apmDelayMedianMs = apm.value("delay_median_ms").toDouble();
    const QJsonObject playout = event.value("playout").toObject();
    stats.playoutUnderruns = playout.value("underruns").toInt();
    stats.playoutDelayMs = playout.value("delay_ms").toInt();
    stats.playoutPlaying = playout.value("playing").toBool();
    stats.playoutDevice = playout.value("output_device").toString();
    ++d.audioStatsSeq;
  } else if (name == "audio_config") {
    d.audioParamsAtMs = NowMs();
    d.audioConfigJson = event;
    const QJsonObject dev = event.value("device").toObject();
    d.speakerVolume = dev.value("speaker_volume").toInt();
    d.speakerVolumeAvailable =
        dev.value("speaker_volume_available").toBool(true);
    d.speakerMuteAvailable =
        dev.value("speaker_mute_available").toBool(true);
    d.micMuted = dev.value("mic_muted").toBool();
    d.speakerEnabled = dev.value("speaker_enabled").toBool(d.speakerEnabled);
    d.speakerMuted = dev.value("speaker_muted").toBool(d.speakerMuted);
    d.audioInName = dev.value("device_name").toString(d.audioInName);
    d.hasDeviceModule =
        dev.value("has_device_module").toBool(d.hasDeviceModule);
    d.recordingSampleRate = dev.value("recording_sample_rate").toInt();
    d.playoutSampleRate = dev.value("playout_sample_rate").toInt();
    d.stereoRecording = dev.value("stereo_recording").toBool(false);
    d.stereoPlayout = dev.value("stereo_playout").toBool(false);
    const QJsonObject proc = event.value("processing").toObject();
    d.aec = proc.value("echo_canceller").toObject().value("enabled").toBool(
        d.aec);
    d.ns = proc.value("noise_suppression").toObject().value("enabled").toBool(
        d.ns);
    d.agc = proc.value("gain_controller1").toObject().value("enabled").toBool(
        d.agc);
  } else if (name == "robot_state") {
    d.robot.enabled = event.value("enabled").toBool();
    d.robot.speedPercent = event.value("speedPercent").toInt(30);
    d.robot.keys.clear();
    for (const auto& key : event.value("keys").toArray()) {
      d.robot.keys.append(key.toString());
    }
    d.robot.lastSeq = event.value("lastSeq").toInt();
    d.robot.sent = event.value("sent").toInt();
    d.robot.ack = event.value("ack").toInt();
    d.robot.acked = event.value("acked").toBool();
    d.robot.serialOpen = event.value("serialOpen").toBool();
    d.robot.serialPath = event.value("serialPath").toString();
    d.robot.serialError = event.value("serialError").toString();
    d.robot.lastError = event.value("lastError").toString();
  } else if (name == "robot_ack") {
    d.robot.ack = event.value("ack").toInt();
    d.robot.acked = true;
    d.robot.serialOpen = event.value("serial").toBool();
    if (!event.value("ok").toBool(true)) {
      d.robot.lastError = QStringLiteral("机器人指令执行失败");
    } else if (d.robot.serialOpen) {
      d.robot.serialError.clear();
    }
  } else if (name == "robot_serial") {
    d.robot.serialOpen = event.value("open").toBool();
    d.robot.serialPath = event.value("path").toString();
    d.robot.serialError = event.value("error").toString();
  } else if (name == "remote_supported") {
    d.remote.supportedKnown = true;
    d.remote.supported = event.value("supported").toBool(false);
    d.remote.permitted = event.value("allowed").toBool(true);
    d.remote.reason = event.value("reason").toString();
    if (!d.remote.supported) {
      d.remote.present = false;
      d.remote.videoDevices.clear();
      d.remote.audioIn.clear();
      d.remote.audioOut.clear();
      d.remote.profiles.clear();
      d.remote.status = RemoteStatusInfo{};
    }
  } else if (name == "remote_devices") {
    d.remote.present = true;
    ParseRemoteVideoDevices(event.value("video_devices"),
                            &d.remote.videoDevices);
    ParseRemoteAudioDevices(event.value("audio_in"), &d.remote.audioIn);
    ParseRemoteAudioDevices(event.value("audio_out"), &d.remote.audioOut);
    if (event.value("status").isObject()) {
      ParseRemoteStatus(event.value("status").toObject(), &d.remote.status);
    }
    RecomputeRemoteProfiles(&d.remote);
  } else if (name == "remote_caps") {
    const QString id = event.value("id").toString();
    if (!id.isEmpty()) {
      d.remote.capsById[id] = ParseRemoteCaps(event.value("formats"));
    }
    RecomputeRemoteProfiles(&d.remote);
  } else if (name == "remote_status") {
    ParseRemoteStatus(event, &d.remote.status);
    RecomputeRemoteProfiles(&d.remote);
  } else if (name == "remote_devices_changed") {
    // controller 会自动重新 list；这里只标记数据可能过期。
  } else if (name == "remote_policy") {
    d.remote.agentAllowed = event.value("allowed").toBool(true);
  } else if (name == "remote_control.result") {
    d.remote.lastOk = event.value("ok").toBool(true);
    d.remote.lastCmd = event.value("cmd").toString();
    d.remote.lastCode = event.value("code").toString();
    d.remote.lastMsg = event.value("msg").toString();
    RecordAction(&d, d.remote.lastCmd, d.remote.lastOk, d.remote.lastCode,
                 QStringLiteral("remote"));
    if (!d.remote.lastOk) {
      d.lastError = d.remote.lastCode.isEmpty()
                        ? d.remote.lastMsg
                        : (d.remote.lastMsg.isEmpty()
                               ? d.remote.lastCode
                               : d.remote.lastCode + ": " + d.remote.lastMsg);
    }
  } else if (name == "ipc.error" || name == "engine.error") {
    d.lastError = ErrorText(event);
    const QString errorCommand = event.value("cmd").toString().isEmpty()
                                     ? name
                                     : event.value("cmd").toString();
    RecordAction(&d, errorCommand, false, event.value("code").toString(),
                 event.value("channel").toString());
    if (name == "engine.error") {
      d.inCall = false;
      d.callUnknown = false;
      d.peerId = 0;
      d.dcOpen = false;
      call_pending_ = false;
    }
  } else if (name == "command.result") {
    RecordAction(&d, event.value("cmd").toString(),
                 event.value("ok").toBool(true),
                 event.value("code").toString(),
                 event.value("channel").toString());
    // 水合时查询未创建的渲染段是预期失败，不打扰用户。
    const bool expected_render_miss =
        event.value("cmd").toString() == "get_video_render" &&
        event.value("code").toString() == "not_in_call";
    if (!event.value("ok").toBool(true) && !expected_render_miss) {
      d.lastError = ErrorText(event);
      // 只回滚“本次刚发出、尚未建立”的主叫；已在通话中的重复 call
      // （already_in_call 等）不能清掉正在进行的通话。
      if (event.value("cmd").toString() == "call" && call_pending_) {
        d.inCall = false;
        d.callUnknown = false;
        d.peerId = 0;
        call_pending_ = false;
      }
    }
  } else {
    known = false;
  }

  if (known) emit changed();
}

QJsonObject AppState::snapshot() const {
  QJsonObject root;
  root["schema"] = 1;

  QJsonObject connection;
  connection["socket"] = data_.socketConnected;
  connection["json"] = data_.jsonSupported;
  connection["statusReceived"] = data_.statusReceived;
  connection["signedIn"] = data_.signedIn;
  connection["myId"] = data_.myId;
  connection["name"] = data_.name;
  connection["link"] = data_.backendLink;
  connection["reconnectAttempt"] = data_.reconnectAttempt;
  connection["reconnectInMs"] = data_.reconnectInMs;
  connection["paramsAtMs"] = static_cast<double>(data_.connectionParamsAtMs);
  QJsonArray commands;
  for (const auto& command : data_.availableCommands) {
    commands.append(command);
  }
  connection["commands"] = commands;
  auto sdp_json = [](const SdpInfo& info) {
    QJsonObject object;
    object["type"] = info.type;
    object["sdp"] = info.sdp;
    object["atMs"] = static_cast<double>(info.atMs);
    return object;
  };
  connection["localSdp"] = sdp_json(data_.lastLocalSdp);
  connection["remoteSdp"] = sdp_json(data_.lastRemoteSdp);
  auto candidates_json = [](const QVector<CandidateInfo>& list) {
    QJsonArray array;
    for (const auto& candidate : list) {
      QJsonObject item;
      item["candidate"] = candidate.candidate;
      item["mid"] = candidate.mid;
      item["index"] = candidate.index;
      item["atMs"] = static_cast<double>(candidate.atMs);
      array.append(item);
    }
    return array;
  };
  connection["localCandidates"] = candidates_json(data_.recentLocalCandidates);
  connection["remoteCandidates"] =
      candidates_json(data_.recentRemoteCandidates);
  root["connection"] = connection;

  QJsonObject call;
  call["inCall"] = data_.inCall;
  call["peerId"] = data_.peerId;
  call["pcState"] = data_.pcState;
  call["dcOpen"] = data_.dcOpen;
  call["unknown"] = data_.callUnknown;
  root["call"] = call;

  QJsonObject ice;
  ice["mode"] = data_.iceMode;
  root["ice"] = ice;

  QJsonObject capture;
  capture["width"] = data_.captureWidth;
  capture["height"] = data_.captureHeight;
  capture["fps"] = data_.captureFps;

  QJsonObject encode;
  encode["width"] = data_.encodeWidth;
  encode["height"] = data_.encodeHeight;
  encode["fps"] = data_.encodeFps;
  encode["bitrateKbps"] = data_.bitrateKbps;
  encode["degradation"] = data_.degradation;

  QJsonObject video;
  video["enabled"] = data_.videoEnabled;
  video["capture"] = capture;
  video["encode"] = encode;
  video["paramsAtMs"] = static_cast<double>(data_.videoParamsAtMs);
  video["deviceId"] = data_.videoDeviceId;
  video["deviceName"] = data_.videoDeviceName;
  video["deviceSynthetic"] = data_.videoDeviceSynthetic;
  video["captureFormat"] = data_.captureFormat;
  video["capabilitiesDeviceId"] = data_.capabilitiesDeviceId;
  QJsonArray profiles;
  for (const auto& profile : data_.videoProfiles) {
    QJsonObject item;
    item["width"] = profile.width;
    item["height"] = profile.height;
    item["fps"] = profile.fps;
    profiles.append(item);
  }
  video["profiles"] = profiles;
  QJsonArray capabilities;
  for (const auto& entry : data_.capabilities) {
    QJsonObject item;
    item["format"] = entry.format;
    item["width"] = entry.width;
    item["height"] = entry.height;
    item["fps"] = entry.fps;
    item["selectable"] = entry.selectable;
    capabilities.append(item);
  }
  video["capabilities"] = capabilities;
  video["remoteShm"] = data_.remoteShm;
  video["localShm"] = data_.localShm;
  video["remoteReady"] = data_.remoteShmReady;
  video["localReady"] = data_.localShmReady;
  video["actualBitrateBps"] = data_.actualBitrateBps;
  video["actualFps"] = data_.actualFps;

  QJsonObject video_in;
  video_in["present"] = data_.videoInbound.present;
  video_in["codec"] = data_.videoInbound.codec;
  video_in["width"] = data_.videoInbound.width;
  video_in["height"] = data_.videoInbound.height;
  video_in["fps"] = data_.videoInbound.fps;
  video_in["framesDecoded"] = data_.videoInbound.framesDecoded;
  video_in["framesDropped"] = data_.videoInbound.framesDropped;
  video_in["packetsReceived"] = data_.videoInbound.packetsReceived;
  video_in["bytesReceived"] = static_cast<double>(data_.videoInbound.bytesReceived);
  video_in["packetsLost"] = data_.videoInbound.packetsLost;
  video_in["jitterMs"] = data_.videoInbound.jitterMs;

  QJsonObject video_out;
  video_out["present"] = data_.videoOutbound.present;
  video_out["codec"] = data_.videoOutbound.codec;
  video_out["packetsSent"] = data_.videoOutbound.packetsSent;
  video_out["bytesSent"] = static_cast<double>(data_.videoOutbound.bytesSent);
  video_out["targetBitrateBps"] = data_.videoOutbound.targetBitrateBps;
  video_out["framesEncoded"] = data_.videoOutbound.framesEncoded;
  video_out["fps"] = data_.videoOutbound.fps;
  video_out["qualityLimitation"] = data_.videoOutbound.qualityLimitation;

  QJsonObject video_remote;
  video_remote["present"] = data_.videoRemote.present;
  video_remote["rttMs"] = data_.videoRemote.rttMs;
  video_remote["fractionLost"] = data_.videoRemote.fractionLost;
  video_remote["jitterMs"] = data_.videoRemote.jitterMs;

  QJsonObject video_snapshot;
  video_snapshot["atMs"] = static_cast<double>(data_.statsSnapshotAtMs);
  video_snapshot["inbound"] = video_in;
  video_snapshot["outbound"] = video_out;
  video_snapshot["remote"] = video_remote;
  video["snapshot"] = video_snapshot;

  auto render_json = [](const RenderInfo& info) {
    QJsonObject object;
    object["present"] = info.present;
    object["name"] = info.name;
    object["format"] = info.format;
    object["width"] = info.width;
    object["height"] = info.height;
    object["slotSize"] = info.slotSize;
    object["slots"] = info.slotCount;
    object["ready"] = info.ready;
    return object;
  };
  QJsonObject render;
  render["remote"] = render_json(data_.remoteRender);
  render["local"] = render_json(data_.localRender);
  video["render"] = render;
  video["keyframe"] = data_.keyframeResult;
  root["video"] = video;

  QJsonObject speaker;
  speaker["enabled"] = data_.speakerEnabled;
  speaker["muted"] = data_.speakerMuted;
  speaker["volume"] = data_.speakerVolume;
  speaker["volumeAvailable"] = data_.speakerVolumeAvailable;
  speaker["muteAvailable"] = data_.speakerMuteAvailable;

  QJsonObject audio;
  audio["enabled"] = data_.audioEnabled;
  audio["paramsAtMs"] = static_cast<double>(data_.audioParamsAtMs);
  audio["speaker"] = speaker;
  audio["aec"] = data_.aec;
  audio["ns"] = data_.ns;
  audio["agc"] = data_.agc;
  audio["inId"] = data_.audioInId;
  audio["inName"] = data_.audioInName;
  audio["outId"] = data_.audioOutId;
  audio["outName"] = data_.audioOutName;
  audio["hasDeviceModule"] = data_.hasDeviceModule;
  audio["micMuted"] = data_.micMuted;
  audio["recordingSampleRate"] = data_.recordingSampleRate;
  audio["playoutSampleRate"] = data_.playoutSampleRate;
  audio["stereoRecording"] = data_.stereoRecording;
  audio["stereoPlayout"] = data_.stereoPlayout;

  QJsonObject audio_in;
  audio_in["present"] = data_.audioInbound.present;
  audio_in["codec"] = data_.audioInbound.codec;
  audio_in["packetsReceived"] = data_.audioInbound.packetsReceived;
  audio_in["bytesReceived"] = static_cast<double>(data_.audioInbound.bytesReceived);
  audio_in["packetsLost"] = data_.audioInbound.packetsLost;
  audio_in["jitterMs"] = data_.audioInbound.jitterMs;
  audio_in["audioLevel"] = data_.audioInbound.audioLevel;

  QJsonObject audio_out;
  audio_out["present"] = data_.audioOutbound.present;
  audio_out["codec"] = data_.audioOutbound.codec;
  audio_out["packetsSent"] = data_.audioOutbound.packetsSent;
  audio_out["bytesSent"] = static_cast<double>(data_.audioOutbound.bytesSent);
  audio_out["targetBitrateBps"] = data_.audioOutbound.targetBitrateBps;

  QJsonObject audio_remote;
  audio_remote["present"] = data_.audioRemote.present;
  audio_remote["rttMs"] = data_.audioRemote.rttMs;
  audio_remote["fractionLost"] = data_.audioRemote.fractionLost;
  audio_remote["jitterMs"] = data_.audioRemote.jitterMs;

  QJsonObject audio_snapshot;
  audio_snapshot["atMs"] = static_cast<double>(data_.statsSnapshotAtMs);
  audio_snapshot["inbound"] = audio_in;
  audio_snapshot["outbound"] = audio_out;
  audio_snapshot["remote"] = audio_remote;
  audio["snapshot"] = audio_snapshot;
  root["audio"] = audio;

  QJsonArray roster;
  for (const auto& peer : data_.roster) {
    QJsonObject item;
    item["id"] = peer.id;
    item["name"] = peer.name;
    item["state"] = peer.state;
    roster.append(item);
  }
  root["roster"] = roster;

  QJsonArray video_devices;
  for (const auto& device : data_.videoDevices) {
    QJsonObject item;
    item["id"] = device.id;
    item["name"] = device.name;
    item["synthetic"] = device.synthetic;
    item["defaultWidth"] = device.defaultWidth;
    item["defaultHeight"] = device.defaultHeight;
    item["defaultFps"] = device.defaultFps;
    video_devices.append(item);
  }
  QJsonArray audio_in_devices;
  for (const auto& device : data_.audioInDevices) {
    QJsonObject item;
    item["id"] = device.id;
    item["name"] = device.name;
    item["available"] = device.availability;
    item["hardwareSampleRate"] = device.hardwareSampleRate;
    item["hardwareChannels"] = device.hardwareChannels;
    audio_in_devices.append(item);
  }
  QJsonArray audio_out_devices;
  for (const auto& device : data_.audioOutDevices) {
    QJsonObject item;
    item["id"] = device.id;
    item["name"] = device.name;
    item["available"] = device.availability;
    item["hardwareSampleRate"] = device.hardwareSampleRate;
    item["hardwareChannels"] = device.hardwareChannels;
    item["default"] = device.isDefault;
    audio_out_devices.append(item);
  }
  QJsonObject devices;
  devices["video"] = video_devices;
  devices["audioIn"] = audio_in_devices;
  devices["audioOut"] = audio_out_devices;
  root["devices"] = devices;

  QJsonArray recent;
  for (const auto& message : data_.recentMessages) {
    QJsonObject item;
    item["kind"] = message.kind;
    item["from"] = message.from;
    item["text"] = message.text;
    item["atMs"] = static_cast<double>(message.atMs);
    recent.append(item);
  }
  QJsonObject messages;
  messages["recent"] = recent;
  if (!data_.lastInbound.kind.isEmpty()) {
    QJsonObject last;
    last["kind"] = data_.lastInbound.kind;
    last["from"] = data_.lastInbound.from;
    last["text"] = data_.lastInbound.text;
    last["atMs"] = static_cast<double>(data_.lastInbound.atMs);
    messages["lastInbound"] = last;
  }
  root["messages"] = messages;

  QJsonObject remote;
  remote["supportedKnown"] = data_.remote.supportedKnown;
  remote["supported"] = data_.remote.supported;
  remote["permitted"] = data_.remote.permitted;
  remote["present"] = data_.remote.present;
  remote["reason"] = data_.remote.reason;
  QJsonObject remote_status;
  remote_status["videoEnabled"] = data_.remote.status.videoEnabled;
  remote_status["videoDeviceId"] = data_.remote.status.videoDeviceId;
  remote_status["videoDeviceName"] = data_.remote.status.videoDeviceName;
  remote_status["width"] = data_.remote.status.width;
  remote_status["height"] = data_.remote.status.height;
  remote_status["fps"] = data_.remote.status.fps;
  remote_status["audioEnabled"] = data_.remote.status.audioEnabled;
  remote_status["audioInId"] = data_.remote.status.audioInId;
  remote_status["audioInName"] = data_.remote.status.audioInName;
  remote_status["audioOutId"] = data_.remote.status.audioOutId;
  remote_status["audioOutName"] = data_.remote.status.audioOutName;
  remote_status["bitrateKbps"] = data_.remote.status.bitrateKbps;
  remote_status["encodeFps"] = data_.remote.status.encodeFps;
  remote_status["degradation"] = data_.remote.status.degradation;
  remote_status["speakerVolume"] = data_.remote.status.speakerVolume;
  remote_status["speakerMuted"] = data_.remote.status.speakerMuted;
  remote_status["micMuted"] = data_.remote.status.micMuted;
  remote_status["speakerEnabled"] = data_.remote.status.speakerEnabled;
  remote_status["aec"] = data_.remote.status.aec;
  remote_status["ns"] = data_.remote.status.ns;
  remote_status["agc"] = data_.remote.status.agc;
  remote["status"] = remote_status;
  QJsonArray remote_video_devices;
  for (const auto& device : data_.remote.videoDevices) {
    QJsonObject item;
    item["id"] = device.id;
    item["name"] = device.name;
    item["synthetic"] = device.synthetic;
    item["width"] = device.width;
    item["height"] = device.height;
    item["fps"] = device.fps;
    remote_video_devices.append(item);
  }
  remote["videoDevices"] = remote_video_devices;
  QJsonArray remote_profiles;
  for (const auto& profile : data_.remote.profiles) {
    QJsonObject item;
    item["width"] = profile.width;
    item["height"] = profile.height;
    item["fps"] = profile.fps;
    remote_profiles.append(item);
  }
  remote["profiles"] = remote_profiles;
  remote["profilesDeviceId"] = data_.remote.profilesDeviceId;
  auto remote_audio_json = [](const QVector<RemoteAudioDevice>& list) {
    QJsonArray array;
    for (const auto& device : list) {
      QJsonObject item;
      item["id"] = device.id;
      item["name"] = device.name;
      item["available"] = device.availability;
      item["hardwareSampleRate"] = device.hardwareSampleRate;
      item["hardwareChannels"] = device.hardwareChannels;
      item["default"] = device.isDefault;
      array.append(item);
    }
    return array;
  };
  remote["audioIn"] = remote_audio_json(data_.remote.audioIn);
  remote["audioOut"] = remote_audio_json(data_.remote.audioOut);
  QJsonObject remote_result;
  remote_result["cmd"] = data_.remote.lastCmd;
  remote_result["ok"] = data_.remote.lastOk;
  if (!data_.remote.lastCode.isEmpty()) {
    remote_result["code"] = data_.remote.lastCode;
  }
  if (!data_.remote.lastMsg.isEmpty()) {
    remote_result["msg"] = data_.remote.lastMsg;
  }
  remote["lastResult"] = remote_result;
  QJsonObject remote_agent;
  remote_agent["enabled"] = data_.remote.agentEnabled;
  remote_agent["allowed"] = data_.remote.agentAllowed;
  remote["agent"] = remote_agent;
  root["remote"] = remote;

  QJsonObject robot;
  robot["enabled"] = data_.robot.enabled;
  robot["speedPercent"] = data_.robot.speedPercent;
  QJsonArray robot_keys;
  for (const QString& key : data_.robot.keys) robot_keys.append(key);
  robot["keys"] = robot_keys;
  robot["lastSeq"] = data_.robot.lastSeq;
  robot["sent"] = data_.robot.sent;
  robot["ack"] = data_.robot.ack;
  robot["acked"] = data_.robot.acked;
  robot["serialOpen"] = data_.robot.serialOpen;
  robot["serialPath"] = data_.robot.serialPath;
  robot["serialError"] = data_.robot.serialError;
  robot["lastError"] = data_.robot.lastError;
  root["robot"] = robot;

  root["lastError"] = data_.lastError;

  auto action_json = [](const ActionInfo& action) {
    QJsonObject o;
    o["command"] = action.command;
    o["ok"] = action.ok;
    if (!action.code.isEmpty()) o["code"] = action.code;
    if (!action.channel.isEmpty()) o["channel"] = action.channel;
    o["atMs"] = static_cast<double>(action.atMs);
    return o;
  };
  QJsonObject actions;
  actions["last"] = action_json(data_.lastAction);
  QJsonArray history;
  for (const ActionInfo& action : data_.recentActions) {
    history.append(action_json(action));
  }
  actions["history"] = history;
  root["actions"] = actions;
  return root;
}
