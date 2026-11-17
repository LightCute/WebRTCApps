#include <QtTest>

#include <QDir>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>

#include "app_state.h"
#include "main_window.h"

class TestMainWindow : public QObject {
  Q_OBJECT
 private slots:
  void init();
  void cleanup();

  void autoRegisterSkipsSignedInDaemon();
  void autoRegisterRegistersSignedOutDaemon();
  void reconnectsAfterSocketLoss();

 private:
  bool Accept(int timeout_ms = 3000);
  QStringList ReadFor(int ms);
  bool ContainsCommand(const QStringList& lines, const QString& cmd) const;

  QString path_;
  QLocalServer server_;
  MainWindow* window_ = nullptr;
  QLocalSocket* peer_ = nullptr;
};

void TestMainWindow::init() {
  path_ = QDir::tempPath() +
          QStringLiteral("/tst_mw_%1.sock").arg(QCoreApplication::applicationPid());
  server_.close();
  QLocalServer::removeServer(path_);
  QVERIFY(server_.listen(path_));
  window_ = new MainWindow();
  window_->setSocketPath(path_);
  window_->setClientName(QStringLiteral("probe"));
  window_->setReconnectDelayMs(150);
}

void TestMainWindow::cleanup() {
  delete peer_;
  peer_ = nullptr;
  delete window_;
  window_ = nullptr;
  server_.close();
  QLocalServer::removeServer(path_);
}

bool TestMainWindow::Accept(int timeout_ms) {
  QElapsedTimer timer;
  timer.start();
  while (!server_.hasPendingConnections() && timer.elapsed() < timeout_ms) {
    QTest::qWait(20);
  }
  if (!server_.hasPendingConnections()) return false;
  peer_ = server_.nextPendingConnection();
  return peer_ != nullptr;
}

QStringList TestMainWindow::ReadFor(int ms) {
  QString buffer;
  QElapsedTimer timer;
  timer.start();
  while (timer.elapsed() < ms) {
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    if (peer_ != nullptr) buffer += QString::fromUtf8(peer_->readAll());
    QTest::qWait(10);
  }
  return buffer.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
}

bool TestMainWindow::ContainsCommand(const QStringList& lines,
                                     const QString& cmd) const {
  for (const QString& line : lines) {
    const QJsonObject obj = QJsonDocument::fromJson(line.toUtf8()).object();
    if (obj.value("cmd").toString() == cmd) return true;
  }
  return false;
}

void TestMainWindow::autoRegisterSkipsSignedInDaemon() {
  window_->StartAutoConnect();
  window_->StartAutoRegister();
  QVERIFY(Accept());

  peer_->write("{\"event\":\"ipc.connected\",\"json\":true}\n");
  peer_->flush();
  const QStringList hydration = ReadFor(300);

  peer_->write(
      "{\"event\":\"peer_connection_status\",\"signed_in\":true,"
      "\"my_id\":1,\"name\":\"robot01\",\"connected\":true,"
      "\"data_channel_open\":true,\"peer_id\":2}\n");
  peer_->flush();
  const QStringList after = ReadFor(400);

  QVERIFY(!ContainsCommand(hydration, QStringLiteral("register")));
  QVERIFY(!ContainsCommand(after, QStringLiteral("register")));
  QVERIFY(window_->appState()->data().inCall);
}

void TestMainWindow::autoRegisterRegistersSignedOutDaemon() {
  window_->StartAutoConnect();
  window_->StartAutoRegister();
  QVERIFY(Accept());

  peer_->write("{\"event\":\"ipc.connected\",\"json\":true}\n");
  peer_->flush();
  ReadFor(300);

  peer_->write(
      "{\"event\":\"peer_connection_status\",\"signed_in\":false,"
      "\"my_id\":0,\"name\":\"\",\"connected\":false,"
      "\"data_channel_open\":false,\"peer_id\":0}\n");
  peer_->flush();
  const QStringList after = ReadFor(500);
  QVERIFY(ContainsCommand(after, QStringLiteral("register")));
}

void TestMainWindow::reconnectsAfterSocketLoss() {
  window_->StartAutoConnect();
  QVERIFY(Accept());
  QTest::qWait(50);
  peer_->close();
  peer_->deleteLater();
  peer_ = nullptr;

  QTRY_VERIFY_WITH_TIMEOUT(server_.hasPendingConnections(), 3000);
  peer_ = server_.nextPendingConnection();
  QVERIFY(peer_ != nullptr);
}

QTEST_MAIN(TestMainWindow)
#include "tst_main_window.moc"
