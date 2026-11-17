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

QTEST_MAIN(TestAppState)
#include "tst_app_state.moc"
