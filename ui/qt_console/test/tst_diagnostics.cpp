#include <QtTest>

#include <QComboBox>
#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QTableWidget>

#include "app_state.h"
#include "panels/diagnostics_pages.h"
#include "panels/diagnostics_panel.h"
#include "stats_controller.h"

namespace {

QJsonObject Json(const char* text) {
  return QJsonDocument::fromJson(QByteArray(text)).object();
}

bool HasCommand(const QSignalSpy& spy, const QString& cmd) {
  for (int i = 0; i < spy.count(); ++i) {
    if (spy.at(i).at(0).toString() == cmd) return true;
  }
  return false;
}

QString TextOf(DiagnosticsPanel* panel, const char* name) {
  auto* label = panel->findChild<QLabel*>(QString::fromLatin1(name));
  return label != nullptr ? label->text() : QString();
}

QString TableItem(DiagnosticsPanel* panel, const char* name, int row,
                  int column) {
  auto* table = panel->findChild<QTableWidget*>(QString::fromLatin1(name));
  if (table == nullptr || table->item(row, column) == nullptr) return QString();
  return table->item(row, column)->text();
}

}  // namespace

class TestDiagnostics : public QObject {
  Q_OBJECT
 private slots:
  void init();
  void railSwitchesPages();
  void connectionPageShowsState();
  void connectionStatsTables();
  void videoParamsDevicesAndCapabilities();
  void videoRenderAndSlices();
  void videoStatsToggle();
  void audioStatusConfigAndDevices();
  void audioStatsToggle();
  void rawCommandsAndSnapshot();
  void refreshAllEmitsQueries();
  void collectEmitsGetStats();

 private:
  StatsController* controller_ = nullptr;
};

void TestDiagnostics::init() {
  controller_ = new StatsController(this);
  controller_->setSender([](const QString&, const QVariantMap&) {
    return true;
  });
}

void TestDiagnostics::railSwitchesPages() {
  DiagnosticsPanel panel(controller_);
  auto* stack = panel.findChild<QStackedWidget*>(QStringLiteral("diagStack"));
  auto* video = panel.findChild<DiagRailCard*>(QStringLiteral("railVideo"));
  auto* raw = panel.findChild<DiagRailCard*>(QStringLiteral("railRaw"));
  QVERIFY(stack != nullptr);
  QVERIFY(video != nullptr);
  QVERIFY(raw != nullptr);
  QCOMPARE(stack->count(), 4);
  QCOMPARE(stack->currentIndex(), 0);

  QTest::mouseClick(video, Qt::LeftButton);
  QCOMPARE(stack->currentIndex(), 1);
  auto* title = panel.findChild<QLabel*>(QStringLiteral("diagPageTitle"));
  QCOMPARE(title->text(), QStringLiteral("视频"));

  QTest::mouseClick(raw, Qt::LeftButton);
  QCOMPARE(stack->currentIndex(), 3);
}

void TestDiagnostics::connectionPageShowsState() {
  DiagnosticsPanel panel(controller_);
  AppStateData state;
  state.socketConnected = true;
  state.signedIn = true;
  state.myId = 2;
  state.name = QStringLiteral("robot01");
  state.inCall = true;
  state.peerId = 1;
  state.dcOpen = true;
  state.pcState = QStringLiteral("connected");
  state.iceMode = QStringLiteral("host");
  state.iceStun = QStringLiteral("stun:stun.l.google.com:19302");
  state.iceTurn = QStringLiteral("turn:1.2.3.4");
  state.iceTurnUser = QStringLiteral("test");
  state.connectionParamsAtMs = QDateTime::currentMSecsSinceEpoch();
  panel.applyState(state);

  QCOMPARE(TextOf(&panel, "diagSignedIn"), QStringLiteral("是"));
  QCOMPARE(TextOf(&panel, "diagMyId"), QStringLiteral("2"));
  QCOMPARE(TextOf(&panel, "diagName"), QStringLiteral("robot01"));
  QCOMPARE(TextOf(&panel, "diagPeerId"), QStringLiteral("#1"));
  QCOMPARE(TextOf(&panel, "diagDcOpen"), QStringLiteral("是"));
  QCOMPARE(TextOf(&panel, "diagPcState"), QStringLiteral("connected"));
  QCOMPARE(TextOf(&panel, "diagIceMode"), QStringLiteral("host"));
  QCOMPARE(TextOf(&panel, "diagIceUser"), QStringLiteral("test"));
  QVERIFY(TextOf(&panel, "diagConnParamsAt").contains(QStringLiteral("更新于")));
}

