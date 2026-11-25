#include "robot_serial.h"

#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtGlobal>

#include <cerrno>
#include <cmath>
#include <cstring>

#include <fcntl.h>
#include <termios.h>
#include <unistd.h>

namespace {

QString Unescape(const QString& value) {
  QString out;
  out.reserve(value.size());
  for (int i = 0; i < value.size(); ++i) {
    const QChar ch = value.at(i);
    if (ch == QLatin1Char('\\') && i + 1 < value.size()) {
      const QChar next = value.at(i + 1);
      if (next == QLatin1Char('n')) {
        out.append(QLatin1Char('\n'));
        ++i;
        continue;
      }
      if (next == QLatin1Char('r')) {
        out.append(QLatin1Char('\r'));
        ++i;
        continue;
      }
      if (next == QLatin1Char('t')) {
        out.append(QLatin1Char('\t'));
        ++i;
        continue;
      }
    }
    out.append(ch);
  }
  return out;
}

QString ExpandTemplate(const QString& templ, int x, int z, int seq) {
  QString out = templ;
  out.replace(QStringLiteral("{x}"), QString::number(x));
  out.replace(QStringLiteral("{z}"), QString::number(z));
  out.replace(QStringLiteral("{seq}"), QString::number(seq));
  out.replace(QStringLiteral("{speed}"),
              QString::number(qMax(qAbs(x), qAbs(z))));
  return out;
}

int ClampScale(int value, double scale, int max_value) {
  int scaled = static_cast<int>(std::lround(value * scale));
  if (scaled > max_value) scaled = max_value;
  if (scaled < -max_value) scaled = -max_value;
  return scaled;
}

speed_t BaudToSpeed(int baud) {
  switch (baud) {
    case 9600: return B9600;
    case 19200: return B19200;
    case 38400: return B38400;
    case 57600: return B57600;
    case 115200: return B115200;
    case 230400: return B230400;
#ifdef B460800
    case 460800: return B460800;
#endif
#ifdef B921600
    case 921600: return B921600;
#endif
    default: return 0;
  }
}

}  // namespace

RobotConfig LoadRobotConfig() {
  RobotConfig config;
  QString path = QString::fromUtf8(qgetenv("WEBRTC_ROBOT_CONFIG"));
  if (path.isEmpty()) {
    path = QCoreApplication::applicationDirPath() +
           QStringLiteral("/robot.json");
  }
  QFile file(path);
  if (file.exists()) {
    if (!file.open(QIODevice::ReadOnly)) {
      config.error = QStringLiteral("cannot open %1").arg(path);
    } else {
      QJsonParseError parse_error{};
      const QJsonDocument doc =
          QJsonDocument::fromJson(file.readAll(), &parse_error);
      if (parse_error.error != QJsonParseError::NoError || !doc.isObject()) {
        config.error =
            QStringLiteral("invalid robot.json: %1").arg(parse_error.errorString());
      } else {
        const QJsonObject o = doc.object();
        config.port = o.value("port").toString(config.port);
        config.baud = o.value("baud").toInt(config.baud);
        config.data_bits = o.value("data_bits").toInt(config.data_bits);
        config.parity = o.value("parity").toString(config.parity);
        config.stop_bits = o.value("stop_bits").toInt(config.stop_bits);
        config.mode = o.value("mode").toString(config.mode);
        config.move_template = Unescape(
            o.value("move_template").toString(config.move_template));
        config.stop_template = Unescape(
            o.value("stop_template").toString(config.stop_template));
        config.x_scale = o.value("x_scale").toDouble(config.x_scale);
        config.z_scale = o.value("z_scale").toDouble(config.z_scale);
        config.max_x = o.value("max_x").toInt(config.max_x);
        config.max_z = o.value("max_z").toInt(config.max_z);
        config.heartbeat_ms =
            o.value("heartbeat_ms").toInt(config.heartbeat_ms);
        config.deadman_ms = o.value("deadman_ms").toInt(config.deadman_ms);
        if (config.mode != QStringLiteral("ascii")) {
          config.error =
              QStringLiteral("unsupported mode: %1").arg(config.mode);
        }
        if (config.baud <= 0 || config.max_x <= 0 || config.max_z <= 0) {
          config.error = QStringLiteral("invalid baud/max_x/max_z");
        }
      }
    }
  }
  const QString tty = QString::fromUtf8(qgetenv("WEBRTC_ROBOT_TTY"));
  if (!tty.isEmpty()) config.port = tty;
  const QString baud = QString::fromUtf8(qgetenv("WEBRTC_ROBOT_BAUD"));
  if (!baud.isEmpty()) {
    bool ok = false;
    const int parsed = baud.toInt(&ok);
    if (ok && parsed > 0) config.baud = parsed;
  }
  return config;
}

