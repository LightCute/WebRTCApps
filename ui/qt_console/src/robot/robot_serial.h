#ifndef QT_CONSOLE_ROBOT_SERIAL_H_
#define QT_CONSOLE_ROBOT_SERIAL_H_

#include <QByteArray>
#include <QString>

// 机器人底盘串口配置与帧构造（ASCII 模板）。
struct RobotConfig {
  QString port = QStringLiteral("/dev/ttyS9");
  int baud = 115200;
  int data_bits = 8;
  QString parity = QStringLiteral("none");
  int stop_bits = 1;
  QString mode = QStringLiteral("ascii");
  QString move_template = QStringLiteral("M {x} {z}\n");
  QString stop_template = QStringLiteral("S\n");
  double x_scale = 1.0;
  double z_scale = 1.0;
  int max_x = 1000;
  int max_z = 1000;
  int heartbeat_ms = 100;
  int deadman_ms = 300;
  QString error;  // 非空表示配置无效

  bool valid() const { return error.isEmpty(); }
};

// 读取配置；文件不存在返回默认值；环境变量覆盖端口/波特率/路径。
RobotConfig LoadRobotConfig();
// 纯函数：模板替换与缩放（QtTest 直接测）。
QByteArray BuildMoveFrame(const RobotConfig& config, int x, int z, int seq);
QByteArray BuildStopFrame(const RobotConfig& config, int seq);

// POSIX termios 串口。测试可指向 pty slave。
class RobotSerial {
 public:
  ~RobotSerial();

  bool Open(const RobotConfig& config, QString* error);
  bool Write(const QByteArray& frame, QString* error);
  void Close();
  bool isOpen() const { return fd_ >= 0; }
  QString path() const { return path_; }

 private:
  int fd_ = -1;
  QString path_;
};

#endif  // QT_CONSOLE_ROBOT_SERIAL_H_
