#include <QtTest>

#include <QJsonDocument>

#include "app_state.h"

namespace {

QJsonObject Ev(const char* json) {
  return QJsonDocument::fromJson(QByteArray(json)).object();
}

QJsonObject Sub(const AppState& state, const char* key) {
  return state.snapshot().value(QLatin1String(key)).toObject();
}

}  // namespace

class TestAppState : public QObject {
  Q_OBJECT
 private slots:
  void ipcConnectedEnablesJson();
  void signedInRecordsIdentity();
  void localSdpStartsCall();
  void incomingCallSetsPeer();
  void peerConnectionStatusHydrates();
  void closedAndFailedDoNotClearCall();
  void callEndedClearsCall();
  void disconnectedClearsCall();
  void engineErrorClearsCall();
  void videoProfileUpdatesCapture();
  void videoRenderTracksShmNames();
  void audioConfigUpdatesVolumeAndApm();
  void audioProcessingUpdatesFlags();
  void unknownEventDoesNotChangeSnapshot();
  void commandResultFailureRecordsError();
  void localDisconnectClearsSocket();
  void renderMissDoesNotSetError();
  void statusReceivedTracksHandshake();
  void videoStatsStayOutOfEditableParams();
  void videoCapabilitiesParsed();
  void videoAndAudioStatsParsed();
  void statsSnapshotParsed();
  void renderAndKeyframeParsed();
  void audioAvailabilityParsed();
  void snapshotIncludesRosterDevicesMessages();
  void messageEventsRecorded();
  void outgoingCallPeerSetAndClearedOnFailure();
  void establishedCallIgnoresDuplicateCallFailure();
  void deviceChangedEventsRefreshLists();
  void ipcDisconnectKeepsCallUnknown();
  void snapshotIncludesLinkState();
  void videoParamsRecordDeviceAndFormat();
  void audioStatusAndConfigRecordDetails();
  void paramsTimestampsSdpAndCandidates();
  void videoDevicesRecordDefaultProfile();
  void lastActionFromCommandResult();
  void lastActionFromError();
  void remoteSupportedAndPolicy();
  void remoteDevicesParsed();
  void remoteCapsBuildsProfiles();
  void remoteStatusUpdatesDevice();
  void remoteResultFailureRecordsError();
  void remoteUnsupportedClearsDevices();
  void robotEventsParsed();
};

void TestAppState::ipcConnectedEnablesJson() {
  AppState state;
  state.apply(Ev(R"({"event":"ipc.connected","json":true})"));
  QVERIFY(state.data().socketConnected);
  QVERIFY(state.data().jsonSupported);
}

void TestAppState::signedInRecordsIdentity() {
  AppState state;
  state.apply(Ev(R"({"event":"signal_client.signed_in","id":12})"));
  QVERIFY(state.data().signedIn);
  QCOMPARE(state.data().myId, 12);
}

void TestAppState::localSdpStartsCall() {
  AppState state;
  state.apply(Ev(R"({"event":"signal_client.local_sdp","type":"offer","sdp":""})"));
  QVERIFY(state.data().inCall);
}

void TestAppState::incomingCallSetsPeer() {
  AppState state;
  state.apply(Ev(R"({"event":"signal_client.incoming_call","from":5})"));
  QVERIFY(state.data().inCall);
  QCOMPARE(state.data().peerId, 5);
}

void TestAppState::peerConnectionStatusHydrates() {
  AppState state;
  state.apply(Ev(R"({"event":"peer_connection_status","signed_in":true,"my_id":7,
                     "name":"robot01","connected":true,
                     "data_channel_open":true,"peer_id":5})"));
  QVERIFY(state.data().signedIn);
  QCOMPARE(state.data().myId, 7);
  QCOMPARE(state.data().name, QStringLiteral("robot01"));
  QVERIFY(state.data().inCall);
  QVERIFY(state.data().dcOpen);
  QCOMPARE(state.data().peerId, 5);
}

void TestAppState::closedAndFailedDoNotClearCall() {
  AppState state;
  state.apply(Ev(R"({"event":"signal_client.local_sdp","type":"offer"})"));
  state.apply(Ev(R"({"event":"peer_connection.state","state":"closed"})"));
  QVERIFY(state.data().inCall);
  QCOMPARE(state.data().pcState, QStringLiteral("closed"));
  state.apply(Ev(R"({"event":"peer_connection.state","state":"failed"})"));
  QVERIFY(state.data().inCall);
}

void TestAppState::callEndedClearsCall() {
  AppState state;
  state.apply(Ev(R"({"event":"signal_client.incoming_call","from":5})"));
  state.apply(Ev(R"({"event":"signal_client.call_ended","from":5})"));
  QVERIFY(!state.data().inCall);
  QCOMPARE(state.data().peerId, 0);
}

