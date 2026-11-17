#include "device_label.h"

namespace {

// 稳定 FNV-1a（不用 qHash：Qt5 的 qHash 每进程随机化，跨会话不稳定）。
quint32 Fnv1a(const QString& text) {
  quint32 hash = 2166136261u;
  for (const QChar ch : text) {
    hash ^= static_cast<quint32>(ch.unicode());
    hash *= 16777619u;
  }
  return hash;
}

}  // namespace

QString ShortDeviceId(const QString& id) {
  if (id.startsWith(QStringLiteral("v4l2:"))) {
    // bus_info 形如 usb-0000:00:14.0-11.2，端口链最能区分物理口。
    const QString bus = id.mid(5);
    const int dash = bus.lastIndexOf(QLatin1Char('-'));
    if (dash >= 0 && dash + 1 < bus.size()) {
      const QString port = bus.mid(dash + 1);
      if (!port.isEmpty() && port.size() <= 16) return port;
    }
    const int slash = bus.lastIndexOf(QLatin1Char('/'));
    if (slash >= 0 && slash + 1 < bus.size()) {
      const QString tail = bus.mid(slash + 1);
      if (!tail.isEmpty() && tail.size() <= 16) return tail;
    }
  }
  if (id.size() <= 16) return id;
  return QStringLiteral("#%1").arg(Fnv1a(id) & 0xffffffu, 6, 16, QLatin1Char('0'));
}

QString DeviceLabel(const QString& name, const QString& id) {
  const QString short_id = ShortDeviceId(id);
  if (name.isEmpty()) return id;
  if (short_id.isEmpty() || short_id == name) return name;
  return name + QStringLiteral(" · ") + short_id;
}
