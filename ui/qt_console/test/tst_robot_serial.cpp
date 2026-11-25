#include <QtTest>

#include <QFile>
#include <QTemporaryDir>

#include "robot/robot_serial.h"

#include <cerrno>
#include <cstring>

#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <unistd.h>

namespace {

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
    if (n <= 0) return {};
    return QByteArray(buffer, static_cast<int>(n));
  }

  ~PtyPair() {
    if (master >= 0) ::close(master);
  }
};

RobotConfig PtyConfig(const QString& slave, int deadman_ms = 300) {
  RobotConfig config;
  config.port = slave;
  config.baud = 115200;
  config.move_template = QStringLiteral("M {x} {z}\n");
  config.stop_template = QStringLiteral("S\n");
  config.deadman_ms = deadman_ms;
  return config;
}

}  // namespace

class TestRobotSerial : public QObject {
  Q_OBJECT
 private slots:
  void BuildMoveFrame();
  void BuildStopFrame();
  void ScaleAndClamp();
  void OpenAndWritePty();
  void BadPathReportsError();
  void ConfigFromFile();
};

void TestRobotSerial::BuildMoveFrame() {
  RobotConfig config;
  QCOMPARE(::BuildMoveFrame(config, 300, -200, 7),
           QByteArray("M 300 -200\n"));
}

void TestRobotSerial::BuildStopFrame() {
  RobotConfig config;
  QCOMPARE(::BuildStopFrame(config, 8), QByteArray("S\n"));
}

void TestRobotSerial::ScaleAndClamp() {
  RobotConfig config;
  config.x_scale = 0.1;
  config.z_scale = 2.0;
  config.max_x = 50;
  config.max_z = 500;
  QCOMPARE(::BuildMoveFrame(config, 1000, 400, 1),
           QByteArray("M 50 500\n"));
}

void TestRobotSerial::OpenAndWritePty() {
  PtyPair pty;
  QVERIFY(pty.Open());
  RobotSerial serial;
  QString error;
  QVERIFY2(serial.Open(PtyConfig(pty.slave), &error), qPrintable(error));
  QVERIFY(serial.Write(QByteArray("M 300 0\n"), &error));
  QCOMPARE(pty.Read(500), QByteArray("M 300 0\n"));
  serial.Close();
  QVERIFY(!serial.isOpen());
}

void TestRobotSerial::BadPathReportsError() {
  RobotSerial serial;
  QString error;
  QVERIFY(!serial.Open(PtyConfig("/tmp/does-not-exist-robot"), &error));
  QVERIFY(!error.isEmpty());
}

void TestRobotSerial::ConfigFromFile() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.filePath("robot.json");
  QFile file(path);
  QVERIFY(file.open(QIODevice::WriteOnly));
  file.write(R"({"port":"/dev/ttyS9","baud":57600,
                 "move_template":"MOV {x} {z}\\n","max_x":500})");
  file.close();
  qputenv("WEBRTC_ROBOT_CONFIG", path.toUtf8());
  qputenv("WEBRTC_ROBOT_TTY", "/tmp/robot-tty");
  const RobotConfig config = LoadRobotConfig();
  qunsetenv("WEBRTC_ROBOT_CONFIG");
  qunsetenv("WEBRTC_ROBOT_TTY");
  QVERIFY(config.valid());
  QCOMPARE(config.baud, 57600);
  QCOMPARE(config.port, QStringLiteral("/tmp/robot-tty"));
  QCOMPARE(config.max_x, 500);
  QCOMPARE(::BuildMoveFrame(config, 1000, 0, 1), QByteArray("MOV 500 0\n"));
}

QTEST_GUILESS_MAIN(TestRobotSerial)
#include "tst_robot_serial.moc"