void TestAppState::disconnectedClearsCall() {
  AppState state;
  state.apply(Ev(R"({"event":"signal_client.signed_in","id":3})"));
  state.apply(Ev(R"({"event":"signal_client.incoming_call","from":5})"));
  state.apply(Ev(R"({"event":"signal_client.disconnected"})"));
  QVERIFY(!state.data().signedIn);
  QVERIFY(!state.data().inCall);
  QVERIFY(state.data().roster.isEmpty());
}

void TestAppState::engineErrorClearsCall() {
  AppState state;
  state.apply(Ev(R"({"event":"signal_client.local_sdp","type":"offer"})"));
  state.apply(Ev(R"({"event":"engine.error","code":"sdp_create_failed","msg":"x"})"));
  QVERIFY(!state.data().inCall);
  QVERIFY(state.data().lastError.contains("sdp_create_failed"));
}

void TestAppState::videoProfileUpdatesCapture() {
  AppState state;
  state.apply(Ev(R"({"event":"video_profile","width":640,"height":480,
                     "fps":30,"result":"success"})"));
  QCOMPARE(state.data().captureWidth, 640);
  QCOMPARE(state.data().captureHeight, 480);
  QCOMPARE(state.data().captureFps, 30);
}

void TestAppState::videoRenderTracksShmNames() {
  AppState state;
  state.apply(Ev(R"({"event":"video_render","channel":"remote",
                     "name":"/wc_video_remote_x"})"));
  QCOMPARE(state.data().remoteShm, QStringLiteral("/wc_video_remote_x"));
  QVERIFY(state.data().remoteShmReady);
  state.apply(Ev(R"({"event":"video_render","channel":"local",
                     "name":"/wc_video_local_y"})"));
  QCOMPARE(state.data().localShm, QStringLiteral("/wc_video_local_y"));
  state.apply(Ev(R"({"event":"video_render_stopped","channel":"remote"})"));
  QVERIFY(!state.data().remoteShmReady);
}

void TestAppState::audioConfigUpdatesVolumeAndApm() {
  AppState state;
  state.apply(Ev(R"({"event":"audio_config",
      "device":{"speaker_volume":80,"mic_muted":true,
                "speaker_enabled":true,"speaker_muted":false},
      "processing":{"echo_canceller":{"enabled":true},
                    "noise_suppression":{"enabled":false},
                    "gain_controller1":{"enabled":true}}})"));
  QCOMPARE(state.data().speakerVolume, 80);
  QVERIFY(state.data().micMuted);
  QVERIFY(state.data().speakerEnabled);
  QVERIFY(!state.data().speakerMuted);
  QVERIFY(state.data().aec);
  QVERIFY(!state.data().ns);
  QVERIFY(state.data().agc);
}

void TestAppState::audioProcessingUpdatesFlags() {
  AppState state;
  state.apply(Ev(R"({"event":"audio_processing","aec":true,"ns":false,"agc":true})"));
  QVERIFY(state.data().aec);
  QVERIFY(!state.data().ns);
  QVERIFY(state.data().agc);
}

void TestAppState::unknownEventDoesNotChangeSnapshot() {
  AppState state;
  state.apply(Ev(R"({"event":"signal_client.signed_in","id":9})"));
  const QJsonObject before = state.snapshot();
  state.apply(Ev(R"({"event":"future.thing","value":1})"));
  QCOMPARE(state.snapshot(), before);
}

void TestAppState::commandResultFailureRecordsError() {
  AppState state;
  state.apply(Ev(R"({"event":"command.result","id":1,"cmd":"call",
                     "ok":false,"code":"usage","msg":"bad"})"));
  QVERIFY(state.data().lastError.contains("usage"));
  QVERIFY(state.data().lastError.contains("bad"));
}

void TestAppState::localDisconnectClearsSocket() {
  AppState state;
  state.apply(Ev(R"({"event":"ipc.connected","json":true})"));
  state.apply(Ev(R"({"event":"ipc.disconnected"})"));
  QVERIFY(!state.data().socketConnected);
  QVERIFY(!state.data().jsonSupported);
}

void TestAppState::renderMissDoesNotSetError() {
  AppState state;
  state.apply(Ev(R"({"event":"command.result","id":1,
                     "cmd":"get_video_render","ok":false,
                     "code":"not_in_call","msg":"no remote video render"})"));
  QVERIFY(state.data().lastError.isEmpty());
}

void TestAppState::statusReceivedTracksHandshake() {
  AppState state;
  state.apply(Ev(R"({"event":"ipc.connected","json":true})"));
  QVERIFY(!state.data().statusReceived);
  state.apply(Ev(R"({"event":"peer_connection_status","signed_in":false,
                     "my_id":0,"connected":false,
                     "data_channel_open":false,"peer_id":0})"));
  QVERIFY(state.data().statusReceived);
  state.apply(Ev(R"({"event":"ipc.disconnected"})"));
  QVERIFY(!state.data().statusReceived);
}

