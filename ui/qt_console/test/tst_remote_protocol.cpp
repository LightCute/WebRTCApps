#include <QtTest>

#include "remote/remote_protocol.h"

class TestRemoteProtocol : public QObject {
  Q_OBJECT

 private slots:
  void ParseRequest();
  void ParseResponse();
  void ParseEvent();
  void IgnoresPlainText();
  void BuildParamsValid();
  void BuildParamsInvalid();
  void OpCommandNames();
  void FlattenStatus();
  void ExtendedParams();
};

void TestRemoteProtocol::ParseRequest() {
  const QJsonObject rc = remote_protocol::ParseEnvelope(
      QStringLiteral(
          R"({"rc":{"v":1,"id":7,"op":"video.profile",)"
          R"("params":{"width":640,"height":480,"fps":30}}})"));
  QVERIFY(remote_protocol::IsRequest(rc));
  QVERIFY(!remote_protocol::IsResponse(rc));
  QCOMPARE(rc.value("id").toInt(), 7);
  QCOMPARE(rc.value("op").toString(), QStringLiteral("video.profile"));
}

void TestRemoteProtocol::ParseResponse() {
  const QJsonObject rc = remote_protocol::ParseEnvelope(
      QStringLiteral(
          R"({"rc":{"v":1,"id":7,"ok":true,"status":{"fps":30}}})"));
  QVERIFY(remote_protocol::IsResponse(rc));
  QVERIFY(!remote_protocol::IsRequest(rc));
  QVERIFY(rc.value("ok").toBool());
}

void TestRemoteProtocol::ParseEvent() {
  const QJsonObject rc = remote_protocol::ParseEnvelope(
      QStringLiteral(R"({"rc":{"v":1,"ev":"state","status":{"fps":30}}})"));
  QVERIFY(remote_protocol::IsEvent(rc));
  QCOMPARE(rc.value("ev").toString(), QStringLiteral("state"));
}

void TestRemoteProtocol::IgnoresPlainText() {
  QVERIFY(remote_protocol::ParseEnvelope(QStringLiteral("hello")).isEmpty());
  QVERIFY(remote_protocol::ParseEnvelope(QStringLiteral("{\"a\":1}")).isEmpty());
  QVERIFY(remote_protocol::ParseEnvelope(QStringLiteral("{bad")).isEmpty());
}

void TestRemoteProtocol::BuildParamsValid() {
  QJsonObject out;
  QString error;
  QVERIFY(remote_protocol::BuildParams(
      QStringLiteral("video.caps"), {{"id", "synthetic"}}, &out, &error));
  QCOMPARE(out.value("id").toString(), QStringLiteral("synthetic"));

  QVERIFY(remote_protocol::BuildParams(
      QStringLiteral("video.profile"),
      {{"width", 640}, {"height", 480}, {"fps", 30}}, &out, &error));
  QCOMPARE(out.value("width").toInt(), 640);
  QCOMPARE(out.value("fps").toInt(), 30);

  QVERIFY(remote_protocol::BuildParams(QStringLiteral("list"), {}, &out,
                                       &error));
}

void TestRemoteProtocol::BuildParamsInvalid() {
  QJsonObject out;
  QString error;
  QVERIFY(!remote_protocol::BuildParams(QStringLiteral("video.device"), {},
                                        &out, &error));
  QVERIFY(!error.isEmpty());
  error.clear();
  QVERIFY(!remote_protocol::BuildParams(
      QStringLiteral("video.profile"), {{"width", 0}, {"height", 480}},
      &out, &error));
  QVERIFY(!error.isEmpty());
  error.clear();
  QVERIFY(!remote_protocol::BuildParams(QStringLiteral("bogus"), {}, &out,
                                        &error));
}

void TestRemoteProtocol::OpCommandNames() {
  QCOMPARE(remote_protocol::OpToCommand(QStringLiteral("video.on")),
           QStringLiteral("remote_video_on"));
  QCOMPARE(remote_protocol::OpToCommand(QStringLiteral("audio.out")),
           QStringLiteral("remote_set_audio_output_device"));
  QVERIFY(remote_protocol::IsKnownOp(QStringLiteral("hello")));
  QVERIFY(!remote_protocol::IsKnownOp(QStringLiteral("bogus")));
}

void TestRemoteProtocol::FlattenStatus() {
  const QJsonObject status{
      {"video_enabled", true}, {"fps", 30}, {"width", 640}};
  const QJsonObject flat = remote_protocol::FlattenStatus(status);
  QCOMPARE(flat.value("video_enabled").toBool(), true);
  QCOMPARE(flat.value("fps").toInt(), 30);
}


void TestRemoteProtocol::ExtendedParams() {
  QJsonObject out;
  QString error;
  QVERIFY(remote_protocol::BuildParams(
      "video.bitrate", {{"kbps", 800}}, &out, &error));
  QCOMPARE(out.value("kbps").toInt(), 800);
  QVERIFY(!remote_protocol::BuildParams("video.bitrate", {{"kbps", 0}},
                                        &out, &error));
  QVERIFY(remote_protocol::BuildParams(
      "video.framerate", {{"fps", 20}}, &out, &error));
  QVERIFY(remote_protocol::BuildParams(
      "video.degradation", {{"mode", "balanced"}}, &out, &error));
  QVERIFY(!remote_protocol::BuildParams(
      "video.degradation", {{"mode", "bogus"}}, &out, &error));
  QVERIFY(remote_protocol::BuildParams(
      "audio.volume", {{"percent", 55}}, &out, &error));
  QVERIFY(!remote_protocol::BuildParams(
      "audio.volume", {{"percent", 101}}, &out, &error));
  QVERIFY(remote_protocol::BuildParams(
      "audio.speaker_mute", {{"on", true}}, &out, &error));
  QVERIFY(!remote_protocol::BuildParams(
      "audio.speaker_mute", {{"on", "yes"}}, &out, &error));
  QVERIFY(remote_protocol::BuildParams(
      "audio.processing", {{"flag", "aec"}, {"on", false}}, &out, &error));
  QVERIFY(!remote_protocol::BuildParams(
      "audio.processing", {{"flag", "bogus"}, {"on", false}}, &out, &error));
  QVERIFY(remote_protocol::IsKnownOp("video.keyframe"));
  QCOMPARE(remote_protocol::OpToCommand("audio.processing"),
           QStringLiteral("remote_audio_processing"));
}

QTEST_APPLESS_MAIN(TestRemoteProtocol)
#include "tst_remote_protocol.moc"
