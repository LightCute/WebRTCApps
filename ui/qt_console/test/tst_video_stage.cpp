#include <QtTest>

#include <QLabel>
#include <QPushButton>
#include <QSignalSpy>

#include "video_stage.h"

class TestVideoStage : public QObject {
  Q_OBJECT
 private slots:
  void startsDisconnected();
  void showsRemoteChannel();
  void clearsRemote();
  void showsLocalChannel();
  void copyButtonEmitsName();
};

void TestVideoStage::startsDisconnected() {
  VideoStage stage;
  auto* text = stage.findChild<QLabel*>(QStringLiteral("remoteStageText"));
  auto* name = stage.findChild<QLabel*>(QStringLiteral("remoteShmName"));
  auto* copy = stage.findChild<QPushButton*>(QStringLiteral("remoteCopy"));
  QVERIFY(text && name && copy);
  QVERIFY(text->text().contains(QStringLiteral("未接入")));
  QVERIFY(name->text().isEmpty());
  QVERIFY(copy->isHidden());
}

void TestVideoStage::showsRemoteChannel() {
  VideoStage stage;
  stage.setRemoteChannel(QStringLiteral("/wc_video_remote_a"), true);
  auto* text = stage.findChild<QLabel*>(QStringLiteral("remoteStageText"));
  auto* name = stage.findChild<QLabel*>(QStringLiteral("remoteShmName"));
  auto* copy = stage.findChild<QPushButton*>(QStringLiteral("remoteCopy"));
  QCOMPARE(text->text(), QStringLiteral("已就绪"));
  QCOMPARE(name->text(), QStringLiteral("/wc_video_remote_a"));
  QVERIFY(!copy->isHidden());
}

void TestVideoStage::clearsRemote() {
  VideoStage stage;
  stage.setRemoteChannel(QStringLiteral("/wc_video_remote_a"), true);
  stage.clearRemote();
  auto* text = stage.findChild<QLabel*>(QStringLiteral("remoteStageText"));
  auto* name = stage.findChild<QLabel*>(QStringLiteral("remoteShmName"));
  QVERIFY(text->text().contains(QStringLiteral("未接入")));
  QVERIFY(name->text().isEmpty());
}

void TestVideoStage::showsLocalChannel() {
  VideoStage stage;
  stage.setLocalChannel(QStringLiteral("/wc_video_local_b"), true);
  auto* name = stage.findChild<QLabel*>(QStringLiteral("localShmName"));
  auto* copy = stage.findChild<QPushButton*>(QStringLiteral("localCopy"));
  QCOMPARE(name->text(), QStringLiteral("/wc_video_local_b"));
  QVERIFY(!copy->isHidden());
  stage.clearLocal();
  QVERIFY(name->text().isEmpty());
  QVERIFY(copy->isHidden());
}

void TestVideoStage::copyButtonEmitsName() {
  VideoStage stage;
  stage.setRemoteChannel(QStringLiteral("/wc_video_remote_a"), true);
  auto* copy = stage.findChild<QPushButton*>(QStringLiteral("remoteCopy"));
  QSignalSpy spy(&stage, &VideoStage::copyRequested);
  QTest::mouseClick(copy, Qt::LeftButton);
  QCOMPARE(spy.count(), 1);
  QCOMPARE(spy.at(0).at(0).toString(),
           QStringLiteral("/wc_video_remote_a"));
}

QTEST_MAIN(TestVideoStage)
#include "tst_video_stage.moc"
