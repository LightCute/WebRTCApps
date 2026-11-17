#include <QtTest>

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPushButton>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QTableWidget>
#include <QTextEdit>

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

struct SentCommand {
  QString cmd;
  QVariantMap params;
};

}  // namespace

class TestDiagnostics : public QObject {
  Q_OBJECT
 private slots:
  void init();
  void railSwitchesPages();
  void connectionPageShowsState();
  void connectionStatsRendered();
  void videoSnapshotAndStatsToggle();
  void audioSnapshotAndStatsToggle();
  void devicesTablesShowFullIdsAvailabilityAndCapabilities();
  void rawJsonAndSnapshot();
  void refreshAllEmitsQueries();
  void renderAndKeyframe();
  void collectButtonsEmitGetStats();

 private:
  StatsController* controller_ = nullptr;
  QVector<SentCommand> sent_;
};

void TestDiagnostics::init() {
  controller_ = new StatsController(this);
  sent_.clear();
  controller_->setSender([this](const QString& cmd, const QVariantMap& params) {
    sent_.append({cmd, params});
    return true;
  });
}

void TestDiagnostics::railSwitchesPages() {
  DiagnosticsPanel panel(controller_);
  auto* stack = panel.findChild<QStackedWidget*>(QStringLiteral("diagStack"));
  auto* video = panel.findChild<DiagRailCard*>(QStringLiteral("railVideo"));
  QVERIFY(stack != nullptr);
  QVERIFY(video != nullptr);
  QCOMPARE(stack->currentIndex(), 0);

  QTest::mouseClick(video, Qt::LeftButton);
  QCOMPARE(stack->currentIndex(), 2);
  auto* title = panel.findChild<QLabel*>(QStringLiteral("diagPageTitle"));
  QVERIFY(title != nullptr);
  QCOMPARE(title->text(), QStringLiteral("视频"));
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
  state.iceMode = QStringLiteral("host");
  state.iceStun = QStringLiteral("stun:stun.l.google.com:19302");
  state.iceTurnUser = QStringLiteral("test");
  panel.applyState(state);

  QCOMPARE(TextOf(&panel, "diagSignedIn"), QStringLiteral("是"));
  QCOMPARE(TextOf(&panel, "diagMyId"), QStringLiteral("2"));
  QCOMPARE(TextOf(&panel, "diagName"), QStringLiteral("robot01"));
  QCOMPARE(TextOf(&panel, "diagPeerId"), QStringLiteral("1"));
  QCOMPARE(TextOf(&panel, "diagCallState"), QStringLiteral("通话中"));
  QCOMPARE(TextOf(&panel, "diagDcState"), QStringLiteral("open"));
  QCOMPARE(TextOf(&panel, "diagIceMode"), QStringLiteral("host"));
}

void TestDiagnostics::connectionStatsRendered() {
  DiagnosticsPanel panel(controller_);
  AppStateData state;
  state.connStats = Json(R"({"candidate_pair":{"state":"succeeded",
      "current_round_trip_time":24.5,
      "local_candidate":{"ip":"192.168.1.151","port":50000,
                         "protocol":"udp","candidate_type":"host"},
      "remote_candidate":{"ip":"10.0.0.2","port":60000,
                          "protocol":"udp","candidate_type":"srflx"}},
      "transport":{"dtls_state":"connected","ice_state":"connected",
                   "ice_role":"controlling","packets_received":900,
                   "packets_sent":800},
      "data_channel":{"state":"open","messages_received":3,
                      "bytes_received":30,"messages_sent":2,"bytes_sent":20},
      "inbound_rtp":[{}],"outbound_rtp":[{}],"remote_inbound_rtp":[]})");
  panel.applyState(state);
  const QString text = TextOf(&panel, "diagStatsInfo");
  QVERIFY(text.contains(QStringLiteral("192.168.1.151")));
  QVERIFY(text.contains(QStringLiteral("24.5")));
  QVERIFY(text.contains(QStringLiteral("dtls=connected")));
}

