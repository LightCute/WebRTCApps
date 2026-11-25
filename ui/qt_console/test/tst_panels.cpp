#include <QtTest>

#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSignalSpy>
#include <QSlider>
#include <QSpinBox>

#include "app_state.h"
#include "panels/audio_panel.h"
#include "panels/connection_panel.h"
#include "panels/remote_devices_panel.h"
#include "panels/video_panel.h"
#include "session_bar.h"

namespace {

AppStateData IdlePeerState() {
  AppStateData state;
  state.socketConnected = true;
  state.signedIn = true;
  state.myId = 1;
  PeerInfo peer;
  peer.id = 2;
  peer.name = QStringLiteral("alice");
  peer.state = QStringLiteral("idle");
  state.roster.append(peer);
  return state;
}

}  // namespace

class TestPanels : public QObject {
  Q_OBJECT
 private slots:
  void sessionBarOnlyLinkControls();
  void connectionDotReflectsSocket();
  void connectionPanelInitialEnablement();
  void connectionPanelRegisterWaitsForStatus();
  void connectionPanelRegisterAfterConnect();
  void connectionPanelCallEmitsSelectedPeer();
  void connectionPanelCallDisabledWithBusyPeer();
  void connectionPanelHangupWhenInCall();
  void connectionPanelIceModeEmitsSetOrSwitch();
  void connectionPanelLogoutEmits();
  void connectionPanelSyncingDisablesControls();
  void connectionPanelCallUnknownWhenSocketLost();
  void connectionPanelLinkBanner();

  void videoToggleEmitsOnOff();
  void videoProfileEmitsValues();
  void videoParamsDisabledWhenOff();
  void videoCaptureSelectsProfile();
  void videoInCallOnlyControls();
  void videoDeviceChangeRequestsCapabilities();
  void videoPanelShowsCaptureFormatAndDevice();
  void videoPanelShowsRenderMetadata();
  void videoPanelAllowsLowBitrate();
  void videoPanelRenderToggles();
  void videoStatusShowsProfileWhenOff();
  void videoStatusFollowsProfileChange();

  void audioToggleEmits();
  void audioMuteEmits();
  void audioAecEmits();
  void audioVolumeDebounced();
  void audioDeviceCombosIncludeDefault();
  void audioPanelShowsDeviceAndRuntimeParams();
  void audioPanelMicMuteEmits();
  void audioPanelVolumeDisabledWhenUnavailable();
  void audioPanelAdmWarning();
  void audioPanelHasNoRefreshButton();
  void connectionPanelDcSendRequiresOpen();
  void remotePanelGating();
  void remotePanelPopulatesDevices();
  void remotePanelDeviceChangeRequestsCaps();
  void remotePanelApplyProfile();
  void remotePanelToggleSendsOnOff();
  void remotePanelRefreshSendsQueries();
  void remotePanelExtendedControls();
  void robotPanelControls();
  void remotePanelSelectsCurrentDeviceAndProfile();
};

void TestPanels::sessionBarOnlyLinkControls() {
  SessionBar bar;
  auto* connect = bar.findChild<QPushButton*>(QStringLiteral("connectButton"));
  auto* socket = bar.findChild<QLineEdit*>(QStringLiteral("socketEdit"));
  auto* dot = bar.findChild<QLabel*>(QStringLiteral("connectionDot"));
  QVERIFY(connect && socket && dot);
  QVERIFY(connect->isEnabled());
  // 业务控件全部搬到连接页，顶栏只剩 socket 与状态。
  QVERIFY(bar.findChild<QPushButton*>(QStringLiteral("registerButton")) ==
          nullptr);
  QVERIFY(bar.findChild<QPushButton*>(QStringLiteral("callButton")) ==
          nullptr);
  QVERIFY(bar.findChild<QComboBox*>(QStringLiteral("rosterCombo")) == nullptr);
  QVERIFY(bar.findChild<QLineEdit*>(QStringLiteral("serverEdit")) == nullptr);
  QVERIFY(bar.findChild<QLineEdit*>(QStringLiteral("nameEdit")) == nullptr);
}

void TestPanels::connectionDotReflectsSocket() {
  SessionBar bar;
  auto* dot = bar.findChild<QLabel*>(QStringLiteral("connectionDot"));
  QVERIFY(dot != nullptr);
  QVERIFY(dot->styleSheet().contains(QStringLiteral("#F85149")));

  AppStateData state;
  state.socketConnected = true;
  bar.applyState(state);
  QVERIFY(dot->styleSheet().contains(QStringLiteral("#3FB950")));

  state.socketConnected = false;
  bar.applyState(state);
  QVERIFY(dot->styleSheet().contains(QStringLiteral("#F85149")));
}

void TestPanels::connectionPanelInitialEnablement() {
  ConnectionPanel panel;
  auto* reg = panel.findChild<QPushButton*>(QStringLiteral("registerButton"));
  auto* logout =
      panel.findChild<QPushButton*>(QStringLiteral("logoutButton"));
  auto* call = panel.findChild<QPushButton*>(QStringLiteral("callButton"));
  auto* hangup = panel.findChild<QPushButton*>(QStringLiteral("hangupButton"));
  auto* ice = panel.findChild<QPushButton*>(QStringLiteral("iceApply"));
  QVERIFY(reg && logout && call && hangup && ice);
  QVERIFY(!reg->isEnabled());
  QVERIFY(!logout->isEnabled());
  QVERIFY(!call->isEnabled());
  QVERIFY(!hangup->isEnabled());
  QVERIFY(!ice->isEnabled());
  // 原“查看连接统计”按钮已移除。
  QVERIFY(panel.findChild<QPushButton*>(QStringLiteral("statsButton")) ==
          nullptr);
}

void TestPanels::connectionPanelRegisterWaitsForStatus() {
  ConnectionPanel panel;
  AppStateData state;
  state.socketConnected = true;
  state.statusReceived = false;
  panel.applyState(state);
  auto* reg = panel.findChild<QPushButton*>(QStringLiteral("registerButton"));
  QVERIFY(reg != nullptr);
  QVERIFY(!reg->isEnabled());
}

