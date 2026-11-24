#include <QtTest>

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QCheckBox>
#include <QComboBox>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPushButton>
#include <QLocalServer>
#include <QLocalSocket>
#include <QSignalSpy>
#include <QSlider>
#include <QTabWidget>
#include <QWidget>

#include "app_state.h"
#include "backend_client.h"
#include "script_runner.h"

class ClickableWidget : public QWidget {
 public:
  explicit ClickableWidget(QWidget* parent = nullptr) : QWidget(parent) {}
  int clicks() const { return clicks_; }

 protected:
  void mousePressEvent(QMouseEvent*) override { ++clicks_; }

 private:
  int clicks_ = 0;
};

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
  void clickWorksOnNonButton();
  void tabSwitchesIndex();
  void setVerbSetsText();
  void selectVerbSelectsCombo();
  void sliderVerbSetsValue();
  void checkVerbSetsChecked();
  void dumpstateCallsCallback();
  void expectSupportsArrayIndex();
  void softexpectContinues();
  void expectEmptyValue();
  void expectUsesStateProvider();
  void closewindowVerb();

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
  ClickableWidget* clickable_ = nullptr;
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
  auto* edit = new QLineEdit(root_);
  edit->setObjectName(QStringLiteral("testEdit"));
  auto* combo = new QComboBox(root_);
  combo->setObjectName(QStringLiteral("testCombo"));
  combo->addItems({"alpha", "beta"});
  auto* slider = new QSlider(Qt::Horizontal, root_);
  slider->setObjectName(QStringLiteral("testSlider"));
  slider->setRange(0, 100);
  auto* check = new QCheckBox(root_);
  check->setObjectName(QStringLiteral("testCheck"));
  clickable_ = new ClickableWidget(root_);
  clickable_->setObjectName(QStringLiteral("testWidget"));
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

void TestScriptRunner::softexpectContinues() {
  ScriptRunner runner(client_, state_, root_);
  runner.setExpectTimeoutMs(100);
  QString error;
  QVERIFY(runner.load(
      WriteScript("softexpect state.video.enabled == true\n"
                  "softexpect state.video.enabled == true\n"
                  "exit 0\n"),
      &error));
  QSignalSpy spy(&runner, &ScriptRunner::finished);
  runner.start();
  QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 3000);
  QCOMPARE(spy.at(0).at(0).toInt(), 5);  // 软失败计数 → 非 0 退出
}

void TestScriptRunner::expectEmptyValue() {
  ScriptRunner runner(client_, state_, root_);
  runner.setExpectTimeoutMs(300);
  QString error;
  // 空 lastError 用 `expect state.lastError ==`（无第三段）断言。
  QVERIFY(runner.load(
      WriteScript("expect state.lastError ==\nexit 0\n"), &error));
  QSignalSpy spy(&runner, &ScriptRunner::finished);
  runner.start();
  QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 2000);
  QCOMPARE(spy.at(0).at(0).toInt(), 0);
}

void TestScriptRunner::expectUsesStateProvider() {
  ScriptRunner runner(client_, state_, root_);
  runner.setExpectTimeoutMs(300);
  // 渲染字段由 MainWindow 合并，AppState 里没有；脚本必须走 provider。
  runner.setStateProvider([]() {
    return QJsonDocument::fromJson(
               QByteArray(R"({"video":{"render":{"mainChannel":"local"}}})"))
        .object();
  });
  QString error;
  QVERIFY(runner.load(
      WriteScript("expect state.video.render.mainChannel == local\n"
                  "exit 0\n"),
      &error));
  QSignalSpy spy(&runner, &ScriptRunner::finished);
  runner.start();
  QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 2000);
  QCOMPARE(spy.at(0).at(0).toInt(), 0);
}

void TestScriptRunner::closewindowVerb() {
  ScriptRunner runner(client_, state_, root_);
  QString error;
  QVERIFY(root_->isVisible());
  QVERIFY(runner.load(WriteScript("closewindow\nexit 0\n"), &error));
  QSignalSpy spy(&runner, &ScriptRunner::finished);
  runner.start();
  QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 2000);
  QCOMPARE(spy.at(0).at(0).toInt(), 0);
  QVERIFY(!root_->isVisible());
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

