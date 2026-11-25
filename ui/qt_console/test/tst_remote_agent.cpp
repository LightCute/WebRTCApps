#include <QtTest>

#include "app_state.h"
#include "remote/remote_agent.h"
#include "remote/remote_protocol.h"

namespace {

class FakeSink : public RemoteCommandSink {
 public:
  struct Sent {
    QString cmd;
    QVariantMap params;
    int id = -1;
  };

  bool Send(const QString& cmd, const QVariantMap& params,
            int* out_id) override {
    ++next_id;
    if (out_id != nullptr) *out_id = next_id;
    sent.append(Sent{cmd, params, next_id});
    return true;
  }

  QJsonObject LastRc() const {
    if (sent.isEmpty()) return {};
    return remote_protocol::ParseEnvelope(
        sent.last().params.value("text").toString());
  }

  bool HasEvent(const QString& ev) const {
    for (const auto& item : sent) {
      const QJsonObject rc =
          remote_protocol::ParseEnvelope(item.params.value("text").toString());
      if (rc.value("ev").toString() == ev) return true;
    }
    return false;
  }

  int CountCommand(const QString& cmd) const {
    int count = 0;
    for (const auto& item : sent) {
      if (item.cmd == cmd) ++count;
    }
    return count;
  }

  QVector<Sent> sent;
  int next_id = 0;
};

QString Request(int id, const QString& op, const QJsonObject& params = {}) {
  return remote_protocol::ToText(
      remote_protocol::MakeRequest(id, op, params));
}

void SetupCall(AppState* state) {
  state->apply(QJsonObject{{"event", "signal_client.incoming_call"},
                           {"from", 2}});
  state->apply(QJsonObject{{"event", "data_channel.state"}, {"state", "open"}});
  QJsonObject video;
  video["id"] = QStringLiteral("synthetic");
  video["name"] = QStringLiteral("Synthetic");
  video["synthetic"] = true;
  video["width"] = 640;
  video["height"] = 480;
  video["fps"] = 30;
  state->apply(QJsonObject{{"event", "video_devices"},
                           {"devices", QJsonArray{video}},
                           {"current", QStringLiteral("synthetic")}});
  state->apply(QJsonObject{{"event", "video_params"},
                           {"enabled", false},
                           {"device_id", QStringLiteral("synthetic")},
                           {"device_name", QStringLiteral("Synthetic")},
                           {"capture_width", 640},
                           {"capture_height", 480},
                           {"capture_fps", 30}});
  state->apply(QJsonObject{{"event", "audio_devices"},
                           {"devices", QJsonArray{}},
                           {"current", ""}});
  state->apply(QJsonObject{{"event", "audio_output_devices"},
                           {"devices", QJsonArray{}},
                           {"current", "default"}});
  state->apply(QJsonObject{{"event", "audio_status"},
                           {"enabled", false},
                           {"device_id", ""},
                           {"device_name", ""},
                           {"output_device_id", "default"},
                           {"output_device_name", ""}});
}

}  // namespace

class TestRemoteAgent : public QObject {
  Q_OBJECT

 private slots:
  void HelloReplies();
  void Denied();
  void NotInCall();
  void UnknownOp();
  void VideoDevice();
  void ProfileFailure();
  void VideoOnStatus();
  void ListCollect();
  void Caps();
  void Timeout();
  void HotplugEvent();
  void AudioIn();
  void EncodingControls();
  void AudioControls();
  void LocalDeviceChangeRefreshesList();
  void LogsControlRequests();
};

void TestRemoteAgent::HelloReplies() {
  AppState state;
  FakeSink sink;
  RemoteAgent agent(&sink, &state);
  QVERIFY(agent.HandleDcMessage(Request(1, QStringLiteral("hello"))));
  const QJsonObject rc = sink.LastRc();
  QCOMPARE(rc.value("id").toInt(), 1);
  QVERIFY(rc.value("ok").toBool());
  QCOMPARE(rc.value("allowed").toBool(), true);
  QCOMPARE(rc.value("caps").toArray().size(), 2);
}

void TestRemoteAgent::Denied() {
  AppState state;
  SetupCall(&state);
  FakeSink sink;
  RemoteAgent agent(&sink, &state);
  agent.SetAllowed(false);
  QVERIFY(agent.HandleDcMessage(Request(2, QStringLiteral("list"))));
  const QJsonObject rc = sink.LastRc();
  QVERIFY(!rc.value("ok").toBool());
  QCOMPARE(rc.value("code").toString(), QStringLiteral("denied"));
}