void TestDiagnostics::connectionStatsTables() {
  DiagnosticsPanel panel(controller_);
  AppStateData state;
  state.connStats = Json(R"({
    "candidate_pair":{"state":"succeeded","nominated":true,"writable":true,
      "current_round_trip_time":24.5,
      "available_outgoing_bitrate":1500000,
      "available_incoming_bitrate":1200000,
      "local_candidate":{"ip":"192.168.1.151","port":50000,
                         "protocol":"udp","candidate_type":"host"},
      "remote_candidate":{"ip":"10.0.0.2","port":60000,
                          "protocol":"udp","candidate_type":"srflx"}},
    "transport":{"dtls_state":"connected","ice_state":"connected",
                 "ice_role":"controlling","packets_received":900,
                 "packets_sent":800,"bytes_received":2048,
                 "bytes_sent":1024,"selected_candidate_pair_id":7},
    "local_candidates":[{"ip":"192.168.1.151","port":50000,
                         "protocol":"udp","candidate_type":"host",
                         "selected":true}],
    "remote_candidates":[{"ip":"10.0.0.2","port":60000,
                          "protocol":"udp","candidate_type":"srflx",
                          "selected":false}],
    "inbound_rtp":[{"kind":"video","codec":"VP8","ssrc":123,
                    "packets_received":900,"bytes_received":4096,
                    "packets_lost":3,"jitter":0.004,"frames_per_second":29,
                    "frame_width":640,"frame_height":480,
                    "frames_decoded":870,"frames_dropped":2}],
    "outbound_rtp":[{"kind":"video","codec":"VP8","ssrc":456,
                     "packets_sent":900,"bytes_sent":8192,
                     "target_bitrate":1500000,"frames_encoded":880,
                     "frames_per_second":30,"frame_width":640,
                     "frame_height":480,"quality_limitation_reason":"none"}],
    "remote_inbound_rtp":[{"kind":"video","ssrc":456,
                           "round_trip_time":25,"fraction_lost":0.01,
                           "jitter":0.002}]})");
  panel.applyState(state);

  QVERIFY(TextOf(&panel, "diagTransport").contains(
      QStringLiteral("dtls=connected")));
  QVERIFY(TextOf(&panel, "diagPair").contains(QStringLiteral("24.5")));
  QCOMPARE(TableItem(&panel, "diagLocalCandidates", 0, 0),
           QStringLiteral("192.168.1.151"));
  QCOMPARE(TableItem(&panel, "diagLocalCandidates", 0, 4),
           QStringLiteral("是"));
  QCOMPARE(TableItem(&panel, "diagInboundRtp", 0, 10),
           QStringLiteral("2"));
  QCOMPARE(TableItem(&panel, "diagOutboundRtp", 0, 5),
           QStringLiteral("1.5 Mbps"));
  QCOMPARE(TableItem(&panel, "diagRemoteRtp", 0, 2),
           QStringLiteral("25.0"));
}

void TestDiagnostics::videoParamsDevicesAndCapabilities() {
  DiagnosticsPanel panel(controller_);
  AppStateData state;
  state.videoEnabled = true;
  state.inCall = true;
  state.videoDeviceId = QStringLiteral("cam");
  state.videoDeviceName = QStringLiteral("USB Camera");
  state.captureWidth = 1280;
  state.captureHeight = 720;
  state.captureFps = 30;
  state.captureFormat = QStringLiteral("MJPG");
  state.videoParamsAtMs = QDateTime::currentMSecsSinceEpoch();
  VideoDeviceInfo device;
  device.id = QStringLiteral("cam");
  device.name = QStringLiteral("USB Camera");
  device.defaultWidth = 640;
  device.defaultHeight = 480;
  device.defaultFps = 30;
  state.videoDevices.append(device);
  state.capabilities.append({QStringLiteral("MJPG"), 1280, 720, 30, true});
  state.capabilities.append({QStringLiteral("YUYV"), 640, 480, 30, false});
  panel.applyState(state);

  QCOMPARE(TextOf(&panel, "diagVideoEnabled"), QStringLiteral("是"));
  QCOMPARE(TextOf(&panel, "diagVideoDeviceName"),
           QStringLiteral("USB Camera"));
  QCOMPARE(TextOf(&panel, "diagVideoCaptureFormat"), QStringLiteral("MJPG"));
  QVERIFY(TextOf(&panel, "diagVideoCapture").contains(QStringLiteral("1280×720@30")));
  QCOMPARE(TableItem(&panel, "diagVideoDevices", 0, 3),
           QStringLiteral("640×480@30"));
  QCOMPARE(TableItem(&panel, "diagVideoCapabilities", 0, 3),
           QStringLiteral("是"));
  QCOMPARE(TableItem(&panel, "diagVideoCapabilities", 1, 3),
           QStringLiteral("否"));
}