void TestAppState::videoStatsStayOutOfEditableParams() {
  AppState state;
  state.apply(Ev(R"({"event":"video_params","enabled":true,
                     "bitrate_kbps":1500,"fps":25})"));
  state.apply(Ev(R"({"event":"video_stats","target_bitrate":1500000,
                     "fps":29})"));
  QCOMPARE(state.data().bitrateKbps, 1500);
  QCOMPARE(state.data().encodeFps, 25);
  QCOMPARE(state.data().actualBitrateBps, 1500000);
  QCOMPARE(state.data().actualFps, 29);
}

void TestAppState::videoCapabilitiesParsed() {
  AppState state;
  state.apply(Ev(R"({"event":"video_device_capabilities","id":"synthetic",
      "formats":[{"pixel_format":"I420","sizes":[
        {"width":1280,"height":720,"fps":[30],"selectable":true},
        {"width":640,"height":480,"fps":[15,30],"selectable":false}]}]})"));
  QCOMPARE(state.data().capabilitiesDeviceId, QStringLiteral("synthetic"));
  QCOMPARE(state.data().videoProfiles.size(), 1);
  QCOMPARE(state.data().videoProfiles[0].width, 1280);
  QCOMPARE(state.data().videoProfiles[0].height, 720);
  QCOMPARE(state.data().videoProfiles[0].fps, 30);
}

void TestAppState::videoAndAudioStatsParsed() {
  AppState state;
  state.apply(Ev(R"({"event":"video_stats","fps":29,"target_bitrate":1500000,
      "bytes_sent":100,"packets_sent":90,"packets_lost":12,"jitter_ms":3,
      "rtt_ms":26,"available_outgoing_bitrate":2000000,
      "quality_limitation":"none","frames_encoded":870,
      "key_frames_encoded":3,"pli_count":1,"nack_count":4})"));
  QCOMPARE(state.data().videoStats.fps, 29);
  QCOMPARE(state.data().videoStats.packetsLost, 12);
  QCOMPARE(state.data().videoStats.qualityLimitation,
           QStringLiteral("none"));
  QCOMPARE(state.data().videoStats.nackCount, 4);

  state.apply(Ev(R"({"event":"audio_stats","enabled":true,"in_call":true,
      "recv":{"codec":"opus","packets_received":500,"bytes_received":40000,
              "packets_lost":2,"jitter_ms":8,"audio_level":0.42},
      "send":{"codec":"opus","packets_sent":480,"bytes_sent":38400,
              "target_bitrate":32000},
      "remote":{"rtt_ms":24,"fraction_lost":0.01},
      "apm":{"residual_echo_likelihood":0.02,"echo_return_loss":42.5,
             "delay_median_ms":18.0},
      "playout":{"underruns":1,"delay_ms":20,"playing":true,
                 "output_device":"wc_sink2"}})"));
  QCOMPARE(state.data().audioStats.recvCodec, QStringLiteral("opus"));
  QCOMPARE(state.data().audioStats.recvLevel, 0.42);
  QCOMPARE(state.data().audioStats.playoutDevice,
           QStringLiteral("wc_sink2"));
  QVERIFY(state.data().audioStats.playoutPlaying);

  state.apply(Ev(R"({"event":"stats","transport":{"dtls_state":"connected"}})"));
  QCOMPARE(state.data().connStats.value("transport")
               .toObject()
               .value("dtls_state")
               .toString(),
           QStringLiteral("connected"));
}

void TestAppState::statsSnapshotParsed() {
  AppState state;
  state.apply(Ev(R"({"event":"stats",
    "candidate_pair":{"current_round_trip_time":0.024},
    "inbound_rtp":[
      {"kind":"video","codec":"VP8","packets_received":900,
       "bytes_received":1200000,"packets_lost":3,"jitter":0.004,
       "frames_per_second":30,"frame_width":1280,"frame_height":720,
       "frames_decoded":870,"frames_dropped":2},
      {"kind":"audio","codec":"opus","packets_received":500,
       "bytes_received":40000,"packets_lost":2,"jitter":0.008,
       "audio_level":0.42}],
    "outbound_rtp":[
      {"kind":"video","codec":"VP8","packets_sent":900,"bytes_sent":1200000,
       "target_bitrate":1500000,"frames_encoded":870,"frames_per_second":30,
       "frame_width":1280,"frame_height":720,
       "quality_limitation_reason":"none"},
      {"kind":"audio","codec":"opus","packets_sent":480,"bytes_sent":38400,
       "target_bitrate":32000}],
    "remote_inbound_rtp":[
      {"kind":"video","round_trip_time":0.026,"fraction_lost":0.01,
       "jitter":0.004},
      {"kind":"audio","round_trip_time":0.024,"fraction_lost":0.01,
       "jitter":0.008}]})"));
  QVERIFY(state.data().hasStatsSnapshot);
  QVERIFY(state.data().videoInbound.present);
  QCOMPARE(state.data().videoInbound.framesDecoded, 870);
  QCOMPARE(state.data().videoInbound.framesDropped, 2);
  QCOMPARE(state.data().videoInbound.width, 1280);
  QCOMPARE(state.data().audioInbound.audioLevel, 0.42);
  QCOMPARE(state.data().videoOutbound.targetBitrateBps, 1500000.0);
  QCOMPARE(state.data().videoRemote.rttMs, 26.0);
  QCOMPARE(state.data().audioRemote.fractionLost, 0.01);
}