void TestRemoteAgent::NotInCall() {
  AppState state;  // 未通话
  FakeSink sink;
  RemoteAgent agent(&sink, &state);
  QVERIFY(agent.HandleDcMessage(Request(3, QStringLiteral("list"))));
  QCOMPARE(sink.LastRc().value("code").toString(),
           QStringLiteral("not_in_call"));
}

void TestRemoteAgent::UnknownOp() {
  AppState state;
  SetupCall(&state);
  FakeSink sink;
  RemoteAgent agent(&sink, &state);
  QVERIFY(agent.HandleDcMessage(Request(4, QStringLiteral("bogus"))));
  QCOMPARE(sink.LastRc().value("code").toString(),
           QStringLiteral("unsupported_op"));
}

void TestRemoteAgent::VideoDevice() {
  AppState state;
  SetupCall(&state);
  FakeSink sink;
  RemoteAgent agent(&sink, &state);
  QVERIFY(agent.HandleDcMessage(Request(
      5, QStringLiteral("video.device"),
      QJsonObject{{"id", QStringLiteral("v4l2:x")}})));
  QCOMPARE(sink.sent.last().cmd, QStringLiteral("set_video_device"));
  QCOMPARE(sink.sent.last().params.value("id").toString(),
           QStringLiteral("v4l2:x"));

  const int ipc_id = sink.sent.last().id;
  agent.OnBackendEvent(QJsonObject{{"event", "command.result"},
                                   {"id", ipc_id},
                                   {"ok", true}});
  const QJsonObject rc = sink.LastRc();
  QVERIFY(rc.value("ok").toBool());
  QCOMPARE(rc.value("status").toObject().value("video_device_id").toString(),
           QStringLiteral("synthetic"));
}

void TestRemoteAgent::ProfileFailure() {
  AppState state;
  SetupCall(&state);
  FakeSink sink;
  RemoteAgent agent(&sink, &state);
  QVERIFY(agent.HandleDcMessage(Request(
      6, QStringLiteral("video.profile"),
      QJsonObject{{"width", 1280}, {"height", 720}, {"fps", 60}})));
  const int ipc_id = sink.sent.last().id;
  agent.OnBackendEvent(QJsonObject{{"event", "command.result"},
                                   {"id", ipc_id},
                                   {"ok", false},
                                   {"code", "unsupported_profile"}});
  const QJsonObject rc = sink.LastRc();
  QVERIFY(!rc.value("ok").toBool());
  QCOMPARE(rc.value("code").toString(),
           QStringLiteral("unsupported_profile"));
}

void TestRemoteAgent::VideoOnStatus() {
  AppState state;
  SetupCall(&state);
  FakeSink sink;
  RemoteAgent agent(&sink, &state);
  QVERIFY(agent.HandleDcMessage(Request(7, QStringLiteral("video.on"))));
  QCOMPARE(sink.sent.last().cmd, QStringLiteral("video_on"));
  state.apply(QJsonObject{{"event", "video.state"}, {"enabled", true}});
  const int ipc_id = sink.sent.last().id;
  agent.OnBackendEvent(QJsonObject{{"event", "command.result"},
                                   {"id", ipc_id},
                                   {"ok", true}});
  const QJsonObject rc = sink.LastRc();
  QVERIFY(rc.value("ok").toBool());
  QCOMPARE(rc.value("status").toObject().value("video_enabled").toBool(),
           true);
}

void TestRemoteAgent::ListCollect() {
  AppState state;
  SetupCall(&state);
  FakeSink sink;
  RemoteAgent agent(&sink, &state);
  QVERIFY(agent.HandleDcMessage(Request(8, QStringLiteral("list"))));
  QCOMPARE(sink.CountCommand("get_video_devices"), 1);
  QCOMPARE(sink.CountCommand("get_audio_status"), 1);
  QVector<int> ids;
  for (const auto& item : sink.sent) ids.append(item.id);
  for (int id : ids) {
    agent.OnBackendEvent(QJsonObject{{"event", "command.result"},
                                     {"id", id},
                                     {"ok", true}});
  }
  const QJsonObject rc = sink.LastRc();
  QVERIFY(rc.value("ok").toBool());
  QCOMPARE(rc.value("video_devices").toArray().size(), 1);
  QCOMPARE(rc.value("status").toObject().value("video_device_id").toString(),
           QStringLiteral("synthetic"));
}