void TestDiagnostics::videoRenderAndSlices() {
  DiagnosticsPanel panel(controller_);
  AppStateData state;
  state.remoteRender.present = true;
  state.remoteRender.name = QStringLiteral("/wc_video_remote_a");
  state.remoteRender.format = QStringLiteral("I420");
  state.remoteRender.width = 1280;
  state.remoteRender.height = 720;
  state.remoteRender.slotSize = 4194304;
  state.remoteRender.slotCount = 8;
  state.remoteRender.ready = true;
  state.videoInbound.present = true;
  state.videoInbound.codec = QStringLiteral("VP8");
  state.videoInbound.framesDecoded = 870;
  state.videoInbound.framesDropped = 2;
  state.videoRemote.present = true;
  state.videoRemote.rttMs = 26;
  panel.applyState(state);

  QVERIFY(TextOf(&panel, "diagRenderRemote").contains(
      QStringLiteral("/wc_video_remote_a")));
  QVERIFY(TextOf(&panel, "diagRenderRemote").contains(QStringLiteral("4.0MB × 8")));
  QVERIFY(TextOf(&panel, "diagVideoSliceIn").contains(
      QStringLiteral("解码 870")));
  QVERIFY(TextOf(&panel, "diagVideoSliceRemote").contains(QStringLiteral("26")));
}

void TestDiagnostics::videoStatsToggle() {
  DiagnosticsPanel panel(controller_);
  AppStateData state;
  panel.applyState(state);

  auto* toggle =
      panel.findChild<QPushButton*>(QStringLiteral("diagVideoStatsToggle"));
  QVERIFY(toggle != nullptr);
  QTest::mouseClick(toggle, Qt::LeftButton);
  QVERIFY(controller_->videoContinuous());
  QCOMPARE(TextOf(&panel, "diagVideoStatsStatus"),
           QStringLiteral("等待通话且视频开启"));

  state.inCall = true;
  state.videoEnabled = true;
  panel.applyState(state);
  QCOMPARE(TextOf(&panel, "diagVideoStatsStatus"),
           QStringLiteral("等待首个样本"));

  controller_->OnEvent(
      Json(R"({"event":"video_stats","width":640,"height":480,"fps":29})"));
  state.videoStats.width = 640;
  state.videoStats.height = 480;
  state.videoStats.fps = 29;
  panel.applyState(state);
  QVERIFY(TextOf(&panel, "diagVideoStatsStatus").contains(
      QStringLiteral("收集中")));
  QVERIFY(TextOf(&panel, "diagVideoStatsText").contains(
      QStringLiteral("640×480@29")));

  QTest::mouseClick(toggle, Qt::LeftButton);
  QVERIFY(!controller_->videoContinuous());
}

void TestDiagnostics::audioStatusConfigAndDevices() {
  DiagnosticsPanel panel(controller_);
  AppStateData state;
  state.audioEnabled = true;
  state.audioInName = QStringLiteral("USB MIC");
  state.audioInId = QStringLiteral("alsa_input.usb");
  state.audioOutName = QStringLiteral("HDMI");
  state.hasDeviceModule = false;
  state.audioParamsAtMs = QDateTime::currentMSecsSinceEpoch();
  state.recordingSampleRate = 48000;
  state.playoutSampleRate = 44100;
  state.audioConfigJson = Json(R"({"processing":
      {"echo_canceller":{"enabled":true}},
      "source":{"jitter_max_packets":100},
      "pending_source":["stereo_swapping"]})");
  AudioDeviceInfo in;
  in.id = QStringLiteral("alsa_input.usb");
  in.name = QStringLiteral("USB MIC");
  in.availability = QStringLiteral("unknown");
  state.audioInDevices.append(in);
  AudioDeviceInfo out;
  out.id = QStringLiteral("alsa_output.hdmi");
  out.name = QStringLiteral("HDMI");
  out.availability = QStringLiteral("yes");
  out.isDefault = true;
  state.audioOutDevices.append(out);
  panel.applyState(state);

  QVERIFY(TextOf(&panel, "diagAudioInput").contains(QStringLiteral("USB MIC")));
  QCOMPARE(TextOf(&panel, "diagAudioAdm"), QStringLiteral("不可用（dummy）"));
  QVERIFY(TextOf(&panel, "diagAudioSource").contains(
      QStringLiteral("stereo_swapping")));
  auto* apm = panel.findChild<QPlainTextEdit*>(QStringLiteral("diagAudioApm"));
  QVERIFY(apm != nullptr);
  QVERIFY(apm->isReadOnly());
  QVERIFY(apm->toPlainText().contains(QStringLiteral("echo_canceller")));
  QCOMPARE(TableItem(&panel, "diagAudioInDevices", 0, 2),
           QStringLiteral("未知"));
  QCOMPARE(TableItem(&panel, "diagAudioOutDevices", 0, 5),
           QStringLiteral("是"));
}

