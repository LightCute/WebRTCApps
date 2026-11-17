#ifndef QT_CONSOLE_DEVICE_LABEL_H_
#define QT_CONSOLE_DEVICE_LABEL_H_

#include <QString>

// 设备显示名：name 唯一性不可靠（同型号同名），统一追加稳定短 id。
QString ShortDeviceId(const QString& id);

// "USB Camera · 11.2"；name 为空时退回 id。
QString DeviceLabel(const QString& name, const QString& id);

#endif  // QT_CONSOLE_DEVICE_LABEL_H_