void TestRemoteAgent::Caps() {
  AppState state;
  SetupCall(&state);
  FakeSink sink;
  RemoteAgent agent(&sink, &state);
  QVERIFY(agent.HandleDcMessage(Request(
      9, QStringLiteral("video.caps"),
      QJsonObject{{"id", QStringLiteral("synthetic")}})));
  QCOMPARE(sink.sent.last().cmd,
           QStringLiteral("get_video_device_capabilities"));
  QJsonArray formats;
  formats.append(QJsonObject{
      {"pixel_format", "MJPG"},
      {"sizes", QJsonArray{QJsonObject{{"width", 640},
                                       {"height", 480},
                                       {"fps", QJsonArray{30}},
                                       {"selectable", true}}}}});
  agent.OnBackendEvent(QJsonObject{{"event", "video_device_capabilities"},
                                   {"id", "synthetic"},
                                   {"formats", formats}});
  agent.OnBackendEvent(QJsonObject{{"event", "command.result"},
                                   {"id", sink.sent.last().id},
                                   {"ok", true}});
  const QJsonObject rc = sink.LastRc();
  QVERIFY(rc.value("ok").toBool());
  QCOMPARE(rc.value("device_id").toString(), QStringLiteral("synthetic"));
  QCOMPARE(rc.value("formats").toArray().size(), 1);
}

void TestRemoteAgent::Timeout() {
  AppState state;
  SetupCall(&state);
  FakeSink sink;
  RemoteAgent agent(&sink, &state);
  agent.setReplyTimeoutMs(50);
  QVERIFY(agent.HandleDcMessage(Request(10, QStringLiteral("video.on"))));
  QTest::qWait(120);
  QCOMPARE(sink.LastRc().value("code").toString(), QStringLiteral("timeout"));
}

void TestRemoteAgent::HotplugEvent() {
  AppState state;
  SetupCall(&state);
  FakeSink sink;
  RemoteAgent agent(&sink, &state);
  agent.OnBackendEvent(
      QJsonObject{{"event", "video_devices_changed"}, {"reason", "x"}});
  QTRY_VERIFY_WITH_TIMEOUT(
      sink.HasEvent(QStringLiteral("devices_changed")), 1000);
}

void TestRemoteAgent::AudioIn() {
  AppState state;
  SetupCall(&state);
  FakeSink sink;
  RemoteAgent agent(&sink, &state);
  QVERIFY(agent.HandleDcMessage(Request(
      11, QStringLiteral("audio.in"),
      QJsonObject{{"id", QStringLiteral("mic-1")}})));
  QCOMPARE(sink.sent.last().cmd, QStringLiteral("set_audio_device"));
  QCOMPARE(sink.sent.last().params.value("id").toString(),
           QStringLiteral("mic-1"));
}


void TestRemoteAgent::EncodingControls() {
  AppState state;
  SetupCall(&state);
  FakeSink sink;
  RemoteAgent agent(&sink, &state);

  QVERIFY(agent.HandleDcMessage(Request(
      20, "video.bitrate", QJsonObject{{"kbps", 800}})));
  QCOMPARE(sink.sent.last().cmd, QStringLiteral("set_bitrate"));
  QCOMPARE(sink.sent.last().params.value("kbps").toInt(), 800);
  agent.OnBackendEvent(QJsonObject{{"event", "command.result"},
                                   {"id", sink.sent.last().id}, {"ok", true}});

  QVERIFY(agent.HandleDcMessage(Request(
      21, "video.framerate", QJsonObject{{"fps", 20}})));
  QCOMPARE(sink.sent.last().cmd, QStringLiteral("set_framerate"));
  QCOMPARE(sink.sent.last().params.value("fps").toInt(), 20);
  agent.OnBackendEvent(QJsonObject{{"event", "command.result"},
                                   {"id", sink.sent.last().id}, {"ok", true}});

  QVERIFY(agent.HandleDcMessage(Request(
      22, "video.degradation", QJsonObject{{"mode", "balanced"}})));
  QCOMPARE(sink.sent.last().cmd, QStringLiteral("set_degradation"));
  QCOMPARE(sink.sent.last().params.value("mode").toString(),
           QStringLiteral("balanced"));
  agent.OnBackendEvent(QJsonObject{{"event", "command.result"},
                                   {"id", sink.sent.last().id}, {"ok", true}});

  QVERIFY(agent.HandleDcMessage(Request(23, "video.keyframe")));
  QCOMPARE(sink.sent.last().cmd, QStringLiteral("request_keyframe"));
  agent.OnBackendEvent(QJsonObject{{"event", "command.result"},
                                   {"id", sink.sent.last().id}, {"ok", true}});
  QVERIFY(sink.LastRc().value("ok").toBool());
}