void TestAppState::renderAndKeyframeParsed() {
  AppState state;
  state.apply(Ev(R"({"event":"video_render","channel":"remote",
      "name":"/wc_video_remote_a","format":"I420","width":1280,
      "height":720,"slot_size":4194304,"slots":8,"ready":true})"));
  QVERIFY(state.data().remoteRender.present);
  QCOMPARE(state.data().remoteRender.name, QStringLiteral("/wc_video_remote_a"));
  QCOMPARE(state.data().remoteRender.slotCount, 8);
  QVERIFY(state.data().remoteRender.ready);

  state.apply(Ev(R"({"event":"keyframe_requested","result":"success"})"));
  QCOMPARE(state.data().keyframeResult, QStringLiteral("success"));
}

void TestAppState::audioAvailabilityParsed() {
  AppState state;
  state.apply(Ev(R"({"event":"audio_devices","current":"",
      "devices":[{"id":"a","name":"A","available":"unknown"},
                 {"id":"b","name":"B","available":"no"},
                 {"id":"c","name":"C","available":"yes"}]})"));
  QCOMPARE(state.data().audioInDevices.size(), 3);
  QCOMPARE(state.data().audioInDevices[0].availability,
           QStringLiteral("unknown"));
  QVERIFY(state.data().audioInDevices[0].available);
  QCOMPARE(state.data().audioInDevices[1].availability, QStringLiteral("no"));
  QVERIFY(!state.data().audioInDevices[1].available);
}

void TestAppState::snapshotIncludesRosterDevicesMessages() {
  AppState state;
  state.apply(Ev(R"({"event":"signal_client.roster","peers":[
      {"id":2,"name":"beta","state":"idle"}]})"));
  state.apply(Ev(R"({"event":"video_devices","current":"synthetic",
      "devices":[{"id":"synthetic","name":"Synthetic","synthetic":true}]})"));
  state.apply(Ev(R"({"event":"audio_devices","current":"",
      "devices":[{"id":"mic1","name":"USB MIC","available":"yes"}]})"));
  state.apply(Ev(R"({"event":"audio_output_devices","current":"default",
      "devices":[{"id":"sink1","name":"Speaker","available":"yes",
                  "is_default":true}]})"));

  const QJsonObject snapshot = state.snapshot();
  QCOMPARE(snapshot.value("schema").toInt(), 1);
  QCOMPARE(snapshot.value("roster").toArray().size(), 1);
  QCOMPARE(snapshot.value("roster").toArray().at(0).toObject()
               .value("name").toString(),
           QStringLiteral("beta"));
  QCOMPARE(snapshot.value("devices").toObject().value("video").toArray()
               .at(0).toObject().value("id").toString(),
           QStringLiteral("synthetic"));
  QCOMPARE(snapshot.value("devices").toObject().value("audioOut").toArray()
               .at(0).toObject().value("default").toBool(),
           true);
}

void TestAppState::messageEventsRecorded() {
  AppState state;
  state.apply(Ev(R"({"event":"data_channel_msg","text":"hello"})"));
  state.apply(Ev(R"({"event":"signal_client.message","from":2,
                     "text":"hi there"})"));
  QCOMPARE(state.data().recentMessages.size(), 2);
  QCOMPARE(state.data().lastInbound.kind, QStringLiteral("signal"));
  QCOMPARE(state.data().lastInbound.from, 2);
  const QJsonObject snapshot = state.snapshot();
  QCOMPARE(snapshot.value("messages").toObject().value("lastInbound")
               .toObject().value("text").toString(),
           QStringLiteral("hi there"));
  QCOMPARE(snapshot.value("messages").toObject().value("recent")
               .toArray().size(), 2);
}

void TestAppState::outgoingCallPeerSetAndClearedOnFailure() {
  AppState state;
  state.setOutgoingCallPeer(7);
  QVERIFY(state.data().inCall);
  QCOMPARE(state.data().peerId, 7);

  state.apply(Ev(R"({"event":"command.result","id":1,"cmd":"call",
                     "ok":false,"code":"peer_busy","msg":"busy"})"));
  QVERIFY(!state.data().inCall);
  QCOMPARE(state.data().peerId, 0);
  QVERIFY(state.data().lastError.contains(QStringLiteral("peer_busy")));
}