void TestPanels::connectionPanelRegisterAfterConnect() {
  ConnectionPanel panel;
  AppStateData state;
  state.socketConnected = true;
  state.statusReceived = true;
  panel.applyState(state);
  auto* reg = panel.findChild<QPushButton*>(QStringLiteral("registerButton"));
  auto* call = panel.findChild<QPushButton*>(QStringLiteral("callButton"));
  auto* server = panel.findChild<QLineEdit*>(QStringLiteral("serverEdit"));
  QVERIFY(reg->isEnabled());
  QVERIFY(!call->isEnabled());
  QVERIFY(server->isEnabled());
}

void TestPanels::connectionPanelCallEmitsSelectedPeer() {
  ConnectionPanel panel;
  panel.applyState(IdlePeerState());
  auto* list = panel.findChild<QListWidget*>(QStringLiteral("rosterList"));
  auto* call = panel.findChild<QPushButton*>(QStringLiteral("callButton"));
  QVERIFY(list && call);
  list->setCurrentRow(0);
  QVERIFY(call->isEnabled());

  QSignalSpy spy(&panel, &ConnectionPanel::commandRequested);
  QTest::mouseClick(call, Qt::LeftButton);
  QCOMPARE(spy.count(), 1);
  QCOMPARE(spy.at(0).at(0).toString(), QStringLiteral("call"));
  const QVariantMap params = spy.at(0).at(1).value<QVariantMap>();
  QCOMPARE(params.value("peer_id").toInt(), 2);
}

void TestPanels::connectionPanelCallDisabledWithBusyPeer() {
  ConnectionPanel panel;
  AppStateData state = IdlePeerState();
  state.roster[0].state = "busy";
  panel.applyState(state);
  auto* call = panel.findChild<QPushButton*>(QStringLiteral("callButton"));
  QVERIFY(!call->isEnabled());
}

void TestPanels::connectionPanelHangupWhenInCall() {
  ConnectionPanel panel;
  AppStateData state = IdlePeerState();
  state.inCall = true;
  state.peerId = 2;
  panel.applyState(state);
  auto* call = panel.findChild<QPushButton*>(QStringLiteral("callButton"));
  auto* hangup = panel.findChild<QPushButton*>(QStringLiteral("hangupButton"));
  QVERIFY(!call->isEnabled());
  QVERIFY(hangup->isEnabled());
  QSignalSpy spy(&panel, &ConnectionPanel::commandRequested);
  QTest::mouseClick(hangup, Qt::LeftButton);
  QCOMPARE(spy.count(), 1);
  QCOMPARE(spy.at(0).at(0).toString(), QStringLiteral("leave"));
}

void TestPanels::connectionPanelIceModeEmitsSetOrSwitch() {
  ConnectionPanel panel;
  panel.applyState(IdlePeerState());
  auto* apply = panel.findChild<QPushButton*>(QStringLiteral("iceApply"));
  QVERIFY(apply);
  QVERIFY(apply->text().contains(QStringLiteral("下次呼叫")));
  QSignalSpy spy(&panel, &ConnectionPanel::commandRequested);
  QTest::mouseClick(apply, Qt::LeftButton);
  QCOMPARE(spy.count(), 1);
  QCOMPARE(spy.at(0).at(0).toString(),
           QStringLiteral("set_ice_transports"));

  AppStateData in_call = IdlePeerState();
  in_call.inCall = true;
  in_call.peerId = 2;
  panel.applyState(in_call);
  QVERIFY(apply->text().contains(QStringLiteral("立即切换")));
  QTest::mouseClick(apply, Qt::LeftButton);
  QCOMPARE(spy.count(), 2);
  QCOMPARE(spy.at(1).at(0).toString(), QStringLiteral("switch_ice"));
}

void TestPanels::connectionPanelLogoutEmits() {
  ConnectionPanel panel;
  panel.applyState(IdlePeerState());
  auto* logout =
      panel.findChild<QPushButton*>(QStringLiteral("logoutButton"));
  auto* reg = panel.findChild<QPushButton*>(QStringLiteral("registerButton"));
  QVERIFY(logout->isEnabled());
  QVERIFY(!reg->isEnabled());
  QSignalSpy spy(&panel, &ConnectionPanel::commandRequested);
  QTest::mouseClick(logout, Qt::LeftButton);
  QCOMPARE(spy.count(), 1);
  QCOMPARE(spy.at(0).at(0).toString(), QStringLiteral("signal_disconnect"));
}

void TestPanels::connectionPanelSyncingDisablesControls() {
  ConnectionPanel panel;
  AppStateData state = IdlePeerState();
  state.backendLink = QStringLiteral("syncing");
  panel.applyState(state);
  auto* call = panel.findChild<QPushButton*>(QStringLiteral("callButton"));
  auto* logout =
      panel.findChild<QPushButton*>(QStringLiteral("logoutButton"));
  auto* refresh =
      panel.findChild<QPushButton*>(QStringLiteral("refreshButton"));
  auto* ice = panel.findChild<QPushButton*>(QStringLiteral("iceApply"));
  auto* status = panel.findChild<QLabel*>(QStringLiteral("callStatus"));
  QVERIFY(!call->isEnabled());
  QVERIFY(!logout->isEnabled());
  QVERIFY(!refresh->isEnabled());
  QVERIFY(!ice->isEnabled());
  QVERIFY(status->text().contains(QStringLiteral("同步")));
}

void TestPanels::connectionPanelCallUnknownWhenSocketLost() {
  ConnectionPanel panel;
  AppStateData state = IdlePeerState();
  state.socketConnected = false;
  state.inCall = true;
  state.callUnknown = true;
  state.peerId = 2;
  panel.applyState(state);
  auto* status = panel.findChild<QLabel*>(QStringLiteral("callStatus"));
  auto* hangup = panel.findChild<QPushButton*>(QStringLiteral("hangupButton"));
  QVERIFY(status->text().contains(QStringLiteral("通话状态未知")));
  QVERIFY(!hangup->isEnabled());
}