void TestRemoteAgent::AudioControls() {
  AppState state;
  SetupCall(&state);
  FakeSink sink;
  RemoteAgent agent(&sink, &state);

  QVERIFY(agent.HandleDcMessage(Request(
      30, "audio.volume", QJsonObject{{"percent", 55}})));
  QCOMPARE(sink.sent.last().cmd, QStringLiteral("set_audio_config"));
  QCOMPARE(sink.sent.last().params.value("key").toString(),
           QStringLiteral("speaker_volume"));
  QCOMPARE(sink.sent.last().params.value("value").toString(),
           QStringLiteral("55"));
  agent.OnBackendEvent(QJsonObject{{"event", "command.result"},
                                   {"id", sink.sent.last().id}, {"ok", true}});

  QVERIFY(agent.HandleDcMessage(Request(
      31, "audio.speaker_mute", QJsonObject{{"on", true}})));
  QCOMPARE(sink.sent.last().cmd, QStringLiteral("speaker_mute"));
  QCOMPARE(sink.sent.last().params.value("muted").toBool(), true);
  agent.OnBackendEvent(QJsonObject{{"event", "command.result"},
                                   {"id", sink.sent.last().id}, {"ok", true}});

  QVERIFY(agent.HandleDcMessage(Request(
      32, "audio.mic_mute", QJsonObject{{"on", true}})));
  QCOMPARE(sink.sent.last().cmd, QStringLiteral("set_audio_config"));
  QCOMPARE(sink.sent.last().params.value("key").toString(),
           QStringLiteral("mic_muted"));
  QCOMPARE(sink.sent.last().params.value("value").toString(),
           QStringLiteral("on"));
  agent.OnBackendEvent(QJsonObject{{"event", "command.result"},
                                   {"id", sink.sent.last().id}, {"ok", true}});

  QVERIFY(agent.HandleDcMessage(Request(
      33, "audio.speaker_power", QJsonObject{{"on", false}})));
  QCOMPARE(sink.sent.last().cmd, QStringLiteral("speaker_off"));
  agent.OnBackendEvent(QJsonObject{{"event", "command.result"},
                                   {"id", sink.sent.last().id}, {"ok", true}});

  QVERIFY(agent.HandleDcMessage(Request(
      34, "audio.processing",
      QJsonObject{{"flag", "aec"}, {"on", false}})));
  QCOMPARE(sink.sent.last().cmd, QStringLiteral("set_audio_processing"));
  QCOMPARE(sink.sent.last().params.value("flag").toString(),
           QStringLiteral("aec"));
  QCOMPARE(sink.sent.last().params.value("enabled").toBool(), false);
  agent.OnBackendEvent(QJsonObject{{"event", "command.result"},
                                   {"id", sink.sent.last().id}, {"ok", true}});
  QVERIFY(sink.LastRc().value("ok").toBool());
}


void TestRemoteAgent::LocalDeviceChangeRefreshesList() {
  AppState state;
  SetupCall(&state);
  FakeSink sink;
  RemoteAgent agent(&sink, &state);
  agent.OnBackendEvent(QJsonObject{{"event", "video_device"},
                                   {"id", "synthetic"},
                                   {"result", "success"}});
  QTRY_VERIFY_WITH_TIMEOUT(
      sink.HasEvent(QStringLiteral("devices_changed")), 1000);
}


void TestRemoteAgent::LogsControlRequests() {
  AppState state;
  SetupCall(&state);
  FakeSink sink;
  RemoteAgent agent(&sink, &state);
  QVector<QString> logs;
  connect(&agent, &RemoteAgent::eventReceived, this,
          [&](const QJsonObject& e) {
            if (e.value("event").toString() == "dc.control") {
              logs.append(e.value("msg").toString());
            }
          });
  QVERIFY(agent.HandleDcMessage(Request(1, QStringLiteral("hello"))));
  bool received = false;
  bool replied = false;
  for (const QString& line : logs) {
    if (line.contains(QStringLiteral("收到 remote_hello"))) received = true;
    if (line.contains(QStringLiteral("remote_hello ok"))) replied = true;
  }
  QVERIFY(received);
  QVERIFY(replied);
}

QTEST_GUILESS_MAIN(TestRemoteAgent)
#include "tst_remote_agent.moc"