void TestAppState::establishedCallIgnoresDuplicateCallFailure() {
  AppState state;
  state.setOutgoingCallPeer(7);
  state.apply(Ev(R"({"event":"signal_client.local_sdp","type":"offer"})"));
  state.apply(Ev(R"({"event":"command.result","id":2,"cmd":"call",
                     "ok":false,"code":"already_in_call","msg":"busy"})"));
  QVERIFY(state.data().inCall);
  QCOMPARE(state.data().peerId, 7);
}

void TestAppState::deviceChangedEventsRefreshLists() {
  AppState state;
  state.apply(Ev(R"({"event":"video_devices_changed",
      "current":"synthetic",
      "devices":[{"id":"synthetic","name":"Synthetic","synthetic":true},
                 {"id":"v4l2:cam","name":"Camera","synthetic":false}],
      "reason":"device_added"})"));
  QCOMPARE(state.data().videoDevices.size(), 2);
  QCOMPARE(state.data().videoDeviceId, QStringLiteral("synthetic"));

  state.apply(Ev(R"({"event":"audio_devices_changed","current":"",
      "devices":[{"id":"mic1","name":"MIC","available":"yes"}],
      "reason":"device_added"})"));
  QCOMPARE(state.data().audioInDevices.size(), 1);
  QCOMPARE(state.data().audioInDevices[0].id, QStringLiteral("mic1"));

  state.apply(Ev(R"({"event":"audio_output_devices_changed",
      "current":"default",
      "devices":[{"id":"sink1","name":"Sink","available":"yes",
                  "is_default":true}],
      "reason":"device_added"})"));
  QCOMPARE(state.data().audioOutDevices.size(), 1);
  QVERIFY(state.data().audioOutDevices[0].isDefault);
}

void TestAppState::ipcDisconnectKeepsCallUnknown() {
  AppState state;
  state.apply(Ev(R"({"event":"signal_client.incoming_call","from":5})"));
  QVERIFY(state.data().inCall);
  state.apply(Ev(R"({"event":"ipc.disconnected"})"));
  // IPC 断开只是观察不到 daemon；保留最后已知通话并标记未知。
  QVERIFY(state.data().inCall);
  QVERIFY(state.data().callUnknown);
  QVERIFY(!state.data().socketConnected);

  // 重连后 peer_connection_status 回来，未知解除。
  state.apply(Ev(R"({"event":"peer_connection_status","signed_in":true,
      "my_id":3,"name":"robot01","connected":true,
      "data_channel_open":true,"peer_id":5})"));
  QVERIFY(state.data().inCall);
  QVERIFY(!state.data().callUnknown);
}

void TestAppState::snapshotIncludesLinkState() {
  AppState state;
  state.setBackendLink(QStringLiteral("retrying"), 2, 1500);
  const QJsonObject connection = Sub(state, "connection");
  QCOMPARE(connection.value("link").toString(), QStringLiteral("retrying"));
  QCOMPARE(connection.value("reconnectAttempt").toInt(), 2);
  QCOMPARE(connection.value("reconnectInMs").toInt(), 1500);

  state.apply(Ev(R"({"event":"signal_client.incoming_call","from":5})"));
  state.apply(Ev(R"({"event":"ipc.disconnected"})"));
  QCOMPARE(Sub(state, "call").value("unknown").toBool(), true);
}

void TestAppState::videoParamsRecordDeviceAndFormat() {
  AppState state;
  state.apply(Ev(R"({"event":"video_params","enabled":true,"in_call":true,
      "device_id":"v4l2:/dev/video0","device_name":"USB Camera",
      "device_synthetic":false,"capture_width":1280,"capture_height":720,
      "capture_fps":30,"capture_format":"MJPG","width":640,"height":480,
      "fps":25,"bitrate_kbps":1500,"degradation":"balanced"})"));
  QCOMPARE(state.data().videoDeviceName, QStringLiteral("USB Camera"));
  QVERIFY(!state.data().videoDeviceSynthetic);
  QCOMPARE(state.data().captureFormat, QStringLiteral("MJPG"));

  state.apply(Ev(R"({"event":"video_render","channel":"local",
      "name":"/wc_video_local_x","format":"I420","width":640,"height":480,
      "slot_size":4194304,"slots":8,"ready":true})"));

  const QJsonObject video = Sub(state, "video");
  QCOMPARE(video.value("deviceName").toString(),
           QStringLiteral("USB Camera"));
  QCOMPARE(video.value("deviceSynthetic").toBool(), false);
  QCOMPARE(video.value("captureFormat").toString(), QStringLiteral("MJPG"));
  const QJsonObject local =
      video.value("render").toObject().value("local").toObject();
  QCOMPARE(local.value("format").toString(), QStringLiteral("I420"));
  QCOMPARE(local.value("width").toInt(), 640);
  QCOMPARE(local.value("height").toInt(), 480);
  QCOMPARE(local.value("slotSize").toInt(), 4194304);
  QCOMPARE(local.value("slots").toInt(), 8);
  QVERIFY(local.value("ready").toBool());
}