void TestPanels::connectionPanelLinkBanner() {
  ConnectionPanel panel;
  AppStateData state;
  state.backendLink = QStringLiteral("retrying");
  state.reconnectAttempt = 2;
  state.reconnectInMs = 1500;
  panel.applyState(state);
  auto* banner = panel.findChild<QLabel*>(QStringLiteral("linkBanner"));
  auto* now =
      panel.findChild<QPushButton*>(QStringLiteral("reconnectNowButton"));
  QVERIFY(banner && now);
  QVERIFY(!banner->isHidden());
  QVERIFY(banner->text().contains(QStringLiteral("第 2 次")));
  QVERIFY(banner->text().contains(QStringLiteral("2s")));
  QVERIFY(!now->isHidden());

  state.backendLink = QStringLiteral("syncing");
  panel.applyState(state);
  QVERIFY(banner->text().contains(QStringLiteral("同步")));
  QVERIFY(now->isHidden());

  state.backendLink = QStringLiteral("connected");
  panel.applyState(state);
  QVERIFY(banner->isHidden());
}

void TestPanels::videoToggleEmitsOnOff() {
  VideoPanel panel;
  AppStateData state;
  state.socketConnected = true;
  state.videoEnabled = false;
  panel.applyState(state);
  auto* toggle = panel.findChild<QPushButton*>(QStringLiteral("videoToggle"));
  QVERIFY(toggle != nullptr);
  QVERIFY(toggle->isEnabled());

  QSignalSpy spy(&panel, &VideoPanel::commandRequested);
  QTest::mouseClick(toggle, Qt::LeftButton);
  QCOMPARE(spy.count(), 1);
  QCOMPARE(spy.at(0).at(0).toString(), QStringLiteral("video_on"));

  state.videoEnabled = true;
  panel.applyState(state);
  QTest::mouseClick(toggle, Qt::LeftButton);
  QCOMPARE(spy.count(), 2);
  QCOMPARE(spy.at(1).at(0).toString(), QStringLiteral("video_off"));
}

void TestPanels::videoProfileEmitsValues() {
  VideoPanel panel;
  AppStateData state;
  state.socketConnected = true;
  state.videoEnabled = true;
  state.capabilitiesDeviceId = QStringLiteral("synthetic");
  state.videoProfiles.append({1280, 720, 30});
  state.videoProfiles.append({640, 480, 30});
  panel.applyState(state);

  auto* combo = panel.findChild<QComboBox*>(QStringLiteral("profileCombo"));
  auto* apply = panel.findChild<QPushButton*>(QStringLiteral("profileApply"));
  QVERIFY(combo && apply);
  QCOMPARE(combo->count(), 2);
  combo->setCurrentIndex(1);

  QSignalSpy spy(&panel, &VideoPanel::commandRequested);
  QTest::mouseClick(apply, Qt::LeftButton);
  QCOMPARE(spy.count(), 1);
  QCOMPARE(spy.at(0).at(0).toString(), QStringLiteral("set_video_profile"));
  const QVariantMap params = spy.at(0).at(1).value<QVariantMap>();
  QCOMPARE(params.value("width").toInt(), 640);
  QCOMPARE(params.value("height").toInt(), 480);
  QCOMPARE(params.value("fps").toInt(), 30);
}

void TestPanels::videoParamsDisabledWhenOff() {
  VideoPanel panel;
  AppStateData state;
  state.socketConnected = true;
  state.videoEnabled = false;
  state.capabilitiesDeviceId = QStringLiteral("synthetic");
  state.videoProfiles.append({640, 480, 30});
  panel.applyState(state);
  auto* bitrate = panel.findChild<QPushButton*>(QStringLiteral("bitrateApply"));
  auto* profile = panel.findChild<QPushButton*>(QStringLiteral("profileApply"));
  QVERIFY(bitrate && profile);
  QVERIFY(!bitrate->isEnabled());
  // 档位在后端支持空闲设置，仅要求 socket 已连接。
  QVERIFY(profile->isEnabled());
}

void TestPanels::videoCaptureSelectsProfile() {
  VideoPanel panel;
  AppStateData state;
  state.socketConnected = true;
  state.videoEnabled = true;
  state.captureWidth = 1280;
  state.captureHeight = 720;
  state.captureFps = 30;
  state.encodeFps = 25;
  state.bitrateKbps = 1500;
  state.capabilitiesDeviceId = QStringLiteral("synthetic");
  state.videoProfiles.append({640, 480, 30});
  state.videoProfiles.append({1280, 720, 30});
  panel.applyState(state);

  auto* combo = panel.findChild<QComboBox*>(QStringLiteral("profileCombo"));
  auto* enc = panel.findChild<QSpinBox*>(QStringLiteral("framerateSpin"));
  auto* bitrate = panel.findChild<QSpinBox*>(QStringLiteral("bitrateSpin"));
  QVERIFY(combo && enc && bitrate);
  QCOMPARE(combo->currentIndex(), 1);
  QVERIFY(combo->currentText().contains(QStringLiteral("1280")));
  QCOMPARE(enc->value(), 25);
  QCOMPARE(bitrate->value(), 1500);
}

void TestPanels::videoDeviceChangeRequestsCapabilities() {
  VideoPanel panel;
  AppStateData state;
  state.socketConnected = true;
  state.videoEnabled = true;
  VideoDeviceInfo dev;
  dev.id = QStringLiteral("synthetic");
  dev.name = QStringLiteral("Synthetic");
  state.videoDevices.append(dev);
  VideoDeviceInfo cam;
  cam.id = QStringLiteral("v4l2:cam2");
  cam.name = QStringLiteral("Camera 2");
  state.videoDevices.append(cam);
  panel.applyState(state);

  auto* combo = panel.findChild<QComboBox*>(QStringLiteral("videoDeviceCombo"));
  QVERIFY(combo != nullptr);
  QSignalSpy spy(&panel, &VideoPanel::commandRequested);
  combo->setCurrentIndex(1);
  bool saw_caps = false;
  for (int i = 0; i < spy.count(); ++i) {
    if (spy.at(i).at(0).toString() ==
        QStringLiteral("get_video_device_capabilities")) {
      saw_caps = true;
      QCOMPARE(spy.at(i).at(1).value<QVariantMap>().value("id").toString(),
               QStringLiteral("v4l2:cam2"));
    }
  }
  QVERIFY(saw_caps);
}

