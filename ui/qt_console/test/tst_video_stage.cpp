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
  void renderTogglesAreIndependent();
};

void TestVideoStage::startsDisconnected() {
  VideoStage stage;
  auto* text = stage.findChild<QLabel*>(QStringLiteral("remoteStageText"));
  auto* name = stage.findChild<QLabel*>(QStringLiteral("remoteShmName"));
  auto* copy = stage.findChild<QPushButton*>(QStringLiteral("remoteCopy"));
  QVERIFY(text && name && copy);
  QVERIFY(text->text().contains(QStringLiteral("未接入")));
  QVERIFY(name->text().contains(QStringLiteral("未接入")));
  QVERIFY(copy->isHidden());
  QVERIFY(stage.remoteRenderEnabled());
  QVERIFY(stage.localRenderEnabled());
}

void TestVideoStage::showsRemoteChannel() {
  VideoStage stage;
  stage.setRemoteChannel(QStringLiteral("/wc_video_remote_a"), true);
  auto* text = stage.findChild<QLabel*>(QStringLiteral("remoteStageText"));
  auto* name = stage.findChild<QLabel*>(QStringLiteral("remoteShmName"));
  auto* copy = stage.findChild<QPushButton*>(QStringLiteral("remoteCopy"));
  QVERIFY(name->text().contains(QStringLiteral("/wc_video_remote_a")));
  QVERIFY(!copy->isHidden());
  // 有段且渲染开启：占位文字让位给视频控件。
  QVERIFY(text->isHidden());
}

void TestVideoStage::clearsRemote() {
  VideoStage stage;
  stage.setRemoteChannel(QStringLiteral("/wc_video_remote_a"), true);
  stage.clearRemote();
  auto* text = stage.findChild<QLabel*>(QStringLiteral("remoteStageText"));
  auto* name = stage.findChild<QLabel*>(QStringLiteral("remoteShmName"));
  QVERIFY(text->text().contains(QStringLiteral("未接入")));
  QVERIFY(name->text().contains(QStringLiteral("未接入")));
}

void TestVideoStage::showsLocalChannel() {
  VideoStage stage;
  stage.setLocalChannel(QStringLiteral("/wc_video_local_b"), true);
  auto* name = stage.findChild<QLabel*>(QStringLiteral("localShmName"));
  auto* copy = stage.findChild<QPushButton*>(QStringLiteral("localCopy"));
  QVERIFY(name->text().contains(QStringLiteral("/wc_video_local_b")));
  QVERIFY(!copy->isHidden());
  stage.clearLocal();
  QVERIFY(name->text().contains(QStringLiteral("未接入")));
  QVERIFY(copy->isHidden());
}

void TestVideoStage::renderTogglesAreIndependent() {
  VideoStage stage;
  stage.setRemoteChannel(QStringLiteral("/wc_video_remote_a"), true);
  stage.setLocalChannel(QStringLiteral("/wc_video_local_b"), true);

  stage.setRemoteRenderEnabled(false);
  auto* remote_text =
      stage.findChild<QLabel*>(QStringLiteral("remoteStageText"));
  auto* local_text = stage.findChild<QLabel*>(QStringLiteral("localPipText"));
  QVERIFY(!stage.remoteRenderEnabled());
  QVERIFY(stage.localRenderEnabled());
  QVERIFY(!remote_text->isHidden());
  QVERIFY(remote_text->text().contains(QStringLiteral("远端渲染已关闭")));
  QVERIFY(local_text->isHidden());
  QVERIFY(!stage.remoteStats().attached);

  stage.setRemoteRenderEnabled(true);
  stage.setLocalRenderEnabled(false);
  QVERIFY(local_text->text().contains(QStringLiteral("本地渲染已关闭")));
  QVERIFY(!local_text->isHidden());
  QVERIFY(!stage.localStats().attached);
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