void TestAppState::audioStatusAndConfigRecordDetails() {
  AppState state;
  state.apply(Ev(R"({"event":"audio_status","enabled":true,
      "device_id":"alsa_input.usb","device_name":"USB MIC",
      "in_call":true,"aec":true,"ns":true,"agc":true,
      "has_device_module":false,"output_device_id":"alsa_output.hdmi",
      "output_device_name":"HDMI","speaker_enabled":true,
      "speaker_muted":false})"));
  QCOMPARE(state.data().audioInName, QStringLiteral("USB MIC"));
  QCOMPARE(state.data().audioOutName, QStringLiteral("HDMI"));
  QVERIFY(!state.data().hasDeviceModule);

  state.apply(Ev(R"({"event":"audio_config","processing":{},
      "source":{},"pending_source":[],
      "device":{"device_id":"alsa_input.usb","device_name":"USB MIC",
                "in_call":true,"has_device_module":false,"mic_muted":true,
                "speaker_volume_available":false,
                "speaker_volume":40,"speaker_mute_available":true,
                "speaker_muted":false,"speaker_enabled":true,
                "recording_sample_rate":48000,
                "playout_sample_rate":44100,
                "stereo_recording":true,"stereo_playout":false}})"));
  QVERIFY(state.data().micMuted);
  QCOMPARE(state.data().recordingSampleRate, 48000);
  QCOMPARE(state.data().playoutSampleRate, 44100);
  QVERIFY(state.data().stereoRecording);
  QVERIFY(!state.data().stereoPlayout);
  QVERIFY(!state.data().speakerVolumeAvailable);

  const QJsonObject audio = Sub(state, "audio");
  QCOMPARE(audio.value("inName").toString(), QStringLiteral("USB MIC"));
  QCOMPARE(audio.value("outName").toString(), QStringLiteral("HDMI"));
  QCOMPARE(audio.value("hasDeviceModule").toBool(), false);
  QCOMPARE(audio.value("micMuted").toBool(), true);
  QCOMPARE(audio.value("recordingSampleRate").toInt(), 48000);
  QCOMPARE(audio.value("playoutSampleRate").toInt(), 44100);
  QCOMPARE(audio.value("stereoRecording").toBool(), true);
  QCOMPARE(audio.value("stereoPlayout").toBool(), false);
  const QJsonObject speaker = audio.value("speaker").toObject();
  QCOMPARE(speaker.value("volumeAvailable").toBool(), false);
  QCOMPARE(speaker.value("muteAvailable").toBool(), true);
}

void TestAppState::paramsTimestampsSdpAndCandidates() {
  AppState state;
  state.apply(Ev(R"({"event":"ipc.connected","json":true,
      "commands":["call","get_stats"]})"));
  QCOMPARE(state.data().availableCommands.size(), 2);

  state.apply(Ev(R"({"event":"peer_connection_status","signed_in":true,
      "my_id":1,"name":"robot01","connected":false,
      "data_channel_open":false,"peer_id":0})"));
  QVERIFY(state.data().connectionParamsAtMs > 0);
  state.apply(Ev(R"({"event":"video_params","enabled":true})"));
  QVERIFY(state.data().videoParamsAtMs > 0);
  state.apply(Ev(R"({"event":"audio_status","enabled":false})"));
  QVERIFY(state.data().audioParamsAtMs > 0);

  state.apply(Ev(R"({"event":"signal_client.local_sdp","type":"offer",
      "sdp":"v=0 local"})"));
  state.apply(Ev(R"({"event":"signal_client.remote_sdp","type":"answer",
      "sdp":"v=0 remote"})"));
  QCOMPARE(state.data().lastLocalSdp.type, QStringLiteral("offer"));
  QCOMPARE(state.data().lastLocalSdp.sdp, QStringLiteral("v=0 local"));
  QCOMPARE(state.data().lastRemoteSdp.type, QStringLiteral("answer"));

  state.apply(Ev(R"({"event":"signal_client.local_candidate",
      "candidate":"candidate:1 1 udp 1 10.0.0.1 5000 typ host","mid":"0",
      "index":1})"));
  state.apply(Ev(R"({"event":"signal_client.remote_candidate",
      "candidate":"candidate:2 1 udp 1 10.0.0.2 6000 typ host","mid":"0",
      "index":2})"));
  QCOMPARE(state.data().recentLocalCandidates.size(), 1);
  QCOMPARE(state.data().recentRemoteCandidates.size(), 1);
  QCOMPARE(state.data().recentLocalCandidates[0].mid, QStringLiteral("0"));

  const QJsonObject connection = Sub(state, "connection");
  QVERIFY(connection.value("paramsAtMs").toDouble() > 0);
  QCOMPARE(connection.value("commands").toArray().size(), 2);
  QCOMPARE(connection.value("localSdp").toObject().value("type").toString(),
           QStringLiteral("offer"));
  QCOMPARE(connection.value("remoteSdp").toObject().value("type").toString(),
           QStringLiteral("answer"));
  QCOMPARE(connection.value("localCandidates").toArray().size(), 1);
  QCOMPARE(connection.value("remoteCandidates").toArray().size(), 1);

  QVERIFY(Sub(state, "video").value("paramsAtMs").toDouble() > 0);
  QVERIFY(Sub(state, "audio").value("paramsAtMs").toDouble() > 0);
}

