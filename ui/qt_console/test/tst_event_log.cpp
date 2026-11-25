#include <QtTest>

#include <QColor>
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
  void messageSummaryIncludesText();
  void summaryIncludesScalarFields();
  void colorsSuccessAndFailure();
  void connectionAndDcGroups();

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

void TestEventLog::messageSummaryIncludesText() {
  EventLogModel model;
  model.append(Ev(R"({"event":"data_channel_msg","text":"hello world"})"));
  model.append(Ev(R"({"event":"signal_client.message","from":2,
                       "text":"hi there"})"));
  QCOMPARE(model.rowCount(), 2);
  const QString data_channel =
      model.data(model.index(0, 0), Qt::DisplayRole).toString();
  QVERIFY(data_channel.contains(QStringLiteral("hello world")));
  const QString signal =
      model.data(model.index(1, 0), Qt::DisplayRole).toString();
  QVERIFY(signal.contains(QStringLiteral("hi there")));
  QVERIFY(signal.contains(QStringLiteral("2")));
}

void TestEventLog::summaryIncludesScalarFields() {
  EventLogModel model;
  model.append(Ev(R"({"event":"peer_connection.state","state":"connected"})"));
  model.append(Ev(R"({"event":"video_profile","width":640,"height":480,
                       "fps":30,"result":"success"})"));
  const QString state =
      model.data(model.index(0, 0), Qt::DisplayRole).toString();
  QVERIFY(state.contains(QStringLiteral("state=connected")));
  const QString profile =
      model.data(model.index(1, 0), Qt::DisplayRole).toString();
  QVERIFY(profile.contains(QStringLiteral("width=640")));
  QVERIFY(profile.contains(QStringLiteral("height=480")));
  QVERIFY(profile.contains(QStringLiteral("fps=30")));
}

void TestEventLog::colorsSuccessAndFailure() {
  EventLogModel model;
  model.append(Ev(R"({"event":"signal_client.signed_in","id":1})"));
  model.append(Ev(R"({"event":"ipc.error","code":"usage","msg":"x"})"));
  model.append(Ev(R"({"event":"video.state","enabled":true})"));
  model.append(Ev(R"({"event":"video_profile","result":"success"})"));
  model.append(Ev(R"({"event":"video_profile","result":"failed"})"));
  model.append(
      Ev(R"({"event":"command.result","ok":false,"cmd":"call",
             "code":"peer_busy"})"));
  model.append(Ev(R"({"event":"local.error","msg":"x"})"));
  model.append(Ev(R"({"event":"peer_connection.state","state":"connected"})"));
  model.append(Ev(R"({"event":"command.result","ok":true,"cmd":"call"})"));

  auto color = [&model](int row) {
    return model.data(model.index(row, 0), Qt::ForegroundRole)
        .value<QColor>();
  };
  const QColor green(QStringLiteral("#3FB950"));
  const QColor red(QStringLiteral("#F85149"));
  const QColor normal(QStringLiteral("#C9D1D9"));
  QCOMPARE(color(0), green);   // signed_in
  QCOMPARE(color(1), red);     // ipc.error
  QCOMPARE(color(2), normal);  // 普通状态
  QCOMPARE(color(3), green);   // result=success
  QCOMPARE(color(4), red);     // result=failed
  QCOMPARE(color(5), red);     // command.result ok=false
  QCOMPARE(color(6), red);     // local.error
  QCOMPARE(color(7), green);   // pc connected
  QCOMPARE(color(8), green);   // command.result ok=true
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


void TestEventLog::connectionAndDcGroups() {
  EventLogModel model;
  model.append(Ev(R"({"event":"peer_connection.state","state":"connected"})"));
  model.append(Ev(R"({"event":"data_channel.state","state":"open"})"));
  model.append(Ev(R"({"event":"remote_control.result","cmd":"remote_list",
                      "ok":true})"));
  model.append(Ev(R"({"event":"robot_ack","ack":1,"ok":true})"));
  model.append(Ev(R"({"event":"signal_client.message","from":1,"text":"x"})"));
  model.append(Ev(R"({"event":"video.state","enabled":true})"));
  model.setFilter("connection");
  QCOMPARE(model.rowCount(), 1);
  model.setFilter("dc");
  QCOMPARE(model.rowCount(), 3);
  model.setFilter("signal");
  QCOMPARE(model.rowCount(), 1);
  model.setFilter("media");
  QCOMPARE(model.rowCount(), 1);
  model.setFilter("all");
  QCOMPARE(model.rowCount(), 6);
}

QTEST_MAIN(TestEventLog)
#include "tst_event_log.moc"
