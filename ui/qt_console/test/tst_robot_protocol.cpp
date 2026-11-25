#include <QtTest>

#include "robot/robot_protocol.h"

class TestRobotProtocol : public QObject {
  Q_OBJECT
 private slots:
  void ParseMove();
  void ParseStop();
  void ClampsAxis();
  void RejectsInvalid();
  void ResponseAndEvent();
  void TextRoundTrip();
};

void TestRobotProtocol::ParseMove() {
  const auto message = robot_protocol::ParseRequest(
      R"({"robot":{"v":1,"seq":5,"type":"move","x":300,"z":-200}})");
  QVERIFY(message.valid);
  QVERIFY(!message.is_stop);
  QCOMPARE(message.seq, 5);
  QCOMPARE(message.x, 300);
  QCOMPARE(message.z, -200);
}

void TestRobotProtocol::ParseStop() {
  const auto message = robot_protocol::ParseRequest(
      R"({"robot":{"v":1,"seq":6,"type":"stop"}})");
  QVERIFY(message.valid);
  QVERIFY(message.is_stop);
  QCOMPARE(message.seq, 6);
}

void TestRobotProtocol::ClampsAxis() {
  const auto message = robot_protocol::ParseRequest(
      R"({"robot":{"v":1,"seq":1,"type":"move","x":9999,"z":-9999}})");
  QVERIFY(message.valid);
  QCOMPARE(message.x, 1000);
  QCOMPARE(message.z, -1000);
}

void TestRobotProtocol::RejectsInvalid() {
  QVERIFY(!robot_protocol::ParseRequest("hello").valid);
  QVERIFY(!robot_protocol::ParseRequest(
               R"({"robot":{"type":"bogus","seq":1}})").valid);
  QVERIFY(!robot_protocol::ParseRequest(
               R"({"robot":{"type":"move","seq":1,"x":"fast","z":0}})").valid);
}

void TestRobotProtocol::ResponseAndEvent() {
  const QJsonObject ack =
      robot_protocol::MakeAck(7, true, true);
  QVERIFY(robot_protocol::IsResponse(ack));
  QVERIFY(!robot_protocol::IsEvent(ack));
  const QJsonObject serial = robot_protocol::MakeSerialEvent(
      true, "/dev/ttyS9", QString());
  QVERIFY(robot_protocol::IsEvent(serial));
  QCOMPARE(serial.value("open").toBool(), true);
  const QJsonObject parsed = robot_protocol::ParseEnvelope(
      robot_protocol::ToText(serial));
  QCOMPARE(parsed.value("ev").toString(), QStringLiteral("serial"));
}

void TestRobotProtocol::TextRoundTrip() {
  const QString text =
      robot_protocol::ToText(robot_protocol::MakeMove(9, 100, -100));
  const auto message = robot_protocol::ParseRequest(text);
  QVERIFY(message.valid);
  QCOMPARE(message.seq, 9);
  QCOMPARE(message.x, 100);
  QCOMPARE(message.z, -100);
}

QTEST_APPLESS_MAIN(TestRobotProtocol)
#include "tst_robot_protocol.moc"
