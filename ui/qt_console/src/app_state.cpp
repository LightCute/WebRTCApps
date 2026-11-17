#include "app_state.h"

#include <QJsonArray>
#include <QJsonValue>

namespace {

QString ErrorText(const QJsonObject& event) {
  const QString code = event.value("code").toString();
  const QString msg = event.value("msg").toString();
  if (code.isEmpty()) return msg;
  if (msg.isEmpty()) return code;
  return code + ": " + msg;
}

bool AvailableValue(const QJsonValue& v) {
  if (v.isBool()) return v.toBool();
  if (v.isString()) return v.toString() != "no";
  return true;
}

}  // namespace

AppState::AppState(QObject* parent) : QObject(parent) {}

void AppState::apply(const QJsonObject& event) {
  const QString name = event.value("event").toString();
  bool known = true;
  AppStateData& d = data_;

  if (name == "ipc.connected") {
    d.socketConnected = true;
    d.jsonSupported = event.value("json").toBool(false);
    // 新连接：等 peer_connection_status 回来再允许注册，避免把已登录的
    // daemon 重注册（会挂断正在进行的通话）。
    d.statusReceived = false;
  } else if (name == "signal_client.signed_in") {
    d.signedIn = true;
    d.myId = event.value("id").toInt();
  } else if (name == "signal_client.disconnected") {
    d.signedIn = false;
    d.inCall = false;
    d.peerId = 0;
    d.pcState.clear();
    d.dcOpen = false;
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
    d.peerId = event.value("from").toInt();
  } else if (name == "signal_client.local_sdp") {
    d.inCall = true;
  } else if (name == "signal_client.call_ended") {
    d.inCall = false;
    d.peerId = 0;
    d.pcState.clear();
    d.dcOpen = false;
    d.remoteShm.clear();
    d.remoteShmReady = false;
  } else if (name == "ipc.disconnected") {
    // UI 侧合成事件：socket 断开（daemon 侧状态等重连后水合）。
    d.socketConnected = false;
    d.jsonSupported = false;
    d.statusReceived = false;
    d.signedIn = false;
    d.inCall = false;
    d.peerId = 0;
    d.dcOpen = false;
  } else if (name == "signal_client.error") {
    d.lastError = ErrorText(event);
  } else if (name == "peer_connection.state") {
    d.pcState = event.value("state").toString();
    // kFailed 由引擎 Leave 后走 call_ended；kClosed 会出现在 switch_ice/
    // reconnect 重建 PC 时，都不在这里清 inCall。
  } else if (name == "data_channel.state") {
    d.dcOpen = event.value("state").toString() == "open";
  } else if (name == "peer_connection_status") {
    d.statusReceived = true;
    d.signedIn = event.value("signed_in").toBool();
    d.myId = event.value("my_id").toInt();
    d.name = event.value("name").toString();
    d.dcOpen = event.value("data_channel_open").toBool();
    d.peerId = event.value("peer_id").toInt();
    const bool connected = event.value("connected").toBool();
    d.inCall = connected || d.peerId > 0;
    if (connected) d.pcState = "connected";
  } else if (name == "ice_config") {
    d.iceMode = event.value("mode").toString();
    d.iceStun = event.value("stun").toString();
    d.iceTurn = event.value("turn").toString();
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
    d.videoEnabled = event.value("enabled").toBool();
    d.videoDeviceId = event.value("device_id").toString();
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
    if (event.value("result").toString() == "success") {
      d.captureWidth = event.value("width").toInt();
      d.captureHeight = event.value("height").toInt();
      d.captureFps = event.value("fps").toInt();
    } else {
      d.lastError = "video_profile failed";
    }
  } else if (name == "video_devices") {
    d.videoDeviceId = event.value("current").toString();
    d.videoDevices.clear();
    for (const auto& v : event.value("devices").toArray()) {
      const QJsonObject o = v.toObject();
      VideoDeviceInfo info;
      info.id = o.value("id").toString();
      info.name = o.value("name").toString();
      info.synthetic = o.value("synthetic").toBool();
      d.videoDevices.append(info);
    }
  } else if (name == "video_device") {
    if (event.value("result").toString() == "success") {
      d.videoDeviceId = event.value("id").toString();
    } else {
      d.lastError = "video_device failed: " + event.value("id").toString();
    }
  } else if (name == "video_devices_changed") {
    d.videoDeviceId = event.value("current").toString();
  } else if (name == "video_device_lost") {
    d.videoEnabled = false;
  } else if (name == "video_render") {
    const QString channel = event.value("channel").toString();
    const QString shm = event.value("name").toString();
    const bool ready = event.value("ready").toBool(true);
    if (channel == "local") {
      d.localShm = shm;
      d.localShmReady = ready;
    } else {
      d.remoteShm = shm;
      d.remoteShmReady = ready;
    }
  } else if (name == "video_render_stopped") {
    if (event.value("channel").toString() == "local") {
      d.localShmReady = false;
    } else {
      d.remoteShmReady = false;
    }
  } else if (name == "video_stats") {
    // 周期统计只进遥测字段，绝不回写可编辑参数（target_bitrate 单位是 bps）。
    d.actualBitrateBps = event.value("target_bitrate").toInt();
    d.actualFps = event.value("fps").toInt();
  } else if (name == "audio.state") {
    d.audioEnabled = event.value("enabled").toBool();
  } else if (name == "audio_switched") {
    d.audioEnabled = event.value("enabled").toBool();
    if (event.value("result").toString() != "success") {
      d.lastError = "audio_switched failed";
    }
  } else if (name == "audio_status") {
    d.audioEnabled = event.value("enabled").toBool();
    d.audioInId = event.value("device_id").toString();
    d.audioOutId = event.value("output_device_id").toString();
    d.speakerEnabled = event.value("speaker_enabled").toBool(true);
    d.speakerMuted = event.value("speaker_muted").toBool(false);
    d.aec = event.value("aec").toBool(true);
    d.ns = event.value("ns").toBool(true);
    d.agc = event.value("agc").toBool(true);
  } else if (name == "audio_devices") {
    d.audioInId = event.value("current").toString();
    d.audioInDevices.clear();
    for (const auto& v : event.value("devices").toArray()) {
      const QJsonObject o = v.toObject();
      AudioDeviceInfo info;
      info.id = o.value("id").toString();
      info.name = o.value("name").toString();
      info.available = AvailableValue(o.value("available"));
      d.audioInDevices.append(info);
    }
  } else if (name == "audio_device") {
    if (event.value("result").toString() == "success") {
      d.audioInId = event.value("id").toString();
    } else {
      d.lastError = "audio_device failed: " + event.value("id").toString();
    }
  } else if (name == "audio_output_devices") {
    d.audioOutId = event.value("current").toString();
    d.audioOutDevices.clear();
    for (const auto& v : event.value("devices").toArray()) {
      const QJsonObject o = v.toObject();
      AudioDeviceInfo info;
      info.id = o.value("id").toString();
      info.name = o.value("name").toString();
      info.available = AvailableValue(o.value("available"));
      d.audioOutDevices.append(info);
    }
  } else if (name == "audio_output_device") {
    if (event.value("result").toString() == "success") {
      d.audioOutId = event.value("id").toString();
    } else {
      d.lastError = "audio_output_device failed";
    }
  } else if (name == "audio_output_devices_changed") {
    d.audioOutId = event.value("current").toString();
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
  } else if (name == "audio_config") {
    const QJsonObject dev = event.value("device").toObject();
    d.speakerVolume = dev.value("speaker_volume").toInt();
    d.micMuted = dev.value("mic_muted").toBool();
    d.speakerEnabled = dev.value("speaker_enabled").toBool(d.speakerEnabled);
    d.speakerMuted = dev.value("speaker_muted").toBool(d.speakerMuted);
    const QJsonObject proc = event.value("processing").toObject();
    d.aec = proc.value("echo_canceller").toObject().value("enabled").toBool(
        d.aec);
    d.ns = proc.value("noise_suppression").toObject().value("enabled").toBool(
        d.ns);
    d.agc = proc.value("gain_controller1").toObject().value("enabled").toBool(
        d.agc);
  } else if (name == "ipc.error" || name == "engine.error") {
    d.lastError = ErrorText(event);
    if (name == "engine.error") {
      d.inCall = false;
      d.peerId = 0;
      d.dcOpen = false;
    }
  } else if (name == "command.result") {
    // 水合时查询未创建的渲染段是预期失败，不打扰用户。
    const bool expected_render_miss =
        event.value("cmd").toString() == "get_video_render" &&
        event.value("code").toString() == "not_in_call";
    if (!event.value("ok").toBool(true) && !expected_render_miss) {
      d.lastError = ErrorText(event);
    }
  } else {
    known = false;
  }

  if (known) emit changed();
}