void TestScriptRunner::clickWorksOnNonButton() {
  ScriptRunner runner(client_, state_, root_);
  QString error;
  QVERIFY(runner.load(WriteScript("click testWidget\nexit 0\n"), &error));
  QSignalSpy spy(&runner, &ScriptRunner::finished);
  runner.start();
  QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 2000);
  QCOMPARE(spy.at(0).at(0).toInt(), 0);
  QCOMPARE(clickable_->clicks(), 1);
}

void TestScriptRunner::setVerbSetsText() {
  auto* edit = root_->findChild<QLineEdit*>(QStringLiteral("testEdit"));
  QVERIFY(edit != nullptr);
  ScriptRunner runner(client_, state_, root_);
  QString error;
  QVERIFY(runner.load(WriteScript("set testEdit hello world\nexit 0\n"),
                      &error));
  QSignalSpy spy(&runner, &ScriptRunner::finished);
  runner.start();
  QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 2000);
  QCOMPARE(spy.at(0).at(0).toInt(), 0);
  QCOMPARE(edit->text(), QStringLiteral("hello world"));
}

void TestScriptRunner::selectVerbSelectsCombo() {
  auto* combo = root_->findChild<QComboBox*>(QStringLiteral("testCombo"));
  QVERIFY(combo != nullptr);
  ScriptRunner runner(client_, state_, root_);
  QString error;
  QVERIFY(runner.load(WriteScript("select testCombo beta\nexit 0\n"), &error));
  QSignalSpy spy(&runner, &ScriptRunner::finished);
  runner.start();
  QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 2000);
  QCOMPARE(spy.at(0).at(0).toInt(), 0);
  QCOMPARE(combo->currentText(), QStringLiteral("beta"));
}

void TestScriptRunner::sliderVerbSetsValue() {
  auto* slider = root_->findChild<QSlider*>(QStringLiteral("testSlider"));
  QVERIFY(slider != nullptr);
  ScriptRunner runner(client_, state_, root_);
  QString error;
  QVERIFY(runner.load(WriteScript("slider testSlider 42\nexit 0\n"), &error));
  QSignalSpy spy(&runner, &ScriptRunner::finished);
  runner.start();
  QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 2000);
  QCOMPARE(spy.at(0).at(0).toInt(), 0);
  QCOMPARE(slider->value(), 42);
}

void TestScriptRunner::checkVerbSetsChecked() {
  auto* check = root_->findChild<QCheckBox*>(QStringLiteral("testCheck"));
  QVERIFY(check != nullptr);
  ScriptRunner runner(client_, state_, root_);
  QString error;
  QVERIFY(runner.load(WriteScript("check testCheck on\nexit 0\n"), &error));
  QSignalSpy spy(&runner, &ScriptRunner::finished);
  runner.start();
  QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 2000);
  QCOMPARE(spy.at(0).at(0).toInt(), 0);
  QVERIFY(check->isChecked());
}

void TestScriptRunner::dumpstateCallsCallback() {
  bool called = false;
  QString path;
  ScriptRunner runner(client_, state_, root_);
  runner.setDumpStateCallback([&called, &path](const QString& value) {
    called = true;
    path = value;
    return true;
  });
  QString error;
  QVERIFY(runner.load(WriteScript("dumpstate /tmp/state.json\nexit 0\n"),
                      &error));
  QSignalSpy spy(&runner, &ScriptRunner::finished);
  runner.start();
  QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 2000);
  QCOMPARE(spy.at(0).at(0).toInt(), 0);
  QVERIFY(called);
  QCOMPARE(path, QStringLiteral("/tmp/state.json"));
}

void TestScriptRunner::expectSupportsArrayIndex() {
  state_->apply(QJsonDocument::fromJson(
                    QByteArray(R"({"event":"signal_client.roster","peers":[
                        {"id":2,"name":"beta","state":"idle"}]})"))
                    .object());
  ScriptRunner runner(client_, state_, root_);
  QString error;
  QVERIFY(runner.load(
      WriteScript("expect state.roster.0.name == beta\nexit 0\n"), &error));
  QSignalSpy spy(&runner, &ScriptRunner::finished);
  runner.start();
  QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 2000);
  QCOMPARE(spy.at(0).at(0).toInt(), 0);
}

QTEST_MAIN(TestScriptRunner)
#include "tst_script_runner.moc"