void TestPanels::videoPanelShowsCaptureFormatAndDevice() {
  VideoPanel panel;
  AppStateData state;
  state.socketConnected = true;
  state.videoEnabled = true;
  state.videoDeviceId = QStringLiteral("v4l2:/dev/video0");
  state.videoDeviceName = QStringLiteral("USB Camera");
  state.videoDeviceSynthetic = false;
  state.captureWidth = 1280;
  state.captureHeight = 720;
  state.captureFps = 30;
  state.captureFormat = QStringLiteral("MJPG");
  state.encodeWidth = 640;
  state.encodeHeight = 480;
  state.encodeFps = 25;
  state.bitrateKbps = 1500;
  panel.applyState(state);

  auto* status = panel.findChild<QLabel*>(QStringLiteral("videoStatus"));
  QVERIFY(status != nullptr);
  QVERIFY(status->text().contains(QStringLiteral("USB Camera")));
  QVERIFY(status->text().contains(QStringLiteral("档位 1280×720@30")));
  QVERIFY(status->text().contains(QStringLiteral("MJPG")));
  // 编码参数不在状态行里（避免未随采集变化的编码分辨率造成误解）。
  QVERIFY(!status->text().contains(QStringLiteral("1500kbps")));

  auto* device =
      panel.findChild<QLabel*>(QStringLiteral("videoDeviceInfo"));
  QVERIFY(device != nullptr);
  QVERIFY(device->text().contains(QStringLiteral("USB Camera")));
  QVERIFY(device->text().contains(QStringLiteral("v4l2:/dev/video0")));
  QVERIFY(device->text().contains(QStringLiteral("真实设备")));

  // 周期统计值与手动刷新按钮不再出现在视频页。
  QVERIFY(panel.findChild<QLabel*>(QStringLiteral("videoStatsInfo")) ==
          nullptr);
  QVERIFY(panel.findChild<QPushButton*>(QStringLiteral("renderRefresh")) ==
          nullptr);
}

void TestPanels::videoPanelShowsRenderMetadata() {
  VideoPanel panel;
  AppStateData state;
  state.socketConnected = true;
  state.localRender.present = true;
  state.localRender.name = QStringLiteral("/wc_video_local_x");
  state.localRender.format = QStringLiteral("I420");
  state.localRender.width = 640;
  state.localRender.height = 480;
  state.localRender.slotSize = 4194304;
  state.localRender.slotCount = 8;
  state.localRender.ready = true;
  panel.applyState(state);

  auto* render = panel.findChild<QLabel*>(QStringLiteral("renderInfo"));
  QVERIFY(render != nullptr);
  QVERIFY(render->text().contains(QStringLiteral("/wc_video_local_x")));
  QVERIFY(render->text().contains(QStringLiteral("I420")));
  QVERIFY(render->text().contains(QStringLiteral("640×480")));
  QVERIFY(render->text().contains(QStringLiteral("4.0MB")));
  QVERIFY(render->text().contains(QStringLiteral("× 8")));
  QVERIFY(render->text().contains(QStringLiteral("ready")));
  QVERIFY(render->text().contains(QStringLiteral("未接入")));
}

void TestPanels::videoPanelAllowsLowBitrate() {
  VideoPanel panel;
  AppStateData state;
  state.socketConnected = true;
  state.videoEnabled = true;
  state.inCall = true;
  state.bitrateKbps = 10;
  panel.applyState(state);

  auto* bitrate = panel.findChild<QSpinBox*>(QStringLiteral("bitrateSpin"));
  auto* apply = panel.findChild<QPushButton*>(QStringLiteral("bitrateApply"));
  QVERIFY(bitrate && apply);
  // 后端接受任意 >0 的码率，输入框不能把 10 夹成 50。
  QVERIFY(bitrate->minimum() <= 10);
  QCOMPARE(bitrate->value(), 10);

  QSignalSpy spy(&panel, &VideoPanel::commandRequested);
  QTest::mouseClick(apply, Qt::LeftButton);
  QCOMPARE(spy.count(), 1);
  QCOMPARE(spy.at(0).at(0).toString(), QStringLiteral("set_bitrate"));
  QCOMPARE(spy.at(0).at(1).value<QVariantMap>().value("kbps").toInt(), 10);
}

void TestPanels::videoPanelRenderToggles() {
  VideoPanel panel;
  AppStateData state;
  state.socketConnected = true;
  panel.applyState(state);

  auto* remote =
      panel.findChild<QCheckBox*>(QStringLiteral("renderRemoteCheck"));
  auto* local = panel.findChild<QCheckBox*>(QStringLiteral("renderLocalCheck"));
  QVERIFY(remote && local);
  QVERIFY(remote->isChecked());
  QVERIFY(local->isChecked());
  QVERIFY(remote->isEnabled());
  QVERIFY(local->isEnabled());

  QSignalSpy spy(&panel, &VideoPanel::remoteRenderToggled);
  remote->setChecked(false);
  QCOMPARE(spy.count(), 1);
  QCOMPARE(spy.at(0).at(0).toBool(), false);
  QVERIFY(local->isChecked());

  // 初始化回填不能触发信号。
  panel.setRemoteRenderEnabled(true);
  panel.setLocalRenderEnabled(false);
  QCOMPARE(spy.count(), 1);
  QVERIFY(remote->isChecked());
  QVERIFY(!local->isChecked());

  state.socketConnected = false;
  panel.applyState(state);
  QVERIFY(!remote->isEnabled());
  QVERIFY(!local->isEnabled());
}

void TestPanels::videoStatusShowsProfileWhenOff() {
  VideoPanel panel;
  AppStateData state;
  state.socketConnected = true;
  state.videoEnabled = false;
  state.videoDeviceId = QStringLiteral("cam");
  state.videoDeviceName = QStringLiteral("USB Camera");
  state.captureWidth = 1280;
  state.captureHeight = 720;
  state.captureFps = 30;
  state.captureFormat = QStringLiteral("MJPG");
  panel.applyState(state);

  auto* status = panel.findChild<QLabel*>(QStringLiteral("videoStatus"));
  QVERIFY(status->text().contains(QStringLiteral("视频已关闭")));
  QVERIFY(status->text().contains(QStringLiteral("USB Camera")));
  QVERIFY(status->text().contains(QStringLiteral("档位 1280×720@30")));
  QVERIFY(status->text().contains(QStringLiteral("MJPG")));
}