void TestDiagnostics::videoSnapshotAndStatsToggle() {
  DiagnosticsPanel panel(controller_);
  AppStateData state;
  state.statsSnapshotAtMs = QDateTime::currentMSecsSinceEpoch();
  state.videoInbound.present = true;
  state.videoInbound.codec = QStringLiteral("VP8");
  state.videoInbound.width = 1280;
  state.videoInbound.height = 720;
  state.videoInbound.fps = 30;
  state.videoInbound.framesDecoded = 870;
  state.videoInbound.framesDropped = 2;
  state.videoInbound.packetsReceived = 900;
  state.videoOutbound.present = true;
  state.videoOutbound.codec = QStringLiteral("VP8");
  state.videoOutbound.targetBitrateBps = 1500000;
  state.videoOutbound.packetsSent = 900;
  state.videoRemote.present = true;
  state.videoRemote.rttMs = 26;
  state.videoRemote.fractionLost = 0.01;
  panel.applyState(state);

  QVERIFY(TextOf(&panel, "diagSnapshotIn").contains(QStringLiteral("解码 870")));
  QVERIFY(TextOf(&panel, "diagSnapshotOut").contains(QStringLiteral("目标")));
  QVERIFY(TextOf(&panel, "diagSnapshotRemote").contains(QStringLiteral("26")));
  QVERIFY(TextOf(&panel, "diagSnapshotAt").contains(QStringLiteral("采集于")));

  auto* toggle =
      panel.findChild<QCheckBox*>(QStringLiteral("diagVideoStatsToggle"));
  QVERIFY(toggle != nullptr);
  toggle->setChecked(true);
  QVERIFY(!sent_.isEmpty());
  QCOMPARE(sent_.last().cmd, QStringLiteral("set_video_stats"));
  QCOMPARE(sent_.last().params.value("enabled").toBool(), true);
  QCOMPARE(TextOf(&panel, "diagVideoStatsStatus"),
           QStringLiteral("等待通话中"));

  state.inCall = true;
  state.videoEnabled = true;
  panel.applyState(state);
  QCOMPARE(TextOf(&panel, "diagVideoStatsStatus"),
           QStringLiteral("等待首个样本"));

  controller_->OnEvent(Json(R"({"event":"video_stats","fps":29})"));
  state.videoStats.fps = 29;
  state.videoStatsSeq = 1;
  panel.applyState(state);
  QVERIFY(TextOf(&panel, "diagVideoStatsStatus").contains(QStringLiteral("收集中")));
  QCOMPARE(TextOf(&panel, "diagVideoFps"), QStringLiteral("29"));

  toggle->setChecked(false);
  QCOMPARE(sent_.last().cmd, QStringLiteral("set_video_stats"));
  QCOMPARE(sent_.last().params.value("enabled").toBool(), false);
}

void TestDiagnostics::audioSnapshotAndStatsToggle() {
  DiagnosticsPanel panel(controller_);
  AppStateData state;
  state.statsSnapshotAtMs = QDateTime::currentMSecsSinceEpoch();
  state.audioInbound.present = true;
  state.audioInbound.codec = QStringLiteral("opus");
  state.audioInbound.packetsReceived = 500;
  state.audioInbound.audioLevel = 0.42;
  state.audioOutbound.present = true;
  state.audioOutbound.codec = QStringLiteral("opus");
  state.audioOutbound.targetBitrateBps = 32000;
  state.audioRemote.present = true;
  state.audioRemote.rttMs = 24;
  panel.applyState(state);

  QVERIFY(TextOf(&panel, "diagAudioSnapshotIn").contains(QStringLiteral("level 0.42")));
  QVERIFY(TextOf(&panel, "diagAudioSnapshotOut").contains(QStringLiteral("opus")));
  QVERIFY(TextOf(&panel, "diagAudioSnapshotRemote").contains(QStringLiteral("24")));

  auto* toggle =
      panel.findChild<QCheckBox*>(QStringLiteral("diagAudioStatsToggle"));
  QVERIFY(toggle != nullptr);
  toggle->setChecked(true);
  QCOMPARE(sent_.last().cmd, QStringLiteral("set_audio_stats"));
  QCOMPARE(sent_.last().params.value("enabled").toBool(), true);
  QCOMPARE(TextOf(&panel, "diagAudioStatsStatus"),
           QStringLiteral("等待通话中"));
}

void TestDiagnostics::devicesTablesShowFullIdsAvailabilityAndCapabilities() {
  DiagnosticsPanel panel(controller_);
  AppStateData state;
  VideoDeviceInfo video;
  video.id = QStringLiteral("v4l2:usb-0000:00:14.0-11.2");
  video.name = QStringLiteral("USB Camera");
  state.videoDevices.append(video);
  state.capabilitiesDeviceId = video.id;
  state.capabilities.append({QStringLiteral("MJPG"), 1280, 720, 30, true});
  state.capabilities.append({QStringLiteral("YUYV"), 640, 480, 30, false});

  AudioDeviceInfo in;
  in.id = QStringLiteral("alsa_input.usb-Jieli_1234-00.mono");
  in.name = QStringLiteral("USB MIC Mono");
  in.availability = QStringLiteral("unknown");
  in.available = true;
  state.audioInDevices.append(in);
  AudioDeviceInfo out;
  out.id = QStringLiteral("alsa_output.hdmi");
  out.name = QStringLiteral("HDMI");
  out.availability = QStringLiteral("yes");
  out.available = true;
  out.isDefault = true;
  state.audioOutDevices.append(out);
  panel.applyState(state);

  auto* video_table =
      panel.findChild<QTableWidget*>(QStringLiteral("diagVideoTable"));
  auto* caps_table =
      panel.findChild<QTableWidget*>(QStringLiteral("diagCapabilitiesTable"));
  auto* in_table =
      panel.findChild<QTableWidget*>(QStringLiteral("diagAudioInTable"));
  auto* out_table =
      panel.findChild<QTableWidget*>(QStringLiteral("diagAudioOutTable"));
  QVERIFY(video_table && caps_table && in_table && out_table);
  QCOMPARE(video_table->item(0, 1)->text(),
           QStringLiteral("v4l2:usb-0000:00:14.0-11.2"));
  QCOMPARE(caps_table->rowCount(), 2);
  QCOMPARE(caps_table->item(0, 3)->text(), QStringLiteral("是"));
  QCOMPARE(in_table->item(0, 2)->text(), QStringLiteral("未知"));
  QCOMPARE(out_table->item(0, 3)->text(), QStringLiteral("是"));
}