QByteArray BuildMoveFrame(const RobotConfig& config, int x, int z, int seq) {
  const int sx = ClampScale(x, config.x_scale, config.max_x);
  const int sz = ClampScale(z, config.z_scale, config.max_z);
  return ExpandTemplate(config.move_template, sx, sz, seq).toUtf8();
}

QByteArray BuildStopFrame(const RobotConfig& config, int seq) {
  return ExpandTemplate(config.stop_template, 0, 0, seq).toUtf8();
}

RobotSerial::~RobotSerial() { Close(); }

bool RobotSerial::Open(const RobotConfig& config, QString* error) {
  Close();
  if (!config.valid()) {
    if (error != nullptr) *error = config.error;
    return false;
  }
  const speed_t speed = BaudToSpeed(config.baud);
  if (speed == 0) {
    if (error != nullptr) {
      *error = QStringLiteral("unsupported baud: %1").arg(config.baud);
    }
    return false;
  }
  const int fd = ::open(config.port.toUtf8().constData(),
                        O_RDWR | O_NOCTTY | O_CLOEXEC);
  if (fd < 0) {
    if (error != nullptr) {
      *error = QStringLiteral("open %1: %2")
                   .arg(config.port, QString::fromLocal8Bit(strerror(errno)));
    }
    return false;
  }
  struct termios tio {};
  if (tcgetattr(fd, &tio) != 0) {
    if (error != nullptr) {
      *error = QStringLiteral("tcgetattr: %1")
                   .arg(QString::fromLocal8Bit(strerror(errno)));
    }
    ::close(fd);
    return false;
  }
  cfmakeraw(&tio);
  tio.c_cflag |= CLOCAL | CREAD;
  tio.c_cflag &= ~CRTSCTS;
  tio.c_cflag &= ~CSTOPB;
  if (config.stop_bits == 2) tio.c_cflag |= CSTOPB;
  tio.c_cflag &= ~CSIZE;
  switch (config.data_bits) {
    case 5: tio.c_cflag |= CS5; break;
    case 6: tio.c_cflag |= CS6; break;
    case 7: tio.c_cflag |= CS7; break;
    default: tio.c_cflag |= CS8; break;
  }
  tio.c_cflag &= ~(PARENB | PARODD);
  if (config.parity == QStringLiteral("even")) {
    tio.c_cflag |= PARENB;
  } else if (config.parity == QStringLiteral("odd")) {
    tio.c_cflag |= PARENB | PARODD;
  }
  tio.c_cc[VMIN] = 0;
  tio.c_cc[VTIME] = 0;
  cfsetispeed(&tio, speed);
  cfsetospeed(&tio, speed);
  if (tcsetattr(fd, TCSANOW, &tio) != 0) {
    if (error != nullptr) {
      *error = QStringLiteral("tcsetattr: %1")
                   .arg(QString::fromLocal8Bit(strerror(errno)));
    }
    ::close(fd);
    return false;
  }
  tcflush(fd, TCIOFLUSH);
  fd_ = fd;
  path_ = config.port;
  return true;
}

bool RobotSerial::Write(const QByteArray& frame, QString* error) {
  if (fd_ < 0) {
    if (error != nullptr) *error = QStringLiteral("serial not open");
    return false;
  }
  qint64 written = 0;
  while (written < frame.size()) {
    const ssize_t n =
        ::write(fd_, frame.constData() + written, frame.size() - written);
    if (n < 0) {
      if (errno == EINTR) continue;
      if (error != nullptr) {
        *error = QStringLiteral("write: %1")
                     .arg(QString::fromLocal8Bit(strerror(errno)));
      }
      return false;
    }
    written += n;
  }
  return true;
}

void RobotSerial::Close() {
  if (fd_ >= 0) {
    ::close(fd_);
    fd_ = -1;
  }
  path_.clear();
}
