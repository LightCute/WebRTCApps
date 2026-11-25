#include <QtTest>

#include "robot/robot_agent.h"
#include "robot/robot_protocol.h"

#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <unistd.h>

namespace {

class FakeSink : public RemoteCommandSink {
 public:
  bool Send(const QString& cmd, const QVariantMap& params,
            int* out_id) override {
    ++next_id;
    if (out_id != nullptr) *out_id = next_id;
    text_ = params.value("text").toString();
    ++sent;
    return true;
  }
  QJsonObject LastRobot() const {
    return robot_protocol::ParseEnvelope(text_);
  }
  QString text_;
  int sent = 0;
  int next_id = 0;
};

struct PtyPair {
  int master = -1;
  QString slave;
  bool Open() {
    master = posix_openpt(O_RDWR | O_NOCTTY);
    if (master < 0) return false;
    if (grantpt(master) != 0 || unlockpt(master) != 0) return false;
    slave = QString::fromLocal8Bit(ptsname(master));
    return true;
  }
  QByteArray Read(int timeout_ms) {
    struct pollfd pfd {
      master, POLLIN, 0
    };
    if (poll(&pfd, 1, timeout_ms) <= 0) return {};
    char buffer[256];
    const ssize_t n = ::read(master, buffer, sizeof(buffer));
    return n > 0 ? QByteArray(buffer, static_cast<int>(n)) : QByteArray();
  }
  ~PtyPair() {
    if (master >= 0) ::close(master);
  }
};

RobotConfig PtyConfig(const QString& slave, int deadman_ms = 100) {
  RobotConfig config;
  config.port = slave;
  config.move_template = QStringLiteral("M {x} {z}\n");
  config.stop_template = QStringLiteral("S\n");
  config.deadman_ms = deadman_ms;
  return config;
}

}  // namespace

class TestRobotAgent : public QObject {
  Q_OBJECT
 private slots:
  void MoveWritesFrameAndAcks();
  void DuplicateSeqDoesNotRewrite();
  void DeadmanWritesStop();
  void StopWritesStop();
  void InvalidConfigAcksFailure();
  void DcCloseStopsAndCloses();
  void LogsMoveStopAndSerial();
};

void TestRobotAgent::MoveWritesFrameAndAcks() {
  PtyPair pty;
  QVERIFY(pty.Open());
  FakeSink sink;
  RobotAgent agent(&sink);
  agent.Configure(PtyConfig(pty.slave));
  agent.SetDcOpen(true);
  QVERIFY(agent.HandleDcMessage(robot_protocol::ToText(
      robot_protocol::MakeMove(1, 300, -200))));
  QCOMPARE(pty.Read(500), QByteArray("M 300 -200\n"));
  const QJsonObject ack = sink.LastRobot();
  QCOMPARE(ack.value("ack").toInt(), 1);
  QVERIFY(ack.value("ok").toBool());
  QVERIFY(ack.value("serial").toBool());
}

void TestRobotAgent::DuplicateSeqDoesNotRewrite() {
  PtyPair pty;
  QVERIFY(pty.Open());
  FakeSink sink;
  RobotAgent agent(&sink);
  agent.Configure(PtyConfig(pty.slave, 500));
  agent.SetDcOpen(true);
  const QString text = robot_protocol::ToText(
      robot_protocol::MakeMove(2, 100, 0));
  QVERIFY(agent.HandleDcMessage(text));
  QCOMPARE(pty.Read(500), QByteArray("M 100 0\n"));
  QVERIFY(agent.HandleDcMessage(text));
  QVERIFY(pty.Read(120).isEmpty());
  QVERIFY(sink.LastRobot().value("ok").toBool());
}

