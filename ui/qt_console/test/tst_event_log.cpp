#include <QtTest>

#include <QJsonDocument>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalSpy>

#include "event_log_model.h"
#include "raw_console.h"

namespace {
QJsonObject Ev(const char* json) {
  return QJsonDocument::fromJson(QByteArray(json)).object();
}
}  // namespace

class TestEventLog : public QObject {
  Q_OBJECT
 private slots:
  void keepsOnlyNewestEntries();
  void filtersByGroup();
  void pausedStillAppends();
  void clearRemovesAll();

  void rawConsoleSendsOnEnter();
  void rawConsoleIgnoresEmpty();
  void rawConsoleTogglesMode();
  void rawConsoleRecallsHistory();
};

void TestEventLog::keepsOnlyNewestEntries() {
  EventLogModel model;
  for (int i = 0; i < 5001; ++i) {
    model.append(Ev(R"({"event":"video.state","enabled":true})"));
  }
  QCOMPARE(model.rowCount(), 5000);
}

void TestEventLog::filtersByGroup() {
  EventLogModel model;
  model.append(Ev(R"({"event":"video.state","enabled":true})"));
  model.append(Ev(R"({"event":"ipc.error","code":"usage","msg":"x"})"));
  model.append(Ev(R"({"event":"signal_client.signed_in","id":1})"));

  model.setFilter("error");
  QCOMPARE(model.rowCount(), 1);
  model.setFilter("signal");
  QCOMPARE(model.rowCount(), 1);
  model.setFilter("media");
  QCOMPARE(model.rowCount(), 1);
  model.setFilter("all");
  QCOMPARE(model.rowCount(), 3);
}

void TestEventLog::pausedStillAppends() {
  EventLogModel model;
  model.setPaused(true);
  QVERIFY(model.paused());
  model.append(Ev(R"({"event":"video.state","enabled":true})"));
  QCOMPARE(model.rowCount(), 1);
}

void TestEventLog::clearRemovesAll() {
  EventLogModel model;
  model.append(Ev(R"({"event":"video.state","enabled":true})"));
  model.clear();
  QCOMPARE(model.rowCount(), 0);
}

void TestEventLog::rawConsoleSendsOnEnter() {
  RawConsole console;
  console.show();
  QCoreApplication::processEvents();
  auto* edit = console.findChild<QLineEdit*>(QStringLiteral("rawConsoleEdit"));
  QVERIFY(edit != nullptr);
  QSignalSpy spy(&console, &RawConsole::commandEntered);

  edit->setText(QStringLiteral("get_video_status"));
  QTest::keyClick(edit, Qt::Key_Return);
  QCOMPARE(spy.count(), 1);
  QCOMPARE(spy.at(0).at(0).toString(), QStringLiteral("get_video_status"));
  QCOMPARE(spy.at(0).at(1).toBool(), true);
}

void TestEventLog::rawConsoleIgnoresEmpty() {
  RawConsole console;
  console.show();
  QCoreApplication::processEvents();
  auto* edit = console.findChild<QLineEdit*>(QStringLiteral("rawConsoleEdit"));
  QVERIFY(edit != nullptr);
  QSignalSpy spy(&console, &RawConsole::commandEntered);

  edit->setText(QStringLiteral("   "));
  QTest::keyClick(edit, Qt::Key_Return);
  QCOMPARE(spy.count(), 0);
}

void TestEventLog::rawConsoleTogglesMode() {
  RawConsole console;
  console.show();
  QCoreApplication::processEvents();
  auto* edit = console.findChild<QLineEdit*>(QStringLiteral("rawConsoleEdit"));
  auto* mode = console.findChild<QPushButton*>(
      QStringLiteral("rawModeButton"));
  QVERIFY(edit != nullptr);
  QVERIFY(mode != nullptr);
  QSignalSpy spy(&console, &RawConsole::commandEntered);

  QTest::mouseClick(mode, Qt::LeftButton);
  QVERIFY(!console.jsonMode());
  edit->setText(QStringLiteral("get_video_status"));
  QTest::keyClick(edit, Qt::Key_Return);
  QCOMPARE(spy.count(), 1);
  QCOMPARE(spy.at(0).at(1).toBool(), false);
}

void TestEventLog::rawConsoleRecallsHistory() {
  RawConsole console;
  console.show();
  QCoreApplication::processEvents();
  auto* edit = console.findChild<QLineEdit*>(QStringLiteral("rawConsoleEdit"));
  QVERIFY(edit != nullptr);

  edit->setText(QStringLiteral("video_on"));
  QTest::keyClick(edit, Qt::Key_Return);
  edit->setText(QStringLiteral("video_off"));
  QTest::keyClick(edit, Qt::Key_Return);

  QTest::keyClick(edit, Qt::Key_Up);
  QCOMPARE(edit->text(), QStringLiteral("video_off"));
  QTest::keyClick(edit, Qt::Key_Up);
  QCOMPARE(edit->text(), QStringLiteral("video_on"));
  QTest::keyClick(edit, Qt::Key_Down);
  QCOMPARE(edit->text(), QStringLiteral("video_off"));
}

QTEST_MAIN(TestEventLog)
#include "tst_event_log.moc"