void TestAppState::videoDevicesRecordDefaultProfile() {
  AppState state;
  state.apply(Ev(R"({"event":"video_devices","current":"cam",
      "devices":[{"id":"synthetic","name":"Synthetic","synthetic":true,
                  "width":640,"height":480,"fps":30}]})"));
  QCOMPARE(state.data().videoDevices.size(), 1);
  QCOMPARE(state.data().videoDevices[0].defaultWidth, 640);
  QCOMPARE(state.data().videoDevices[0].defaultHeight, 480);
  QCOMPARE(state.data().videoDevices[0].defaultFps, 30);
  const QJsonObject device = state.snapshot().value("devices").toObject()
                                 .value("video").toArray().at(0).toObject();
  QCOMPARE(device.value("defaultWidth").toInt(), 640);
  QCOMPARE(device.value("defaultHeight").toInt(), 480);
  QCOMPARE(device.value("defaultFps").toInt(), 30);
}

void TestAppState::lastActionFromCommandResult() {
  AppState state;
  state.apply(Ev(R"({"event":"command.result","cmd":"set_bitrate",
                    "ok":true})"));
  const QJsonObject last = Sub(state, "actions").value("last").toObject();
  QCOMPARE(last.value("command").toString(), QStringLiteral("set_bitrate"));
  QVERIFY(last.value("ok").toBool());
  QVERIFY(last.value("atMs").toDouble() > 0);

  state.apply(Ev(R"({"event":"command.result","cmd":"get_video_render",
                    "ok":false,"code":"not_in_call"})"));
  const QJsonObject last2 = Sub(state, "actions").value("last").toObject();
  QCOMPARE(last2.value("command").toString(),
           QStringLiteral("get_video_render"));
  QVERIFY(!last2.value("ok").toBool());
  QCOMPARE(last2.value("code").toString(), QStringLiteral("not_in_call"));
}

void TestAppState::lastActionFromError() {
  AppState state;
  state.apply(Ev(R"({"event":"ipc.error","code":"peer_offline",
                    "msg":"peer is offline"})"));
  const QJsonObject last = Sub(state, "actions").value("last").toObject();
  QVERIFY(!last.value("ok").toBool());
  QCOMPARE(last.value("code").toString(), QStringLiteral("peer_offline"));
  QVERIFY(last.value("atMs").toDouble() > 0);
}


void TestAppState::remoteSupportedAndPolicy() {
  AppState state;
  state.setRemoteAgentEnabled(true);
  state.apply(Ev(R"({"event":"remote_supported","supported":true,
                    "allowed":false,"proto":1})"));
  QJsonObject remote = Sub(state, "remote");
  QCOMPARE(remote.value("supportedKnown").toBool(), true);
  QCOMPARE(remote.value("supported").toBool(), true);
  QCOMPARE(remote.value("permitted").toBool(), false);
  state.apply(Ev(R"({"event":"remote_policy","allowed":false})"));
  remote = Sub(state, "remote");
  QCOMPARE(remote.value("agent").toObject().value("enabled").toBool(), true);
  QCOMPARE(remote.value("agent").toObject().value("allowed").toBool(), false);
}

void TestAppState::remoteDevicesParsed() {
  AppState state;
  state.apply(Ev(R"({"event":"remote_devices",
    "video_devices":[{"id":"synthetic","name":"Synthetic","synthetic":true,
                      "width":640,"height":480,"fps":30}],
    "audio_in":[{"id":"mic-1","name":"USB MIC","available":"yes",
                 "hardware_sample_rate":48000,"hardware_channels":2}],
    "audio_out":[{"id":"spk-1","name":"Speaker","available":"yes",
                  "default":true}],
    "status":{"video_enabled":false,"video_device_id":"synthetic",
              "video_device_name":"Synthetic","width":640,"height":480,
              "fps":30,"audio_enabled":false}})")); 
  QJsonObject remote = Sub(state, "remote");
  QCOMPARE(remote.value("present").toBool(), true);
  QCOMPARE(remote.value("videoDevices").toArray().size(), 1);
  QCOMPARE(remote.value("audioIn").toArray().size(), 1);
  QCOMPARE(remote.value("audioOut").toArray().size(), 1);
  QCOMPARE(remote.value("status").toObject().value("videoDeviceId").toString(),
           QStringLiteral("synthetic"));
}

