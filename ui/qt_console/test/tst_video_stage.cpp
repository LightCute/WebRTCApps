#include <QtTest>

#include <QLabel>
#include <QPushButton>
#include <QSignalSpy>

#include "video_stage.h"
#include "video_widget.h"

class TestVideoStage : public QObject {
  Q_OBJECT
 private slots:
  void startsDisconnected();
  void showsRemoteChannel();
  void clearsRemote();
  void showsSingleLocalAsMain();
  void copyButtonEmitsMainName();
  void swapsMainAndPip();
  void pipHiddenWhenDisabled();
  void pipGeometryFollowsStage();
};

void TestVideoStage::startsDisconnected() {
  VideoStage stage;
  auto* text = stage.findChild<QLabel*>(QStringLiteral("remoteStageText"));
  auto* swap = stage.findChild<QPushButton*>(QStringLiteral("swapViewsButton"));
  auto* copy = stage.findChild<QPushButton*>(QStringLiteral("copyShmButton"));
  QVERIFY(text && swap && copy);
  QVERIFY(text->text().contains(QStringLiteral("等待后端渲染段")));
  QVERIFY(swap->isHidden());
  QVERIFY(copy->isHidden());
  QVERIFY(stage.remoteRenderEnabled());
  QVERIFY(stage.localRenderEnabled());
  QCOMPARE(stage.mainChannel(), QStringLiteral("remote"));
}

void TestVideoStage::showsRemoteChannel() {
  VideoStage stage;
  stage.setRemoteChannel(QStringLiteral("/wc_video_remote_a"), true);
  auto* text = stage.findChild<QLabel*>(QStringLiteral("remoteStageText"));
  auto* copy = stage.findChild<QPushButton*>(QStringLiteral("copyShmButton"));
  QVERIFY(text->isHidden());
  QVERIFY(!copy->isHidden());
  QCOMPARE(stage.mainChannel(), QStringLiteral("remote"));
}

void TestVideoStage::clearsRemote() {
  VideoStage stage;
  stage.setRemoteChannel(QStringLiteral("/wc_video_remote_a"), true);
  stage.clearRemote();
  auto* text = stage.findChild<QLabel*>(QStringLiteral("remoteStageText"));
  QVERIFY(!text->isHidden());
  QVERIFY(text->text().contains(QStringLiteral("等待后端渲染段")));
}

void TestVideoStage::showsSingleLocalAsMain() {
  VideoStage stage;
  stage.setLocalChannel(QStringLiteral("/wc_video_local_b"), true);
  auto* local_text = stage.findChild<QLabel*>(QStringLiteral("localPipText"));
  auto* pip_frame = stage.findChild<QWidget*>(QStringLiteral("pipFrame"));
  QCOMPARE(stage.mainChannel(), QStringLiteral("local"));
  QVERIFY(local_text->isHidden());
  QVERIFY(pip_frame->isHidden());
}

void TestVideoStage::copyButtonEmitsMainName() {
  VideoStage stage;
  stage.setLocalChannel(QStringLiteral("/wc_video_local_b"), true);
  auto* copy = stage.findChild<QPushButton*>(QStringLiteral("copyShmButton"));
  QSignalSpy spy(&stage, &VideoStage::copyRequested);
  copy->click();
  QCOMPARE(spy.count(), 1);
  QCOMPARE(spy.at(0).at(0).toString(),
           QStringLiteral("/wc_video_local_b"));
}

void TestVideoStage::swapsMainAndPip() {
  VideoStage stage;
  stage.setRemoteChannel(QStringLiteral("/wc_video_remote_a"), true);
  stage.setLocalChannel(QStringLiteral("/wc_video_local_b"), true);
  auto* swap = stage.findChild<QPushButton*>(QStringLiteral("swapViewsButton"));
  QVERIFY(!swap->isHidden());
  QCOMPARE(stage.mainChannel(), QStringLiteral("remote"));

  QTest::mouseClick(swap, Qt::LeftButton);
  QCOMPARE(stage.mainChannel(), QStringLiteral("local"));
  QSignalSpy spy(&stage, &VideoStage::copyRequested);
  stage.findChild<QPushButton*>(QStringLiteral("copyShmButton"))->click();
  QCOMPARE(spy.count(), 1);
  QCOMPARE(spy.at(0).at(0).toString(),
           QStringLiteral("/wc_video_local_b"));
}

void TestVideoStage::pipHiddenWhenDisabled() {
  VideoStage stage;
  stage.setRemoteChannel(QStringLiteral("/wc_video_remote_a"), true);
  stage.setLocalChannel(QStringLiteral("/wc_video_local_b"), true);
  auto* local_view = stage.findChild<VideoWidget*>(QStringLiteral("localVideo"));
  QVERIFY(!local_view->isHidden());

  stage.setLocalRenderEnabled(false);
  QVERIFY(local_view->isHidden());
  QVERIFY(stage.findChild<QWidget*>(QStringLiteral("pipFrame"))->isHidden());
  QCOMPARE(stage.mainChannel(), QStringLiteral("remote"));
  QVERIFY(stage.findChild<QPushButton*>(QStringLiteral("swapViewsButton"))
              ->isHidden());

  stage.setLocalRenderEnabled(true);
  QVERIFY(!local_view->isHidden());
}

void TestVideoStage::pipGeometryFollowsStage() {
  VideoStage stage;
  stage.setRemoteChannel(QStringLiteral("/wc_video_remote_a"), true);
  stage.setLocalChannel(QStringLiteral("/wc_video_local_b"), true);
  stage.resize(800, 600);
  stage.show();
  QCoreApplication::processEvents();

  auto* pip = stage.findChild<VideoWidget*>(QStringLiteral("localVideo"));
  const QRect pip_rect = pip->geometry();
  QVERIFY(pip_rect.width() >= 800 * 0.24 && pip_rect.width() <= 800 * 0.28);
  QVERIFY(pip_rect.right() <= 800 - 8);
  QVERIFY(pip_rect.bottom() <= 600 - 8);
  QVERIFY(pip_rect.left() > 0 && pip_rect.top() > 0);

  stage.swapViews();
  QCoreApplication::processEvents();
  auto* remote_view = stage.findChild<VideoWidget*>(
      QStringLiteral("remoteVideo"));
  const QRect swapped = remote_view->geometry();
  QVERIFY(swapped.width() == pip_rect.width());
  QVERIFY(swapped.bottom() <= 600 - 8);
}

QTEST_MAIN(TestVideoStage)
#include "tst_video_stage.moc"
