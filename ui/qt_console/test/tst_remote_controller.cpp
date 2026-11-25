#include <QtTest>

#include "remote/remote_controller.h"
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

  QVector<Sent> sent;
  int next_id = 0;
};

QString Response(int id, bool ok, const QJsonObject& extra = {}) {
  QJsonObject rc = remote_protocol::MakeResponse(id, ok);
  for (auto it = extra.constBegin(); it != extra.constEnd(); ++it) {
    rc.insert(it.key(), it.value());
  }
  return remote_protocol::ToText(rc);
}

}  // namespace

class TestRemoteController : public QObject {
  Q_OBJECT

 private slots:
  void HelloOnOpen();
  void HelloResponseTriggersList();
  void ListResponse();
  void CapsResponse();
  void Timeout();
  void RequestWhileClosed();
  void DevicesChangedTriggersList();
  void UnknownResponseIgnored();
  void StatusDeviceChangeRequestsList();
  void LogsControlRequests();
};

void TestRemoteController::HelloOnOpen() {
  FakeSink sink;
  RemoteController controller(&sink);
  QVector<QJsonObject> events;
  connect(&controller, &RemoteController::eventReceived, this,
          [&](const QJsonObject& e) { events.append(e); });

  controller.OnDcOpen();
  QCOMPARE(sink.sent.size(), 1);
  QCOMPARE(sink.sent.first().cmd, QStringLiteral("data_channel_msg"));
  QCOMPARE(sink.LastRc().value("op").toString(), QStringLiteral("hello"));
  QVERIFY(events.isEmpty());
}

void TestRemoteController::HelloResponseTriggersList() {
  FakeSink sink;
  RemoteController controller(&sink);
  QVector<QJsonObject> events;
  connect(&controller, &RemoteController::eventReceived, this,
          [&](const QJsonObject& e) { events.append(e); });

  controller.OnDcOpen();
  const int hello_id = sink.LastRc().value("id").toInt();
  QJsonObject extra;
  extra["proto"] = 1;
  extra["allowed"] = true;
  QVERIFY(controller.HandleDcMessage(Response(hello_id, true, extra)));
  QCOMPARE(events.size(), 1);
  QCOMPARE(events.first().value("event").toString(),
           QStringLiteral("remote_supported"));
  QCOMPARE(events.first().value("supported").toBool(), true);
  QCOMPARE(sink.LastRc().value("op").toString(), QStringLiteral("list"));
}

void TestRemoteController::ListResponse() {
  FakeSink sink;
  RemoteController controller(&sink);
  QVector<QJsonObject> events;
  connect(&controller, &RemoteController::eventReceived, this,
          [&](const QJsonObject& e) { events.append(e); });

  controller.OnDcOpen();
  const int hello_id = sink.LastRc().value("id").toInt();
  QJsonObject hello_extra;
  hello_extra["allowed"] = true;
  controller.HandleDcMessage(Response(hello_id, true, hello_extra));
  // hello 成功后自动 list 属于后台请求：不发 remote_control.result。
  const int auto_list_id = sink.LastRc().value("id").toInt();
  controller.HandleDcMessage(Response(auto_list_id, true));
  for (const auto& e : events) {
    QVERIFY(e.value("cmd").toString() != "remote_list");
  }
  events.clear();

  QVERIFY(controller.Request("list"));
  const int list_id = sink.LastRc().value("id").toInt();

  QJsonObject status;
  status["video_enabled"] = false;
  status["video_device_id"] = QStringLiteral("synthetic");
  status["audio_enabled"] = false;
  QJsonArray video;
  video.append(QJsonObject{{"id", "synthetic"}, {"name", "Synthetic"}});
  QJsonObject extra;
  extra["video_devices"] = video;
  extra["audio_in"] = QJsonArray();
  extra["audio_out"] = QJsonArray();
  extra["status"] = status;
  QVERIFY(controller.HandleDcMessage(Response(list_id, true, extra)));

  bool saw_devices = false;
  bool saw_status = false;
  bool saw_result = false;
  for (const auto& e : events) {
    const QString name = e.value("event").toString();
    if (name == "remote_devices") {
      saw_devices = e.value("video_devices").toArray().size() == 1;
    } else if (name == "remote_status") {
      saw_status = e.value("video_device_id").toString() == "synthetic";
    } else if (name == "remote_control.result") {
      saw_result = e.value("cmd").toString() == "remote_list" &&
                   e.value("ok").toBool();
    }
  }
  QVERIFY(saw_devices);
  QVERIFY(saw_status);
  QVERIFY(saw_result);
}

void TestRemoteController::CapsResponse() {
  FakeSink sink;
  RemoteController controller(&sink);
  QVector<QJsonObject> events;
  connect(&controller, &RemoteController::eventReceived, this,
          [&](const QJsonObject& e) { events.append(e); });

  controller.OnDcOpen();
  const int hello_id = sink.LastRc().value("id").toInt();
  controller.HandleDcMessage(Response(hello_id, true));
  QVERIFY(controller.Request("video.caps", {{"id", "synthetic"}}));
  const int caps_id = sink.LastRc().value("id").toInt();
  QJsonObject extra;
  extra["device_id"] = QStringLiteral("synthetic");
  QJsonArray formats;
  formats.append(QJsonObject{
      {"pixel_format", "MJPG"},
      {"sizes", QJsonArray{QJsonObject{{"width", 640},
                                       {"height", 480},
                                       {"fps", QJsonArray{30}},
                                       {"selectable", true}}}}});
  extra["formats"] = formats;
  QVERIFY(controller.HandleDcMessage(Response(caps_id, true, extra)));

  bool saw = false;
  for (const auto& e : events) {
    if (e.value("event").toString() == "remote_caps") {
      saw = e.value("id").toString() == "synthetic" &&
            e.value("formats").toArray().size() == 1;
    }
  }
  QVERIFY(saw);
}