void TestPanels::videoStatusFollowsProfileChange() {
  VideoPanel panel;
  AppStateData state;
  state.socketConnected = true;
  state.videoEnabled = true;
  state.captureWidth = 640;
  state.captureHeight = 480;
  state.captureFps = 30;
  panel.applyState(state);
  auto* status = panel.findChild<QLabel*>(QStringLiteral("videoStatus"));
  QVERIFY(status->text().contains(QStringLiteral("档位 640×480@30")));

  state.captureWidth = 1280;
  state.captureHeight = 720;
  panel.applyState(state);
  QVERIFY(status->text().contains(QStringLiteral("档位 1280×720@30")));
  QVERIFY(!status->text().contains(QStringLiteral("640×480")));
}

void TestPanels::audioToggleEmits() {
  AudioPanel panel;
  AppStateData state;
  state.socketConnected = true;
  state.audioEnabled = false;
  panel.applyState(state);
  auto* toggle = panel.findChild<QPushButton*>(QStringLiteral("audioToggle"));
  QVERIFY(toggle != nullptr);
  QSignalSpy spy(&panel, &AudioPanel::commandRequested);
  QTest::mouseClick(toggle, Qt::LeftButton);
  QCOMPARE(spy.count(), 1);
  QCOMPARE(spy.at(0).at(0).toString(), QStringLiteral("audio_on"));
}

void TestPanels::audioMuteEmits() {
  AudioPanel panel;
  AppStateData state;
  state.socketConnected = true;
  state.speakerMuted = false;
  panel.applyState(state);
  auto* mute = panel.findChild<QCheckBox*>(QStringLiteral("speakerMuteCheck"));
  QVERIFY(mute != nullptr);
  QSignalSpy spy(&panel, &AudioPanel::commandRequested);
  mute->setChecked(true);
  QCOMPARE(spy.count(), 1);
  QCOMPARE(spy.at(0).at(0).toString(), QStringLiteral("speaker_mute"));
  const QVariantMap params = spy.at(0).at(1).value<QVariantMap>();
  QCOMPARE(params.value("muted").toBool(), true);
}

void TestPanels::audioAecEmits() {
  AudioPanel panel;
  AppStateData state;
  state.socketConnected = true;
  state.aec = true;
  panel.applyState(state);
  auto* aec = panel.findChild<QCheckBox*>(QStringLiteral("aecCheck"));
  QVERIFY(aec != nullptr);
  QSignalSpy spy(&panel, &AudioPanel::commandRequested);
  aec->setChecked(false);
  QCOMPARE(spy.count(), 1);
  QCOMPARE(spy.at(0).at(0).toString(),
           QStringLiteral("set_audio_processing"));
  const QVariantMap params = spy.at(0).at(1).value<QVariantMap>();
  QCOMPARE(params.value("flag").toString(), QStringLiteral("aec"));
  QCOMPARE(params.value("enabled").toBool(), false);
}

void TestPanels::audioVolumeDebounced() {
  AudioPanel panel;
  AppStateData state;
  state.socketConnected = true;
  state.speakerVolume = 20;
  panel.applyState(state);
  auto* volume = panel.findChild<QSlider*>(QStringLiteral("volumeSlider"));
  QVERIFY(volume != nullptr);
  QSignalSpy spy(&panel, &AudioPanel::commandRequested);
  volume->setValue(80);
  QCOMPARE(spy.count(), 0);
  // 防抖期间来一个无关事件把 state 回写成旧音量：不能覆盖用户输入。
  panel.applyState(state);
  QCOMPARE(volume->value(), 80);
  QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 1000);
  QCOMPARE(spy.at(0).at(0).toString(),
           QStringLiteral("set_audio_config"));
  const QVariantMap params = spy.at(0).at(1).value<QVariantMap>();
  QCOMPARE(params.value("key").toString(), QStringLiteral("speaker_volume"));
  QCOMPARE(params.value("value").toString(), QStringLiteral("80"));
}

void TestPanels::audioDeviceCombosIncludeDefault() {
  AudioPanel panel;
  AppStateData state;
  state.socketConnected = true;
  AudioDeviceInfo in;
  in.id = "alsa_input.usb";
  in.name = "USB MIC";
  state.audioInDevices.append(in);
  AudioDeviceInfo out;
  out.id = "alsa_output.hdmi";
  out.name = "HDMI";
  state.audioOutDevices.append(out);
  panel.applyState(state);

  auto* input = panel.findChild<QComboBox*>(QStringLiteral("audioInCombo"));
  auto* output = panel.findChild<QComboBox*>(QStringLiteral("audioOutCombo"));
  QVERIFY(input && output);
  QCOMPARE(input->count(), 2);
  QCOMPARE(output->count(), 2);
  QCOMPARE(input->itemData(0).toString(), QString());
  QCOMPARE(output->itemData(0).toString(), QStringLiteral("default"));
}