void TestDiagnostics::rawJsonAndSnapshot() {
  DiagnosticsPanel panel(controller_);
  AppStateData state;
  state.connStats = Json(R"({"candidate_pair":{"state":"succeeded"}})");
  panel.applyState(state);
  auto* conn = panel.findChild<QTextEdit*>(QStringLiteral("diagConnJson"));
  QVERIFY(conn != nullptr);
  QVERIFY(conn->toPlainText().contains(QStringLiteral("candidate_pair")));

  panel.setSnapshot(Json(R"({"video":{"enabled":true}})"));
  auto* snapshot =
      panel.findChild<QTextEdit*>(QStringLiteral("diagSnapshotJson"));
  QVERIFY(snapshot != nullptr);
  QVERIFY(snapshot->toPlainText().contains(QStringLiteral("enabled")));
}

void TestDiagnostics::refreshAllEmitsQueries() {
  DiagnosticsPanel panel(controller_);
  auto* refresh =
      panel.findChild<QPushButton*>(QStringLiteral("diagRefreshAll"));
  QVERIFY(refresh != nullptr);
  QSignalSpy spy(&panel, &DiagnosticsPanel::commandRequested);
  QTest::mouseClick(refresh, Qt::LeftButton);
  QVERIFY(HasCommand(spy, QStringLiteral("peer_connection_status")));
  QVERIFY(HasCommand(spy, QStringLiteral("get_ice_config")));
  QVERIFY(HasCommand(spy, QStringLiteral("get_video_status")));
  QVERIFY(HasCommand(spy, QStringLiteral("get_audio_config")));
  QCOMPARE(spy.count(), 8);
}

void TestDiagnostics::renderAndKeyframe() {
  DiagnosticsPanel panel(controller_);
  AppStateData state;
  state.remoteRender.present = true;
  state.remoteRender.name = QStringLiteral("/wc_video_remote_a");
  state.remoteRender.format = QStringLiteral("I420");
  state.remoteRender.width = 1280;
  state.remoteRender.height = 720;
  state.remoteRender.slotCount = 8;
  state.remoteRender.ready = true;
  state.keyframeResult = QStringLiteral("success");
  panel.applyState(state);

  QVERIFY(TextOf(&panel, "diagRenderInfo").contains(
      QStringLiteral("/wc_video_remote_a")));
  QVERIFY(TextOf(&panel, "diagKeyframeInfo").contains(QStringLiteral("success")));

  QSignalSpy spy(&panel, &DiagnosticsPanel::commandRequested);
  auto* render =
      panel.findChild<QPushButton*>(QStringLiteral("diagRenderRefresh"));
  auto* keyframe = panel.findChild<QPushButton*>(QStringLiteral("diagKeyframe"));
  QVERIFY(render && keyframe);
  QTest::mouseClick(render, Qt::LeftButton);
  QTest::mouseClick(keyframe, Qt::LeftButton);
  QVERIFY(HasCommand(spy, QStringLiteral("get_video_render")));
  QVERIFY(HasCommand(spy, QStringLiteral("request_keyframe")));
}

void TestDiagnostics::collectButtonsEmitGetStats() {
  DiagnosticsPanel panel(controller_);
  QSignalSpy spy(&panel, &DiagnosticsPanel::commandRequested);
  auto* video =
      panel.findChild<QPushButton*>(QStringLiteral("diagVideoCollect"));
  auto* audio =
      panel.findChild<QPushButton*>(QStringLiteral("diagAudioCollect"));
  QVERIFY(video && audio);
  QTest::mouseClick(video, Qt::LeftButton);
  QTest::mouseClick(audio, Qt::LeftButton);
  QCOMPARE(spy.count(), 2);
  QCOMPARE(spy.at(0).at(0).toString(), QStringLiteral("get_stats"));
  QCOMPARE(spy.at(1).at(0).toString(), QStringLiteral("get_stats"));
}

QTEST_MAIN(TestDiagnostics)
#include "tst_diagnostics.moc"
