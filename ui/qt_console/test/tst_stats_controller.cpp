#include <QtTest>

#include <QJsonDocument>
#include <QJsonObject>
#include <QPair>
#include <QVector>

#include "stats_controller.h"

namespace {
QJsonObject Event(const char* json) {
  return QJsonDocument::fromJson(QByteArray(json)).object();
}
}  // namespace

class TestStatsController : public QObject {
  Q_OBJECT
 private slots:
  void videoOnOffSendsCommands();
  void intervalChangeResends();
  void sampleMakesFreshThenExpires();
  void reconnectRestoresRequestedState();
  void disconnectClearsFreshness();
};

void TestStatsController::videoOnOffSendsCommands() {
  StatsController controller;
  QVector<QPair<QString, QVariantMap>> sent;
  controller.setSender([&sent](const QString& cmd, const QVariantMap& params) {
    sent.append({cmd, params});
    return true;
  });

  controller.setVideoContinuous(true, 1000);
  QCOMPARE(sent.size(), 1);
  QCOMPARE(sent.at(0).first, QStringLiteral("set_video_stats"));
  QCOMPARE(sent.at(0).second.value("enabled").toBool(), true);
  QCOMPARE(sent.at(0).second.value("interval_ms").toInt(), 1000);

  controller.setVideoContinuous(false, 1000);
  QCOMPARE(sent.size(), 2);
  QCOMPARE(sent.at(1).second.value("enabled").toBool(), false);
  QVERIFY(!controller.videoContinuous());
}

void TestStatsController::intervalChangeResends() {
  StatsController controller;
  QVector<QPair<QString, QVariantMap>> sent;
  controller.setSender([&sent](const QString& cmd, const QVariantMap& params) {
    sent.append({cmd, params});
    return true;
  });
  controller.setVideoContinuous(true, 1000);
  controller.setVideoContinuous(true, 2000);
  QCOMPARE(sent.size(), 2);
  QCOMPARE(sent.at(1).second.value("interval_ms").toInt(), 2000);
}

void TestStatsController::sampleMakesFreshThenExpires() {
  StatsController controller;
  controller.setAudioContinuous(true, 100);
  QVERIFY(!controller.audioFresh());

  controller.OnEvent(Event(R"({"event":"audio_stats","enabled":true})"));
  QVERIFY(controller.audioFresh());
  QVERIFY(controller.audioAgeMs() >= 0);

  QTest::qWait(450);
  QVERIFY(!controller.audioFresh());
}

void TestStatsController::reconnectRestoresRequestedState() {
  StatsController controller;
  QVector<QString> sent;
  controller.setSender([&sent](const QString& cmd, const QVariantMap& params) {
    sent.append(cmd + (params.value("enabled").toBool() ? ":on" : ":off"));
    return true;
  });
  controller.setVideoContinuous(true, 1000);
  controller.setAudioContinuous(true, 2000);
  sent.clear();
  controller.OnConnected();
  QCOMPARE(sent.size(), 2);
  QVERIFY(sent.contains(QStringLiteral("set_video_stats:on")));
  QVERIFY(sent.contains(QStringLiteral("set_audio_stats:on")));
}

void TestStatsController::disconnectClearsFreshness() {
  StatsController controller;
  controller.setVideoContinuous(true, 1000);
  controller.OnEvent(Event(R"({"event":"video_stats","fps":30})"));
  QVERIFY(controller.videoFresh());
  controller.OnDisconnected();
  QVERIFY(!controller.videoFresh());
  QCOMPARE(controller.videoAgeMs(), -1);
}

QTEST_MAIN(TestStatsController)
#include "tst_stats_controller.moc"