void TestPanels::audioPanelShowsDeviceAndRuntimeParams() {
  AudioPanel panel;
  AppStateData state;
  state.socketConnected = true;
  state.audioEnabled = true;
  state.audioInId = QStringLiteral("alsa_input.usb");
  state.audioInName = QStringLiteral("USB MIC");
  state.audioOutId = QStringLiteral("alsa_output.hdmi");
  state.audioOutName = QStringLiteral("HDMI");
  AudioDeviceInfo in;
  in.id = QStringLiteral("alsa_input.usb");
  in.name = QStringLiteral("USB MIC");
  in.availability = QStringLiteral("yes");
  state.audioInDevices.append(in);
  AudioDeviceInfo out;
  out.id = QStringLiteral("alsa_output.hdmi");
  out.name = QStringLiteral("HDMI");
  out.availability = QStringLiteral("yes");
  out.isDefault = true;
  state.audioOutDevices.append(out);
  state.recordingSampleRate = 48000;
  state.playoutSampleRate = 44100;
  state.stereoRecording = true;
  state.stereoPlayout = false;
  panel.applyState(state);

  auto* in_info = panel.findChild<QLabel*>(QStringLiteral("audioInInfo"));
  auto* out_info = panel.findChild<QLabel*>(QStringLiteral("audioOutInfo"));
  auto* runtime = panel.findChild<QLabel*>(QStringLiteral("audioRuntime"));
  QVERIFY(in_info && out_info && runtime);
  QVERIFY(in_info->text().contains(QStringLiteral("USB MIC")));
  QVERIFY(in_info->text().contains(QStringLiteral("alsa_input.usb")));
  QVERIFY(in_info->text().contains(QStringLiteral("可用")));
  QVERIFY(out_info->text().contains(QStringLiteral("HDMI")));
  QVERIFY(out_info->text().contains(QStringLiteral("系统默认")));
  QVERIFY(runtime->text().contains(QStringLiteral("48000")));
  QVERIFY(runtime->text().contains(QStringLiteral("44100")));
  QVERIFY(runtime->text().contains(QStringLiteral("立体声开")));
  QVERIFY(runtime->text().contains(QStringLiteral("立体声关")));
}

void TestPanels::audioPanelMicMuteEmits() {
  AudioPanel panel;
  AppStateData state;
  state.socketConnected = true;
  state.micMuted = false;
  panel.applyState(state);
  auto* mute = panel.findChild<QCheckBox*>(QStringLiteral("micMuteCheck"));
  QVERIFY(mute != nullptr);
  QVERIFY(!mute->isChecked());
  QSignalSpy spy(&panel, &AudioPanel::commandRequested);
  mute->setChecked(true);
  QCOMPARE(spy.count(), 1);
  QCOMPARE(spy.at(0).at(0).toString(), QStringLiteral("set_audio_config"));
  const QVariantMap params = spy.at(0).at(1).value<QVariantMap>();
  QCOMPARE(params.value("key").toString(), QStringLiteral("mic_muted"));
  QCOMPARE(params.value("value").toString(), QStringLiteral("on"));

  state.micMuted = true;
  panel.applyState(state);
  QVERIFY(mute->isChecked());
}

void TestPanels::audioPanelVolumeDisabledWhenUnavailable() {
  AudioPanel panel;
  AppStateData state;
  state.socketConnected = true;
  state.speakerVolumeAvailable = false;
  panel.applyState(state);
  auto* volume = panel.findChild<QSlider*>(QStringLiteral("volumeSlider"));
  QVERIFY(volume != nullptr);
  QVERIFY(!volume->isEnabled());

  state.speakerVolumeAvailable = true;
  panel.applyState(state);
  QVERIFY(volume->isEnabled());
}

void TestPanels::audioPanelAdmWarning() {
  AudioPanel panel;
  AppStateData state;
  state.socketConnected = true;
  state.hasDeviceModule = false;
  panel.applyState(state);
  auto* warning = panel.findChild<QLabel*>(QStringLiteral("admWarning"));
  QVERIFY(warning != nullptr);
  QVERIFY(!warning->isHidden());
  QVERIFY(warning->text().contains(QStringLiteral("ADM")));

  state.hasDeviceModule = true;
  panel.applyState(state);
  QVERIFY(warning->isHidden());
}

void TestPanels::audioPanelHasNoRefreshButton() {
  AudioPanel panel;
  QVERIFY(panel.findChild<QPushButton*>(QStringLiteral("audioRefresh")) ==
          nullptr);
}

void TestPanels::videoInCallOnlyControls() {
  VideoPanel panel;
  AppStateData state;
  state.socketConnected = true;
  state.videoEnabled = true;
  state.inCall = false;
  panel.applyState(state);
  auto* bitrate = panel.findChild<QPushButton*>(QStringLiteral("bitrateApply"));
  auto* keyframe = panel.findChild<QPushButton*>(QStringLiteral("keyframeButton"));
  QVERIFY(bitrate && keyframe);
  QVERIFY(!bitrate->isEnabled());
  QVERIFY(!keyframe->isEnabled());

  state.inCall = true;
  panel.applyState(state);
  QVERIFY(bitrate->isEnabled());
  QVERIFY(keyframe->isEnabled());
}

void TestPanels::connectionPanelDcSendRequiresOpen() {
  ConnectionPanel panel;
  AppStateData state;
  state.socketConnected = true;
  state.signedIn = true;
  state.inCall = true;
  state.dcOpen = false;
  panel.applyState(state);
  auto* send = panel.findChild<QPushButton*>(QStringLiteral("dcSend"));
  QVERIFY(send != nullptr);
  QVERIFY(!send->isEnabled());

  state.dcOpen = true;
  panel.applyState(state);
  QVERIFY(send->isEnabled());
}


namespace {

AppStateData RemoteReadyState() {
  AppStateData state;
  state.inCall = true;
  state.dcOpen = true;
  state.remote.supportedKnown = true;
  state.remote.supported = true;
  state.remote.permitted = true;
  RemoteDeviceInfo first;
  first.id = QStringLiteral("synthetic");
  first.name = QStringLiteral("Synthetic");
  RemoteDeviceInfo second;
  second.id = QStringLiteral("v4l2:x");
  second.name = QStringLiteral("USB Camera");
  state.remote.videoDevices = {first, second};
  state.remote.status.videoDeviceId = QStringLiteral("synthetic");
  state.remote.status.videoDeviceName = QStringLiteral("Synthetic");
  state.remote.status.width = 640;
  state.remote.status.height = 480;
  state.remote.status.fps = 30;
  state.remote.capsById[QStringLiteral("synthetic")] = {
      {640, 480, 30}, {1280, 720, 60}};
  state.remote.profiles = state.remote.capsById.value(
      QStringLiteral("synthetic"));
  RemoteAudioDevice mic;
  mic.id = QStringLiteral("mic-1");
  mic.name = QStringLiteral("USB MIC");
  mic.availability = QStringLiteral("yes");
  state.remote.audioIn = {mic};
  state.remote.status.audioInId = QStringLiteral("mic-1");
  RemoteAudioDevice speaker;
  speaker.id = QStringLiteral("spk-1");
  speaker.name = QStringLiteral("Speaker");
  speaker.isDefault = true;
  state.remote.audioOut = {speaker};
  state.remote.status.audioOutId = QStringLiteral("spk-1");
  return state;
}

}  // namespace

