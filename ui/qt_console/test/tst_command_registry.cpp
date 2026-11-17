#include <QtTest>

#include <QJsonObject>
#include <QSet>

#include "command_registry.h"
#include "ipc/command_spec.h"

class TestCommandRegistry : public QObject {
  Q_OBJECT
 private slots:
  void allCommandsHaveMetadata();
  void parseLineKeepsDeviceNameSpaces();
  void parseLineKeepsMessageRest();
  void parseLineRejectsJsonLiteral();
  void argsToParamsRegisterOptional();
  void argsToParamsConvertsTypes();
  void argsToParamsRejectsBadValues();
  void encodeJsonUsesExactStrings();
  void encodeJsonZeroParamOmitsParams();
  void encodeJsonRejectsTypeAndUnknownField();
  void encodeTextUsesSpecOrder();
};

void TestCommandRegistry::allCommandsHaveMetadata() {
  const auto& cmds = CommandRegistry::uiCommands();
  QCOMPARE(cmds.size(), 41);
  QSet<QString> names;
  for (const auto& c : cmds) {
    QVERIFY2(!c.label.isEmpty(), qPrintable(c.name));
    QVERIFY(c.group == "call" || c.group == "video" || c.group == "audio" ||
            c.group == "diag");
    QVERIFY2(CommandRegistry::backendSpec(c.name) != nullptr,
             qPrintable(c.name));
    names.insert(c.name);
  }
  QCOMPARE(names.size(), 41);
}

void TestCommandRegistry::parseLineKeepsDeviceNameSpaces() {
  QString cmd;
  QStringList args;
  QString err;
  QVERIFY(CommandRegistry::parseLine("set_audio_device  USB MIC Mono ",
                                     &cmd, &args, &err));
  QCOMPARE(cmd, QStringLiteral("set_audio_device"));
  QCOMPARE(args, QStringList{QStringLiteral("USB MIC Mono")});
}

void TestCommandRegistry::parseLineKeepsMessageRest() {
  QString cmd;
  QStringList args;
  QString err;
  QVERIFY(CommandRegistry::parseLine("signal_msg 42 hello  world", &cmd, &args,
                                     &err));
  QCOMPARE(cmd, QStringLiteral("signal_msg"));
  QCOMPARE(args, (QStringList{QStringLiteral("42"),
                              QStringLiteral("hello  world")}));
}

void TestCommandRegistry::parseLineRejectsJsonLiteral() {
  QString cmd;
  QStringList args;
  QString err;
  QVERIFY(!CommandRegistry::parseLine("{\"cmd\":\"video_on\"}", &cmd, &args,
                                      &err));
  QVERIFY(!err.isEmpty());
}

void TestCommandRegistry::argsToParamsRegisterOptional() {
  QVariantMap params;
  QString err;
  QVERIFY(CommandRegistry::argsToParams(
      "register", {QStringLiteral("robot01")}, &params, &err));
  QCOMPARE(params.value("name").toString(), QStringLiteral("robot01"));
  QVERIFY(!params.contains("server"));

  QVERIFY(CommandRegistry::argsToParams(
      "register", {QStringLiteral("robot01"), QStringLiteral("1.2.3.4")},
      &params, &err));
  QCOMPARE(params.value("server").toString(), QStringLiteral("1.2.3.4"));

  QVERIFY(CommandRegistry::argsToParams(
      "register",
      {QStringLiteral("robot01"), QStringLiteral("1.2.3.4"),
       QStringLiteral("8888")},
      &params, &err));
  QCOMPARE(params.value("port").toInt(), 8888);

  QVERIFY(!CommandRegistry::argsToParams(
      "register",
      {QStringLiteral("robot01"), QStringLiteral("1.2.3.4"),
       QStringLiteral("not-a-port")},
      &params, &err));
}

void TestCommandRegistry::argsToParamsConvertsTypes() {
  QVariantMap params;
  QString err;
  QVERIFY(CommandRegistry::argsToParams(
      "set_audio_processing", {QStringLiteral("aec"), QStringLiteral("on")},
      &params, &err));
  QCOMPARE(params.value("flag").toString(), QStringLiteral("aec"));
  QCOMPARE(params.value("enabled").toBool(), true);

  QVERIFY(CommandRegistry::argsToParams(
      "call", {QStringLiteral("42")}, &params, &err));
  QCOMPARE(params.value("peer_id").toInt(), 42);
}

void TestCommandRegistry::argsToParamsRejectsBadValues() {
  QVariantMap params;
  QString err;
  QVERIFY(!CommandRegistry::argsToParams(
      "switch_ice", {QStringLiteral("bogus")}, &params, &err));
  QVERIFY(!CommandRegistry::argsToParams(
      "call", {QStringLiteral("abc")}, &params, &err));
  QVERIFY(!CommandRegistry::argsToParams(
      "call",
      {QStringLiteral("1"), QStringLiteral("2")}, &params, &err));
}

void TestCommandRegistry::encodeJsonUsesExactStrings() {
  QVariantMap params;
  params["id"] = QStringLiteral("USB MIC Mono");
  QJsonObject out;
  QString err;
  QVERIFY(CommandRegistry::encodeJson("set_audio_device", params, 7, &out,
                                      &err));

  QJsonObject expected;
  expected["id"] = 7;
  expected["cmd"] = QStringLiteral("set_audio_device");
  QJsonObject p;
  p["id"] = QStringLiteral("USB MIC Mono");
  expected["params"] = p;
  QCOMPARE(out, expected);
}

void TestCommandRegistry::encodeJsonZeroParamOmitsParams() {
  QJsonObject out;
  QString err;
  QVERIFY(CommandRegistry::encodeJson("video_on", {}, 3, &out, &err));
  QJsonObject expected;
  expected["id"] = 3;
  expected["cmd"] = QStringLiteral("video_on");
  QCOMPARE(out, expected);
}

void TestCommandRegistry::encodeJsonRejectsTypeAndUnknownField() {
  QJsonObject out;
  QString err;
  QVariantMap params;
  params["peer_id"] = QStringLiteral("abc");
  QVERIFY(!CommandRegistry::encodeJson("call", params, 1, &out, &err));

  params.clear();
  params["peerId"] = 1;
  QVERIFY(!CommandRegistry::encodeJson("call", params, 1, &out, &err));

  params.clear();
  params["port"] = 8888;
  QVERIFY(!CommandRegistry::encodeJson("register", params, 1, &out, &err));
}

void TestCommandRegistry::encodeTextUsesSpecOrder() {
  QVariantMap params;
  params["port"] = 8888;
  params["server"] = QStringLiteral("1.2.3.4");
  params["name"] = QStringLiteral("robot01");
  QString out;
  QString err;
  QVERIFY(CommandRegistry::encodeText("register", params, &out, &err));
  QCOMPARE(out, QStringLiteral("register robot01 1.2.3.4 8888"));

  params.clear();
  params["id"] = QStringLiteral("USB MIC Mono");
  QVERIFY(CommandRegistry::encodeText("set_audio_device", params, &out, &err));
  QCOMPARE(out, QStringLiteral("set_audio_device USB MIC Mono"));
}

QTEST_MAIN(TestCommandRegistry)
#include "tst_command_registry.moc"
