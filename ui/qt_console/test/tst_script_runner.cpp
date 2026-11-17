#include <QtTest>

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPushButton>
#include <QLocalServer>
#include <QLocalSocket>
#include <QSignalSpy>
#include <QTabWidget>
#include <QWidget>

#include "app_state.h"
#include "backend_client.h"
#include "script_runner.h"

class TestScriptRunner : public QObject {
  Q_OBJECT
 private slots:
  void init();
  void cleanup();

  void waitAndExit();
  void cmdSendsJson();
  void expectPasses();
  void expectTimesOut();
  void screenshotWritesFile();
  void clickInvokesButton();
  void tabSwitchesIndex();

 private:
  QString WriteScript(const QByteArray& body);
  QByteArray ReadOneLine();

  QString sock_;
  QString script_;
  QLocalServer server_;
  BackendClient* client_ = nullptr;
  QLocalSocket* peer_ = nullptr;
  AppState* state_ = nullptr;
  QWidget* root_ = nullptr;
};

void TestScriptRunner::init() {
  sock_ = QDir::tempPath() +
          QStringLiteral("/tst_script_%1.sock")
              .arg(QCoreApplication::applicationPid());
  server_.close();
  QLocalServer::removeServer(sock_);
  QVERIFY(server_.listen(sock_));

  client_ = new BackendClient(this);
  QSignalSpy connected(client_, &BackendClient::connected);
  QVERIFY(client_->connectToDaemon(sock_));
  QTRY_COMPARE_WITH_TIMEOUT(connected.count(), 1, 3000);
  QTRY_VERIFY_WITH_TIMEOUT(server_.hasPendingConnections(), 3000);
  peer_ = server_.nextPendingConnection();
  QVERIFY(peer_ != nullptr);

  state_ = new AppState(this);
  root_ = new QWidget();
  root_->resize(240, 120);
  auto* button = new QPushButton(root_);
  button->setObjectName(QStringLiteral("testButton"));
  auto* tabs = new QTabWidget(root_);
  tabs->setObjectName(QStringLiteral("tabWidget"));
  tabs->addTab(new QWidget(tabs), QStringLiteral("a"));
  tabs->addTab(new QWidget(tabs), QStringLiteral("b"));
  root_->show();
}

void TestScriptRunner::cleanup() {
  delete root_;
  root_ = nullptr;
  delete client_;
  client_ = nullptr;
  delete peer_;
  peer_ = nullptr;
  server_.close();
  QLocalServer::removeServer(sock_);
}

QString TestScriptRunner::WriteScript(const QByteArray& body) {
  script_ = QDir::tempPath() +
            QStringLiteral("/tst_script_%1.txt")
                .arg(QCoreApplication::applicationPid());
  QFile file(script_);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return QString();
  file.write(body);
  file.close();
  return script_;
}

QByteArray TestScriptRunner::ReadOneLine() {
  while (!peer_->canReadLine()) {
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    QTest::qWait(5);
    if (peer_->bytesAvailable() == 0 && !peer_->canReadLine()) {
      if (!peer_->waitForReadyRead(10)) {
        // 继续等，上面已经 processEvents 驱动客户端 flush。
      }
    }
  }
  return peer_->readLine();
}

void TestScriptRunner::waitAndExit() {
  ScriptRunner runner(client_, state_, root_);
  QString error;
  QVERIFY(runner.load(WriteScript("wait 20\nexit 0\n"), &error));
  QSignalSpy spy(&runner, &ScriptRunner::finished);
  runner.start();
  QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 2000);
  QCOMPARE(spy.at(0).at(0).toInt(), 0);
}

void TestScriptRunner::cmdSendsJson() {
  ScriptRunner runner(client_, state_, root_);
  QString error;
  QVERIFY(runner.load(WriteScript("cmd video_on\nexit 0\n"), &error));
  QSignalSpy spy(&runner, &ScriptRunner::finished);
  runner.start();
  QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 2000);

  const QByteArray line = ReadOneLine();
  const QJsonObject obj = QJsonDocument::fromJson(line).object();
  QCOMPARE(obj.value("cmd").toString(), QStringLiteral("video_on"));
}

void TestScriptRunner::expectPasses() {
  state_->apply(QJsonDocument::fromJson(
                    QByteArray(R"({"event":"video.state","enabled":true})"))
                    .object());
  ScriptRunner runner(client_, state_, root_);
  QString error;
  QVERIFY(runner.load(
      WriteScript("expect state.video.enabled == true\nexit 0\n"), &error));
  QSignalSpy spy(&runner, &ScriptRunner::finished);
  runner.start();
  QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 2000);
  QCOMPARE(spy.at(0).at(0).toInt(), 0);
}

void TestScriptRunner::expectTimesOut() {
  ScriptRunner runner(client_, state_, root_);
  runner.setExpectTimeoutMs(150);
  QString error;
  QVERIFY(runner.load(
      WriteScript("expect state.video.enabled == true\nexit 0\n"), &error));
  QSignalSpy spy(&runner, &ScriptRunner::finished);
  runner.start();
  QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 3000);
  QCOMPARE(spy.at(0).at(0).toInt(), 3);
}

void TestScriptRunner::screenshotWritesFile() {
  const QString shot = QDir::tempPath() +
                       QStringLiteral("/tst_script_shot_%1.png")
                           .arg(QCoreApplication::applicationPid());
  QFile::remove(shot);
  ScriptRunner runner(client_, state_, root_);
  QString error;
  QVERIFY(runner.load(
      WriteScript(QStringLiteral("screenshot %1\nexit 0\n").arg(shot).toUtf8()),
      &error));
  QSignalSpy spy(&runner, &ScriptRunner::finished);
  runner.start();
  QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 2000);
  QCOMPARE(spy.at(0).at(0).toInt(), 0);
  QVERIFY(QFile::exists(shot));
  QFile::remove(shot);
}

void TestScriptRunner::clickInvokesButton() {
  auto* button = root_->findChild<QPushButton*>(QStringLiteral("testButton"));
  QVERIFY(button != nullptr);
  int clicks = 0;
  connect(button, &QPushButton::clicked, this, [&clicks] { ++clicks; });

  ScriptRunner runner(client_, state_, root_);
  QString error;
  QVERIFY(runner.load(WriteScript("click testButton\nexit 0\n"), &error));
  QSignalSpy spy(&runner, &ScriptRunner::finished);
  runner.start();
  QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 2000);
  QCOMPARE(spy.at(0).at(0).toInt(), 0);
  QCOMPARE(clicks, 1);
}

void TestScriptRunner::tabSwitchesIndex() {
  auto* tabs = root_->findChild<QTabWidget*>(QStringLiteral("tabWidget"));
  QVERIFY(tabs != nullptr);
  QCOMPARE(tabs->currentIndex(), 0);
  ScriptRunner runner(client_, state_, root_);
  QString error;
  QVERIFY(runner.load(WriteScript("tab 1\nexit 0\n"), &error));
  QSignalSpy spy(&runner, &ScriptRunner::finished);
  runner.start();
  QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 2000);
  QCOMPARE(spy.at(0).at(0).toInt(), 0);
  QCOMPARE(tabs->currentIndex(), 1);
}

QTEST_MAIN(TestScriptRunner)
#include "tst_script_runner.moc"