void TestPanels::remotePanelGating() {
  RemoteDevicesPanel panel;
  AppStateData state;
  panel.applyState(state);
  auto* toggle =
      panel.findChild<QPushButton*>(QStringLiteral("remoteVideoToggle"));
  QVERIFY(toggle != nullptr);
  QVERIFY(!toggle->isEnabled());

  state = RemoteReadyState();
  state.dcOpen = false;
  panel.applyState(state);
  QVERIFY(!toggle->isEnabled());

  state.dcOpen = true;
  panel.applyState(state);
  QVERIFY(toggle->isEnabled());

  state.remote.permitted = false;
  panel.applyState(state);
  QVERIFY(!toggle->isEnabled());
}

void TestPanels::remotePanelPopulatesDevices() {
  RemoteDevicesPanel panel;
  panel.applyState(RemoteReadyState());
  auto* device =
      panel.findChild<QComboBox*>(QStringLiteral("remoteVideoDeviceCombo"));
  auto* profile =
      panel.findChild<QComboBox*>(QStringLiteral("remoteVideoProfileCombo"));
  auto* video_toggle =
      panel.findChild<QPushButton*>(QStringLiteral("remoteVideoToggle"));
  QVERIFY(device && profile && video_toggle);
  QCOMPARE(device->count(), 2);
  QCOMPARE(device->currentData().toString(), QStringLiteral("synthetic"));
  QCOMPARE(profile->count(), 2);
  QCOMPARE(video_toggle->text(), QStringLiteral("开启视频"));

  AppStateData state = RemoteReadyState();
  state.remote.status.videoEnabled = true;
  panel.applyState(state);
  QCOMPARE(video_toggle->text(), QStringLiteral("关闭视频"));
}

void TestPanels::remotePanelDeviceChangeRequestsCaps() {
  RemoteDevicesPanel panel;
  panel.applyState(RemoteReadyState());
  QSignalSpy spy(&panel, &RemoteDevicesPanel::remoteRequested);
  auto* device =
      panel.findChild<QComboBox*>(QStringLiteral("remoteVideoDeviceCombo"));
  device->setCurrentIndex(1);
  QCOMPARE(spy.count(), 2);
  QCOMPARE(spy.at(0).at(0).toString(), QStringLiteral("video.device"));
  QCOMPARE(spy.at(0).at(1).toMap().value("id").toString(),
           QStringLiteral("v4l2:x"));
  QCOMPARE(spy.at(1).at(0).toString(), QStringLiteral("video.caps"));
}

void TestPanels::remotePanelApplyProfile() {
  RemoteDevicesPanel panel;
  panel.applyState(RemoteReadyState());
  QSignalSpy spy(&panel, &RemoteDevicesPanel::remoteRequested);
  auto* profile =
      panel.findChild<QComboBox*>(QStringLiteral("remoteVideoProfileCombo"));
  auto* apply =
      panel.findChild<QPushButton*>(QStringLiteral("remoteVideoApply"));
  profile->setCurrentIndex(1);
  apply->click();
  QCOMPARE(spy.count(), 1);
  QCOMPARE(spy.at(0).at(0).toString(), QStringLiteral("video.profile"));
  const QVariantMap params = spy.at(0).at(1).toMap();
  QCOMPARE(params.value("width").toInt(), 1280);
  QCOMPARE(params.value("height").toInt(), 720);
  QCOMPARE(params.value("fps").toInt(), 60);
}

void TestPanels::remotePanelToggleSendsOnOff() {
  RemoteDevicesPanel panel;
  AppStateData state = RemoteReadyState();
  panel.applyState(state);
  QSignalSpy spy(&panel, &RemoteDevicesPanel::remoteRequested);
  auto* video_toggle =
      panel.findChild<QPushButton*>(QStringLiteral("remoteVideoToggle"));
  auto* audio_toggle =
      panel.findChild<QPushButton*>(QStringLiteral("remoteAudioToggle"));
  video_toggle->click();
  audio_toggle->click();
  QCOMPARE(spy.count(), 2);
  QCOMPARE(spy.at(0).at(0).toString(), QStringLiteral("video.on"));
  QCOMPARE(spy.at(1).at(0).toString(), QStringLiteral("audio.on"));

  state.remote.status.videoEnabled = true;
  state.remote.status.audioEnabled = true;
  panel.applyState(state);
  spy.clear();
  video_toggle->click();
  audio_toggle->click();
  QCOMPARE(spy.at(0).at(0).toString(), QStringLiteral("video.off"));
  QCOMPARE(spy.at(1).at(0).toString(), QStringLiteral("audio.off"));
}

void TestPanels::remotePanelRefreshSendsQueries() {
  RemoteDevicesPanel panel;
  panel.applyState(RemoteReadyState());
  QSignalSpy spy(&panel, &RemoteDevicesPanel::remoteRequested);
  auto* refresh =
      panel.findChild<QPushButton*>(QStringLiteral("remoteRefreshButton"));
  refresh->click();
  QCOMPARE(spy.count(), 2);
  QCOMPARE(spy.at(0).at(0).toString(), QStringLiteral("list"));
  QCOMPARE(spy.at(1).at(0).toString(), QStringLiteral("status"));
}