void TestDiagnostics::audioStatsToggle() {
  DiagnosticsPanel panel(controller_);
  AppStateData state;
  state.audioInbound.present = true;
  state.audioInbound.codec = QStringLiteral("opus");
  state.audioInbound.audioLevel = 0.42;
  state.audioRemote.present = true;
  state.audioRemote.rttMs = 24;
  panel.applyState(state);

  QVERIFY(TextOf(&panel, "diagAudioSliceIn").contains(
      QStringLiteral("level 0.42")));
  QVERIFY(TextOf(&panel, "diagAudioSliceRemote").contains(
      QStringLiteral("24")));

  auto* toggle =
      panel.findChild<QPushButton*>(QStringLiteral("diagAudioStatsToggle"));
  QVERIFY(toggle != nullptr);
  QTest::mouseClick(toggle, Qt::LeftButton);
  QVERIFY(controller_->audioContinuous());
  QCOMPARE(TextOf(&panel, "diagAudioStatsStatus"),
           QStringLiteral("等待通话"));

  state.inCall = true;
  panel.applyState(state);
  QCOMPARE(TextOf(&panel, "diagAudioStatsStatus"),
           QStringLiteral("等待首个样本"));

  controller_->OnEvent(Json(R"({"event":"audio_stats"})"));
  state.audioStats.recvCodec = QStringLiteral("opus");
  state.audioStats.recvPackets = 100;
  panel.applyState(state);
  QVERIFY(TextOf(&panel, "diagAudioStatsStatus").contains(
      QStringLiteral("收集中")));
  QVERIFY(TextOf(&panel, "diagAudioStatsText").contains(
      QStringLiteral("opus")));
}

void TestDiagnostics::rawCommandsAndSnapshot() {
  DiagnosticsPanel panel(controller_);
  AppStateData state;
  state.availableCommands = QStringList{QStringLiteral("call"),
                                        QStringLiteral("get_stats")};
  panel.applyState(state);
  QCOMPARE(TextOf(&panel, "diagCommandsCount"), QStringLiteral("共 2 条"));
  auto* commands =
      panel.findChild<QPlainTextEdit*>(QStringLiteral("diagCommandsText"));
  QVERIFY(commands != nullptr);
  QVERIFY(commands->toPlainText().contains(QStringLiteral("get_stats")));

  panel.setSnapshot(Json(R"({"video":{"enabled":true}})"));
  auto* snapshot =
      panel.findChild<QPlainTextEdit*>(QStringLiteral("diagSnapshotText"));
  QVERIFY(snapshot != nullptr);
  QVERIFY(snapshot->toPlainText().contains(QStringLiteral("enabled")));
}

void TestDiagnostics::refreshAllEmitsQueries() {
  DiagnosticsPanel panel(controller_);
  AppStateData state;
  state.videoDeviceId = QStringLiteral("cam");
  panel.applyState(state);
  auto* refresh =
      panel.findChild<QPushButton*>(QStringLiteral("diagRefreshAll"));
  QVERIFY(refresh != nullptr);
  QSignalSpy spy(&panel, &DiagnosticsPanel::commandRequested);
  QTest::mouseClick(refresh, Qt::LeftButton);
  for (const char* cmd :
       {"peer_connection_status", "get_ice_config", "get_stats",
        "get_video_status", "get_video_devices", "get_audio_status",
        "get_audio_config", "get_audio_devices",
        "get_audio_output_devices", "get_video_device_capabilities",
        "get_video_render"}) {
    QVERIFY2(HasCommand(spy, QString::fromLatin1(cmd)), cmd);
  }
  QCOMPARE(spy.count(), 12);
}

void TestDiagnostics::collectEmitsGetStats() {
  DiagnosticsPanel panel(controller_);
  auto* collect =
      panel.findChild<QPushButton*>(QStringLiteral("diagCollectStats"));
  QVERIFY(collect != nullptr);
  QSignalSpy spy(&panel, &DiagnosticsPanel::commandRequested);
  QTest::mouseClick(collect, Qt::LeftButton);
  QCOMPARE(spy.count(), 1);
  QCOMPARE(spy.at(0).at(0).toString(), QStringLiteral("get_stats"));

  AppStateData state;
  state.statsSnapshotAtMs = QDateTime::currentMSecsSinceEpoch();
  panel.applyState(state);
  QVERIFY(TextOf(&panel, "diagSnapshotAt").contains(QStringLiteral("快照：")));
}

QTEST_MAIN(TestDiagnostics)
#include "tst_diagnostics.moc"
