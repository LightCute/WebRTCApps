#include <QtTest>

#include "device_label.h"

class TestDeviceLabel : public QObject {
  Q_OBJECT
 private slots:
  void v4l2UsesBusPort();
  void longAudioIdUsesStableShortHash();
  void labelCombinesNameAndId();
  void emptyNameFallsBackToId();
};

void TestDeviceLabel::v4l2UsesBusPort() {
  QCOMPARE(ShortDeviceId(QStringLiteral("v4l2:usb-0000:00:14.0-11.2")),
           QStringLiteral("11.2"));
}

void TestDeviceLabel::longAudioIdUsesStableShortHash() {
  const QString id =
      QStringLiteral("alsa_input.usb-Jieli_Technology_USB_MIC_4150-00.mono");
  const QString first = ShortDeviceId(id);
  const QString second = ShortDeviceId(id);
  QCOMPARE(first, second);
  QVERIFY(first.startsWith(QLatin1Char('#')));
  QCOMPARE(first.size(), 7);
  QVERIFY(ShortDeviceId(QStringLiteral("alsa_input.other")) != first);
}

void TestDeviceLabel::labelCombinesNameAndId() {
  QCOMPARE(DeviceLabel(QStringLiteral("USB Camera"),
                       QStringLiteral("v4l2:usb-0000:00:14.0-11.2")),
           QStringLiteral("USB Camera · 11.2"));
}

void TestDeviceLabel::emptyNameFallsBackToId() {
  QCOMPARE(DeviceLabel(QString(), QStringLiteral("synthetic")),
           QStringLiteral("synthetic"));
}

QTEST_MAIN(TestDeviceLabel)
#include "tst_device_label.moc"