void TestRobotAgent::DeadmanWritesStop() {
  PtyPair pty;
  QVERIFY(pty.Open());
  FakeSink sink;
  RobotAgent agent(&sink);
  agent.Configure(PtyConfig(pty.slave, 100));
  agent.SetDcOpen(true);
  QVERIFY(agent.HandleDcMessage(robot_protocol::ToText(
      robot_protocol::MakeMove(3, 200, 0))));
  QCOMPARE(pty.Read(500), QByteArray("M 200 0\n"));
  QTest::qWait(200);
  QCOMPARE(pty.Read(500), QByteArray("S\n"));
}

void TestRobotAgent::StopWritesStop() {
  PtyPair pty;
  QVERIFY(pty.Open());
  FakeSink sink;
  RobotAgent agent(&sink);
  agent.Configure(PtyConfig(pty.slave, 500));
  agent.SetDcOpen(true);
  QVERIFY(agent.HandleDcMessage(robot_protocol::ToText(
      robot_protocol::MakeMove(4, 100, 0))));
  QCOMPARE(pty.Read(500), QByteArray("M 100 0\n"));
  QVERIFY(agent.HandleDcMessage(robot_protocol::ToText(
      robot_protocol::MakeStop(5))));
  QCOMPARE(pty.Read(500), QByteArray("S\n"));
  QVERIFY(sink.LastRobot().value("ok").toBool());
}

void TestRobotAgent::InvalidConfigAcksFailure() {
  FakeSink sink;
  RobotAgent agent(&sink);
  RobotConfig config;
  config.mode = QStringLiteral("binary");
  config.error = QStringLiteral("unsupported mode: binary");
  agent.Configure(config);
  agent.SetDcOpen(true);
  QVERIFY(agent.HandleDcMessage(robot_protocol::ToText(
      robot_protocol::MakeMove(6, 100, 0))));
  const QJsonObject ack = sink.LastRobot();
  QVERIFY(!ack.value("ok").toBool());
  QVERIFY(!ack.value("serial").toBool());
}

void TestRobotAgent::DcCloseStopsAndCloses() {
  PtyPair pty;
  QVERIFY(pty.Open());
  FakeSink sink;
  RobotAgent agent(&sink);
  agent.Configure(PtyConfig(pty.slave, 500));
  agent.SetDcOpen(true);
  QVERIFY(agent.HandleDcMessage(robot_protocol::ToText(
      robot_protocol::MakeMove(7, 100, 0))));
  QCOMPARE(pty.Read(500), QByteArray("M 100 0\n"));
  agent.SetDcOpen(false);
  QCOMPARE(pty.Read(500), QByteArray("S\n"));
  QVERIFY(agent.HandleDcMessage(robot_protocol::ToText(
      robot_protocol::MakeMove(8, 100, 0))));
  QVERIFY(!sink.LastRobot().value("ok").toBool());
}


void TestRobotAgent::LogsMoveStopAndSerial() {
  PtyPair pty;
  QVERIFY(pty.Open());
  FakeSink sink;
  RobotAgent agent(&sink);
  QVector<QString> logs;
  connect(&agent, &RobotAgent::eventReceived, this,
          [&](const QJsonObject& e) {
            if (e.value("event").toString() == "dc.robot") {
              logs.append(e.value("msg").toString());
            }
          });
  agent.Configure(PtyConfig(pty.slave, 500));
  agent.SetDcOpen(true);
  QVERIFY(agent.HandleDcMessage(robot_protocol::ToText(
      robot_protocol::MakeMove(1, 100, 0))));
  QVERIFY(agent.HandleDcMessage(robot_protocol::ToText(
      robot_protocol::MakeStop(2))));
  bool serial_log = false;
  bool move_log = false;
  bool stop_log = false;
  for (const QString& line : logs) {
    if (line.contains(QStringLiteral("串口已打开"))) serial_log = true;
    if (line.contains(QStringLiteral("收到 move"))) move_log = true;
    if (line.contains(QStringLiteral("收到 stop"))) stop_log = true;
  }
  QVERIFY(serial_log);
  QVERIFY(move_log);
  QVERIFY(stop_log);
}

QTEST_GUILESS_MAIN(TestRobotAgent)
#include "tst_robot_agent.moc"