QJsonObject AppState::snapshot() const {
  QJsonObject root;

  QJsonObject connection;
  connection["socket"] = data_.socketConnected;
  connection["json"] = data_.jsonSupported;
  connection["statusReceived"] = data_.statusReceived;
  connection["signedIn"] = data_.signedIn;
  connection["myId"] = data_.myId;
  connection["name"] = data_.name;
  root["connection"] = connection;

  QJsonObject call;
  call["inCall"] = data_.inCall;
  call["peerId"] = data_.peerId;
  call["pcState"] = data_.pcState;
  call["dcOpen"] = data_.dcOpen;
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
  video["deviceId"] = data_.videoDeviceId;
  video["remoteShm"] = data_.remoteShm;
  video["localShm"] = data_.localShm;
  video["remoteReady"] = data_.remoteShmReady;
  video["localReady"] = data_.localShmReady;
  video["actualBitrateBps"] = data_.actualBitrateBps;
  video["actualFps"] = data_.actualFps;
  root["video"] = video;

  QJsonObject speaker;
  speaker["enabled"] = data_.speakerEnabled;
  speaker["muted"] = data_.speakerMuted;
  speaker["volume"] = data_.speakerVolume;

  QJsonObject audio;
  audio["enabled"] = data_.audioEnabled;
  audio["speaker"] = speaker;
  audio["aec"] = data_.aec;
  audio["ns"] = data_.ns;
  audio["agc"] = data_.agc;
  audio["inId"] = data_.audioInId;
  audio["outId"] = data_.audioOutId;
  root["audio"] = audio;

  root["lastError"] = data_.lastError;
  return root;
}