void TestAppState::remoteCapsBuildsProfiles() {
  AppState state;
  state.apply(Ev(R"({"event":"remote_devices",
    "video_devices":[{"id":"synthetic","name":"Synthetic"}],
    "audio_in":[],"audio_out":[],
    "status":{"video_device_id":"synthetic"}})"));
  state.apply(Ev(R"({"event":"remote_caps","id":"synthetic","formats":[
    {"pixel_format":"MJPG","sizes":[
      {"width":640,"height":480,"fps":[30],"selectable":true},
      {"width":1280,"height":720,"fps":[60],"selectable":false}]}]})"));
  const QJsonObject remote = Sub(state, "remote");
  QCOMPARE(remote.value("profiles").toArray().size(), 1);
  const QJsonObject profile = remote.value("profiles").toArray().first().toObject();
  QCOMPARE(profile.value("width").toInt(), 640);
  QCOMPARE(profile.value("fps").toInt(), 30);
}

void TestAppState::remoteStatusUpdatesDevice() {
  AppState state;
  state.apply(Ev(R"({"event":"remote_status","video_enabled":true,
    "video_device_id":"synthetic","video_device_name":"Synthetic",
    "width":640,"height":480,"fps":30,"audio_enabled":true,
    "audio_device_id":"mic-1","audio_device_name":"USB MIC",
    "bitrate_kbps":800,"encode_fps":20,"degradation":"balanced",
    "speaker_volume":55,"speaker_muted":true,"mic_muted":false,
    "speaker_enabled":false,"aec":false,"ns":true,"agc":false})"));
  const AppStateData& data = state.data();
  QVERIFY(data.remote.status.videoEnabled);
  QCOMPARE(data.remote.status.width, 640);
  QCOMPARE(data.remote.status.audioInId, QStringLiteral("mic-1"));
  QCOMPARE(data.remote.status.bitrateKbps, 800);
  QCOMPARE(data.remote.status.encodeFps, 20);
  QCOMPARE(data.remote.status.degradation, QStringLiteral("balanced"));
  QCOMPARE(data.remote.status.speakerVolume, 55);
  QVERIFY(data.remote.status.speakerMuted);
  QVERIFY(!data.remote.status.speakerEnabled);
  QVERIFY(!data.remote.status.aec);
  QVERIFY(!data.remote.status.agc);
  const QJsonObject remote = Sub(state, "remote");
  QCOMPARE(remote.value("status").toObject().value("bitrateKbps").toInt(),
           800);
}

void TestAppState::remoteResultFailureRecordsError() {
  AppState state;
  state.apply(Ev(R"({"event":"remote_control.result","cmd":"remote_video_on",
                    "ok":false,"code":"denied","msg":"disabled"})"));
  QVERIFY(state.data().lastError.contains(QStringLiteral("denied")));
  const QJsonObject last = Sub(state, "actions").value("last").toObject();
  QCOMPARE(last.value("command").toString(), QStringLiteral("remote_video_on"));
  QCOMPARE(last.value("channel").toString(), QStringLiteral("remote"));
  QVERIFY(!last.value("ok").toBool());
}

void TestAppState::remoteUnsupportedClearsDevices() {
  AppState state;
  state.apply(Ev(R"({"event":"remote_devices",
    "video_devices":[{"id":"synthetic"}],"audio_in":[],"audio_out":[],
    "status":{"video_device_id":"synthetic"}})"));
  state.apply(Ev(R"({"event":"remote_supported","supported":false,
                    "reason":"no_agent"})"));
  const QJsonObject remote = Sub(state, "remote");
  QCOMPARE(remote.value("supported").toBool(), false);
  QCOMPARE(remote.value("present").toBool(), false);
  QCOMPARE(remote.value("videoDevices").toArray().size(), 0);
}


void TestAppState::robotEventsParsed() {
  AppState state;
  state.apply(Ev(R"({"event":"robot_state","enabled":true,
    "speedPercent":60,"keys":["w","a"],"lastSeq":4,"sent":4,
    "ack":3,"acked":true,"serialOpen":false,"serialPath":"/dev/ttyS9",
    "serialError":"","lastError":""})")); 
  QJsonObject robot = Sub(state, "robot");
  QCOMPARE(robot.value("enabled").toBool(), true);
  QCOMPARE(robot.value("speedPercent").toInt(), 60);
  QCOMPARE(robot.value("keys").toArray().size(), 2);
  state.apply(Ev(R"({"event":"robot_ack","ack":4,"ok":true,
                    "serial":true})"));
  robot = Sub(state, "robot");
  QCOMPARE(robot.value("ack").toInt(), 4);
  QCOMPARE(robot.value("serialOpen").toBool(), true);
  state.apply(Ev(R"({"event":"robot_serial","open":false,
                    "path":"/dev/ttyS9","error":"write failed"})"));
  robot = Sub(state, "robot");
  QCOMPARE(robot.value("serialOpen").toBool(), false);
  QCOMPARE(robot.value("serialError").toString(), QStringLiteral("write failed"));
}

QTEST_MAIN(TestAppState)
#include "tst_app_state.moc"
