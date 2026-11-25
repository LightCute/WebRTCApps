#include <QtTest>

#include "robot/robot_controller.h"
#include "robot/robot_protocol.h"

namespace {

class FakeSink : public RemoteCommandSink {
 public:
  bool Send(const QString& cmd, const QVariantMap& params,
            int* out_id) override {
    ++next_id;
    if (out_id != nullptr) *out_id = next_id;
    cmd_ = cmd;
    text_ = params.value("text").toString();
    ++sent;
    return true;
  }

  QJsonObject LastRobot() const {
    return robot_protocol::ParseEnvelope(text_);
  }

  QString cmd_;
  QString text_;
  int sent = 0;
  int next_id = 0;
};

}  // namespace

class TestRobotController : public QObject {
  Q_OBJECT
 private slots:
  void EnableRequiresDc();
  void KeysBuildMoveAndStop();
  void SpeedScalesAxis();
  void FocusLostStops();
  void DisableSendsStop();
  void EmergencyStopDisables();
  void HeartbeatRepeats();
  void AckAndSerialEvents();
  void DcCloseSendsStop();
};

void TestRobotController::EnableRequiresDc() {
  FakeSink sink;
  RobotController controller(&sink);
  QVERIFY(!controller.Enable(true));
  QVERIFY(!controller.enabled());
  controller.SetDcOpen(true);
  QVERIFY(controller.Enable(true));
  QVERIFY(controller.enabled());
}

void TestRobotController::KeysBuildMoveAndStop() {
  FakeSink sink;
  RobotController controller(&sink);
  controller.SetDcOpen(true);
  QVERIFY(controller.Enable(true));

  controller.KeyDown("w");
  QCOMPARE(sink.LastRobot().value("type").toString(), QStringLiteral("move"));
  QCOMPARE(sink.LastRobot().value("x").toInt(), 300);
  QCOMPARE(sink.LastRobot().value("z").toInt(), 0);

  controller.KeyDown("a");
  QCOMPARE(sink.LastRobot().value("x").toInt(), 300);
  QCOMPARE(sink.LastRobot().value("z").toInt(), 300);

  controller.KeyUp("w");
  QCOMPARE(sink.LastRobot().value("x").toInt(), 0);
  QCOMPARE(sink.LastRobot().value("z").toInt(), 300);

  controller.KeyUp("a");
  QCOMPARE(sink.LastRobot().value("type").toString(), QStringLiteral("stop"));
  QVERIFY(sink.LastRobot().value("seq").toInt() > 0);
}

void TestRobotController::SpeedScalesAxis() {
  FakeSink sink;
  RobotController controller(&sink);
  controller.SetDcOpen(true);
  controller.Enable(true);
  controller.SetSpeedPercent(60);
  controller.KeyDown("w");
  QCOMPARE(sink.LastRobot().value("x").toInt(), 600);
}

void TestRobotController::FocusLostStops() {
  FakeSink sink;
  RobotController controller(&sink);
  controller.SetDcOpen(true);
  controller.Enable(true);
  controller.KeyDown("w");
  controller.FocusLost();
  QCOMPARE(sink.LastRobot().value("type").toString(), QStringLiteral("stop"));
  QVERIFY(controller.enabled());
  controller.KeyDown("w");  // 失焦时不采集
  QCOMPARE(sink.LastRobot().value("type").toString(), QStringLiteral("stop"));
}

void TestRobotController::DisableSendsStop() {
  FakeSink sink;
  RobotController controller(&sink);
  controller.SetDcOpen(true);
  controller.Enable(true);
  controller.KeyDown("w");
  controller.Enable(false);
  QCOMPARE(sink.LastRobot().value("type").toString(), QStringLiteral("stop"));
  QVERIFY(!controller.enabled());
}

void TestRobotController::EmergencyStopDisables() {
  FakeSink sink;
  RobotController controller(&sink);
  controller.SetDcOpen(true);
  controller.Enable(true);
  controller.KeyDown("w");
  controller.EmergencyStop();
  QCOMPARE(sink.LastRobot().value("type").toString(), QStringLiteral("stop"));
  QVERIFY(!controller.enabled());
}

void TestRobotController::HeartbeatRepeats() {
  FakeSink sink;
  RobotController controller(&sink);
  controller.setHeartbeatMs(50);
  controller.SetDcOpen(true);
  controller.Enable(true);
  controller.KeyDown("w");
  const int before = sink.sent;
  QTest::qWait(130);
  QVERIFY(sink.sent >= before + 2);
}

void TestRobotController::AckAndSerialEvents() {
  FakeSink sink;
  RobotController controller(&sink);
  QVector<QJsonObject> events;
  connect(&controller, &RobotController::eventReceived, this,
          [&](const QJsonObject& e) { events.append(e); });
  QVERIFY(controller.HandleDcMessage(robot_protocol::ToText(
      robot_protocol::MakeAck(5, true, true))));
  QVERIFY(controller.HandleDcMessage(robot_protocol::ToText(
      robot_protocol::MakeSerialEvent(true, "/dev/ttyS9", QString()))));
  bool ack = false;
  bool serial = false;
  for (const auto& e : events) {
    if (e.value("event").toString() == "robot_ack") ack = true;
    if (e.value("event").toString() == "robot_serial") serial = true;
  }
  QVERIFY(ack);
  QVERIFY(serial);
}

void TestRobotController::DcCloseSendsStop() {
  FakeSink sink;
  RobotController controller(&sink);
  controller.SetDcOpen(true);
  controller.Enable(true);
  controller.KeyDown("w");
  controller.SetDcOpen(false);
  QCOMPARE(sink.LastRobot().value("type").toString(), QStringLiteral("stop"));
  QVERIFY(!controller.enabled());
}

QTEST_GUILESS_MAIN(TestRobotController)
#include "tst_robot_controller.moc"