void TestPanels::remotePanelExtendedControls() {
  RemoteDevicesPanel panel;
  AppStateData state = RemoteReadyState();
  state.remote.status.bitrateKbps = 800;
  state.remote.status.encodeFps = 20;
  state.remote.status.degradation = QStringLiteral("balanced");
  state.remote.status.speakerVolume = 55;
  state.remote.status.speakerMuted = true;
  state.remote.status.micMuted = false;
  state.remote.status.speakerEnabled = false;
  state.remote.status.aec = false;
  state.remote.status.ns = true;
  state.remote.status.agc = false;
  panel.applyState(state);

  auto* bitrate = panel.findChild<QSpinBox*>(
      QStringLiteral("remoteBitrateSpin"));
  auto* fps = panel.findChild<QSpinBox*>(
      QStringLiteral("remoteFramerateSpin"));
  auto* volume = panel.findChild<QSlider*>(
      QStringLiteral("remoteVolumeSlider"));
  auto* mic_mute = panel.findChild<QCheckBox*>(
      QStringLiteral("remoteMicMuteCheck"));
  auto* power = panel.findChild<QCheckBox*>(
      QStringLiteral("remoteSpeakerPowerCheck"));
  auto* aec = panel.findChild<QCheckBox*>(
      QStringLiteral("remoteAecCheck"));
  QVERIFY(bitrate && fps && volume && mic_mute && power && aec);
  QCOMPARE(bitrate->value(), 800);
  QCOMPARE(fps->value(), 20);
  QCOMPARE(volume->value(), 55);
  QVERIFY(!mic_mute->isChecked());
  QVERIFY(!power->isChecked());
  QVERIFY(!aec->isChecked());

  QSignalSpy spy(&panel, &RemoteDevicesPanel::remoteRequested);
  panel.findChild<QPushButton*>(QStringLiteral("remoteBitrateApply"))->click();
  panel.findChild<QPushButton*>(QStringLiteral("remoteFramerateApply"))->click();
  panel.findChild<QPushButton*>(
      QStringLiteral("remoteDegradationApply"))->click();
  panel.findChild<QPushButton*>(
      QStringLiteral("remoteKeyframeButton"))->click();
  panel.findChild<QPushButton*>(QStringLiteral("remoteVolumeApply"))->click();
  mic_mute->click();
  power->click();
  aec->click();

  QCOMPARE(spy.count(), 8);
  QCOMPARE(spy.at(0).at(0).toString(), QStringLiteral("video.bitrate"));
  QCOMPARE(spy.at(0).at(1).toMap().value("kbps").toInt(), 800);
  QCOMPARE(spy.at(1).at(0).toString(), QStringLiteral("video.framerate"));
  QCOMPARE(spy.at(2).at(0).toString(), QStringLiteral("video.degradation"));
  QCOMPARE(spy.at(2).at(1).toMap().value("mode").toString(),
           QStringLiteral("balanced"));
  QCOMPARE(spy.at(3).at(0).toString(), QStringLiteral("video.keyframe"));
  QCOMPARE(spy.at(4).at(0).toString(), QStringLiteral("audio.volume"));
  QCOMPARE(spy.at(4).at(1).toMap().value("percent").toInt(), 55);
  QCOMPARE(spy.at(5).at(0).toString(), QStringLiteral("audio.mic_mute"));
  QCOMPARE(spy.at(5).at(1).toMap().value("on").toBool(), true);
  QCOMPARE(spy.at(6).at(0).toString(), QStringLiteral("audio.speaker_power"));
  QCOMPARE(spy.at(7).at(0).toString(), QStringLiteral("audio.processing"));
  QCOMPARE(spy.at(7).at(1).toMap().value("flag").toString(),
           QStringLiteral("aec"));
}


void TestPanels::robotPanelControls() {
  RemoteDevicesPanel panel;
  AppStateData state = RemoteReadyState();
  state.robot.enabled = true;
  state.robot.speedPercent = 30;
  state.robot.keys = QStringList{QStringLiteral("w")};
  panel.applyState(state);

  auto* enable =
      panel.findChild<QCheckBox*>(QStringLiteral("robotEnableCheck"));
  auto* speed =
      panel.findChild<QSlider*>(QStringLiteral("robotSpeedSlider"));
  auto* stop =
      panel.findChild<QPushButton*>(QStringLiteral("robotStopButton"));
  QVERIFY(enable && speed && stop);
  QCOMPARE(stop->text(), QStringLiteral("急停"));
  QVERIFY(enable->isEnabled());
  QVERIFY(enable->isChecked());
  QCOMPARE(speed->value(), 30);

  QSignalSpy enable_spy(&panel, &RemoteDevicesPanel::robotEnableChanged);
  QSignalSpy speed_spy(&panel, &RemoteDevicesPanel::robotSpeedChanged);
  QSignalSpy stop_spy(&panel, &RemoteDevicesPanel::robotStopRequested);
  enable->click();
  QCOMPARE(enable_spy.count(), 1);
  QCOMPARE(enable_spy.at(0).at(0).toBool(), false);
  enable->click();
  QCOMPARE(enable_spy.count(), 2);
  speed->setValue(60);
  QCOMPARE(speed_spy.count(), 1);
  QCOMPARE(speed_spy.at(0).at(0).toInt(), 60);
  stop->click();
  QCOMPARE(stop_spy.count(), 1);

  AppStateData idle = state;
  idle.inCall = false;
  idle.dcOpen = false;
  panel.applyState(idle);
  QVERIFY(!enable->isEnabled());
}


void TestPanels::remotePanelSelectsCurrentDeviceAndProfile() {
  RemoteDevicesPanel panel;
  AppStateData state = RemoteReadyState();
  state.remote.status.videoDeviceId = QStringLiteral("v4l2:x");
  state.remote.status.videoDeviceName = QStringLiteral("USB Camera");
  state.remote.status.width = 1280;
  state.remote.status.height = 720;
  state.remote.status.fps = 60;
  state.remote.capsById[QStringLiteral("v4l2:x")] = {{1280, 720, 60}};
  state.remote.profiles = state.remote.capsById.value(QStringLiteral("v4l2:x"));
  panel.applyState(state);

  auto* device =
      panel.findChild<QComboBox*>(QStringLiteral("remoteVideoDeviceCombo"));
  auto* profile =
      panel.findChild<QComboBox*>(QStringLiteral("remoteVideoProfileCombo"));
  QVERIFY(device && profile);
  QCOMPARE(device->currentData().toString(), QStringLiteral("v4l2:x"));
  QCOMPARE(profile->currentData().toString(), QStringLiteral("1280x720x60"));
}

QTEST_MAIN(TestPanels)
#include "tst_panels.moc"
