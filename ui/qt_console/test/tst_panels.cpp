#include <QtTest>

#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QSignalSpy>
#include <QSlider>
#include <QSpinBox>

#include "app_state.h"
#include "panels/audio_panel.h"
#include "panels/call_panel.h"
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
  void sessionBarInitialEnablement();
  void connectionDotReflectsSocket();
  void sessionBarRegisterWaitsForStatus();
  void sessionBarRegisterAfterConnect();
  void sessionBarCallEmitsWithIdlePeer();
  void sessionBarCallDisabledWithBusyPeer();
  void sessionBarHangupWhenInCall();
  void callPanelCallEmitsSelectedPeer();
  void callPanelIceModeEmitsSetOrSwitch();

  void videoToggleEmitsOnOff();
  void videoProfileEmitsValues();
  void videoParamsDisabledWhenOff();
  void videoCaptureSelectsProfile();
  void videoInCallOnlyControls();
  void videoDeviceChangeRequestsCapabilities();

  void audioToggleEmits();
  void audioMuteEmits();
  void audioAecEmits();
  void audioVolumeDebounced();
  void audioDeviceCombosIncludeDefault();
  void callPanelDcSendRequiresOpen();
};

void TestPanels::sessionBarInitialEnablement() {
  SessionBar bar;
  auto* connect = bar.findChild<QPushButton*>(QStringLiteral("connectButton"));
  auto* reg = bar.findChild<QPushButton*>(QStringLiteral("registerButton"));
  auto* call = bar.findChild<QPushButton*>(QStringLiteral("callButton"));
  auto* hangup = bar.findChild<QPushButton*>(QStringLiteral("hangupButton"));
  QVERIFY(connect && reg && call && hangup);
  QVERIFY(connect->isEnabled());
  QVERIFY(!reg->isEnabled());
  QVERIFY(!call->isEnabled());
  QVERIFY(!hangup->isEnabled());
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

void TestPanels::sessionBarRegisterWaitsForStatus() {
  SessionBar bar;
  AppStateData state;
  state.socketConnected = true;
  state.statusReceived = false;
  bar.applyState(state);
  auto* reg = bar.findChild<QPushButton*>(QStringLiteral("registerButton"));
  QVERIFY(reg != nullptr);
  QVERIFY(!reg->isEnabled());
}

void TestPanels::sessionBarRegisterAfterConnect() {
  SessionBar bar;
  AppStateData state;
  state.socketConnected = true;
  state.statusReceived = true;
  bar.applyState(state);
  auto* reg = bar.findChild<QPushButton*>(QStringLiteral("registerButton"));
  auto* call = bar.findChild<QPushButton*>(QStringLiteral("callButton"));
  QVERIFY(reg->isEnabled());
  QVERIFY(!call->isEnabled());
}

void TestPanels::sessionBarCallEmitsWithIdlePeer() {
  SessionBar bar;
  bar.applyState(IdlePeerState());
  auto* call = bar.findChild<QPushButton*>(QStringLiteral("callButton"));
  QVERIFY(call->isEnabled());
  QSignalSpy spy(&bar, &SessionBar::callRequested);
  QTest::mouseClick(call, Qt::LeftButton);
  QCOMPARE(spy.count(), 1);
  QCOMPARE(spy.at(0).at(0).toInt(), 2);
}

void TestPanels::sessionBarCallDisabledWithBusyPeer() {
  SessionBar bar;
  AppStateData state = IdlePeerState();
  state.roster[0].state = "busy";
  bar.applyState(state);
  auto* call = bar.findChild<QPushButton*>(QStringLiteral("callButton"));
  QVERIFY(!call->isEnabled());
}

void TestPanels::sessionBarHangupWhenInCall() {
  SessionBar bar;
  AppStateData state = IdlePeerState();
  state.inCall = true;
  state.peerId = 2;
  bar.applyState(state);
  auto* call = bar.findChild<QPushButton*>(QStringLiteral("callButton"));
  auto* hangup = bar.findChild<QPushButton*>(QStringLiteral("hangupButton"));
  QVERIFY(!call->isEnabled());
  QVERIFY(hangup->isEnabled());
  QSignalSpy spy(&bar, &SessionBar::hangupRequested);
  QTest::mouseClick(hangup, Qt::LeftButton);
  QCOMPARE(spy.count(), 1);
}

void TestPanels::callPanelCallEmitsSelectedPeer() {
  CallPanel panel;
  panel.applyState(IdlePeerState());
  auto* list = panel.findChild<QListWidget*>(QStringLiteral("rosterList"));
  auto* call = panel.findChild<QPushButton*>(QStringLiteral("callPanelCall"));
  QVERIFY(list && call);
  list->setCurrentRow(0);
  QVERIFY(call->isEnabled());

  QSignalSpy spy(&panel, &CallPanel::commandRequested);
  QTest::mouseClick(call, Qt::LeftButton);
  QCOMPARE(spy.count(), 1);
  QCOMPARE(spy.at(0).at(0).toString(), QStringLiteral("call"));
  const QVariantMap params = spy.at(0).at(1).value<QVariantMap>();
  QCOMPARE(params.value("peer_id").toInt(), 2);
}

void TestPanels::callPanelIceModeEmitsSetOrSwitch() {
  CallPanel panel;
  panel.applyState(IdlePeerState());
  auto* apply = panel.findChild<QPushButton*>(QStringLiteral("iceApply"));
  QVERIFY(apply);
  QSignalSpy spy(&panel, &CallPanel::commandRequested);
  QTest::mouseClick(apply, Qt::LeftButton);
  QCOMPARE(spy.count(), 1);
  QCOMPARE(spy.at(0).at(0).toString(),
           QStringLiteral("set_ice_transports"));

  AppStateData in_call = IdlePeerState();
  in_call.inCall = true;
  in_call.peerId = 2;
  panel.applyState(in_call);
  QTest::mouseClick(apply, Qt::LeftButton);
  QCOMPARE(spy.count(), 2);
  QCOMPARE(spy.at(1).at(0).toString(), QStringLiteral("switch_ice"));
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

void TestPanels::callPanelDcSendRequiresOpen() {
  CallPanel panel;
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

QTEST_MAIN(TestPanels)
#include "tst_panels.moc"