void TestRemoteController::Timeout() {
  FakeSink sink;
  RemoteController controller(&sink);
  controller.setRequestTimeoutMs(50);
  QVector<QJsonObject> events;
  connect(&controller, &RemoteController::eventReceived, this,
          [&](const QJsonObject& e) { events.append(e); });

  controller.OnDcOpen();
  const int hello_id = sink.LastRc().value("id").toInt();
  controller.HandleDcMessage(Response(hello_id, true));
  QVERIFY(controller.Request("status"));
  QTest::qWait(120);

  bool found = false;
  for (const auto& e : events) {
    if (e.value("event").toString() == "remote_control.result" &&
        e.value("cmd").toString() == "remote_status") {
      found = !e.value("ok").toBool() &&
              e.value("code").toString() == "timeout";
    }
  }
  QVERIFY(found);
}

void TestRemoteController::RequestWhileClosed() {
  FakeSink sink;
  RemoteController controller(&sink);
  QVector<QJsonObject> events;
  connect(&controller, &RemoteController::eventReceived, this,
          [&](const QJsonObject& e) { events.append(e); });

  QVERIFY(!controller.Request("list"));
  QCOMPARE(events.size(), 1);
  QCOMPARE(events.first().value("code").toString(),
           QStringLiteral("not_in_call"));
  QVERIFY(sink.sent.isEmpty());
}

void TestRemoteController::DevicesChangedTriggersList() {
  FakeSink sink;
  RemoteController controller(&sink);
  QVector<QJsonObject> events;
  connect(&controller, &RemoteController::eventReceived, this,
          [&](const QJsonObject& e) { events.append(e); });

  controller.OnDcOpen();
  const int hello_id = sink.LastRc().value("id").toInt();
  controller.HandleDcMessage(Response(hello_id, true));
  const int before = sink.sent.size();

  QJsonObject rc = remote_protocol::MakeEvent(QStringLiteral("devices_changed"));
  QVERIFY(controller.HandleDcMessage(remote_protocol::ToText(rc)));
  QCOMPARE(sink.sent.size(), before + 1);
  QCOMPARE(sink.LastRc().value("op").toString(), QStringLiteral("list"));
  bool saw = false;
  for (const auto& e : events) {
    if (e.value("event").toString() == "remote_devices_changed") saw = true;
  }
  QVERIFY(saw);
}

void TestRemoteController::UnknownResponseIgnored() {
  FakeSink sink;
  RemoteController controller(&sink);
  QVector<QJsonObject> events;
  connect(&controller, &RemoteController::eventReceived, this,
          [&](const QJsonObject& e) { events.append(e); });

  controller.OnDcOpen();
  QVERIFY(controller.HandleDcMessage(Response(9999, true)));
  QVERIFY(events.isEmpty());
}


void TestRemoteController::StatusDeviceChangeRequestsList() {
  FakeSink sink;
  RemoteController controller(&sink);
  QVector<QJsonObject> events;
  connect(&controller, &RemoteController::eventReceived, this,
          [&](const QJsonObject& e) { events.append(e); });
  controller.OnDcOpen();
  const int hello_id = sink.LastRc().value("id").toInt();
  controller.HandleDcMessage(Response(hello_id, true));

  QJsonObject rc = remote_protocol::MakeEvent(QStringLiteral("state"));
  rc["status"] = QJsonObject{{"video_device_id", "cam2"},
                             {"video_enabled", false}};
  QVERIFY(controller.HandleDcMessage(remote_protocol::ToText(rc)));
  bool list_sent = false;
  for (const auto& item : sink.sent) {
    const QJsonObject op =
        remote_protocol::ParseEnvelope(item.params.value("text").toString());
    if (op.value("op").toString() == "list") list_sent = true;
  }
  QVERIFY(list_sent);
}


void TestRemoteController::LogsControlRequests() {
  FakeSink sink;
  RemoteController controller(&sink);
  QVector<QString> logs;
  connect(&controller, &RemoteController::eventReceived, this,
          [&](const QJsonObject& e) {
            if (e.value("event").toString() == "dc.control") {
              logs.append(e.value("msg").toString());
            }
          });
  controller.OnDcOpen();
  const int hello_id = sink.LastRc().value("id").toInt();
  controller.HandleDcMessage(Response(hello_id, true));
  controller.Request("list");
  const int list_id = sink.LastRc().value("id").toInt();
  controller.HandleDcMessage(Response(list_id, true));
  bool sent = false;
  bool ok = false;
  for (const QString& line : logs) {
    if (line.contains(QStringLiteral("发送 remote_list"))) sent = true;
    if (line.contains(QStringLiteral("remote_list ok"))) ok = true;
  }
  QVERIFY(sent);
  QVERIFY(ok);
}

QTEST_GUILESS_MAIN(TestRemoteController)
#include "tst_remote_controller.moc"
