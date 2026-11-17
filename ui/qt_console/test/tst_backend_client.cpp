#include <QtTest>

#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QSignalSpy>

#include "backend_client.h"

class TestBackendClient : public QObject {
  Q_OBJECT
 private slots:
  void init();
  void cleanup();

  void emitsConnected();
  void splitsPartialLines();
  void handlesCoalescedLines();
  void stripsCarriageReturn();
  void dropsOversizedLineWithoutStalling();
  void encodesJsonCommand();
  void fallsBackToTextEncoding();
  void reportsDisconnect();
  void sendFailsWhenDisconnected();

 private:
  QByteArray ReadOneLine();
  QJsonObject LastEvent(const QSignalSpy& spy, int index) const;

  QString path_;
  QLocalServer server_;
  BackendClient* client_ = nullptr;
  QLocalSocket* peer_ = nullptr;
};

void TestBackendClient::init() {
  path_ = QDir::tempPath() +
          QStringLiteral("/tst_bc_%1.sock").arg(QCoreApplication::applicationPid());
  server_.close();
  QLocalServer::removeServer(path_);
  QVERIFY(server_.listen(path_));

  client_ = new BackendClient(this);
  QSignalSpy connected(client_, &BackendClient::connected);
  QVERIFY(client_->connectToDaemon(path_));
  QTRY_COMPARE_WITH_TIMEOUT(connected.count(), 1, 3000);
  QTRY_VERIFY_WITH_TIMEOUT(server_.hasPendingConnections(), 3000);
  peer_ = server_.nextPendingConnection();
  QVERIFY(peer_ != nullptr);
}

void TestBackendClient::cleanup() {
  delete client_;
  client_ = nullptr;
  delete peer_;
  peer_ = nullptr;
  server_.close();
  QLocalServer::removeServer(path_);
}

QByteArray TestBackendClient::ReadOneLine() {
  while (!peer_->canReadLine()) {
    if (!peer_->waitForReadyRead(2000)) return QByteArray();
  }
  return peer_->readLine();
}

QJsonObject TestBackendClient::LastEvent(const QSignalSpy& spy,
                                         int index) const {
  return spy.at(index).at(0).value<QJsonObject>();
}

void TestBackendClient::emitsConnected() {
  QVERIFY(client_->isConnected());
}

void TestBackendClient::splitsPartialLines() {
  QSignalSpy spy(client_, &BackendClient::eventReceived);
  peer_->write("{\"event\":\"a\"");
  peer_->flush();
  QTest::qWait(100);
  QCOMPARE(spy.count(), 0);

  peer_->write("}\n");
  peer_->flush();
  QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 2000);
  QCOMPARE(LastEvent(spy, 0)["event"].toString(), QStringLiteral("a"));
}

void TestBackendClient::handlesCoalescedLines() {
  QSignalSpy spy(client_, &BackendClient::eventReceived);
  peer_->write("{\"event\":\"one\"}\n{\"event\":\"two\"}\n");
  peer_->flush();
  QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 2, 2000);
  QCOMPARE(LastEvent(spy, 0)["event"].toString(), QStringLiteral("one"));
  QCOMPARE(LastEvent(spy, 1)["event"].toString(), QStringLiteral("two"));
}

void TestBackendClient::stripsCarriageReturn() {
  QSignalSpy spy(client_, &BackendClient::eventReceived);
  peer_->write("{\"event\":\"x\"}\r\n");
  peer_->flush();
  QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 2000);
  QCOMPARE(LastEvent(spy, 0)["event"].toString(), QStringLiteral("x"));
}

void TestBackendClient::dropsOversizedLineWithoutStalling() {
  QSignalSpy spy(client_, &BackendClient::eventReceived);
  QByteArray huge(1024 * 1024 + 32, 'x');
  huge.append('\n');
  huge.append("{\"event\":\"ok\"}\n");
  peer_->write(huge);
  peer_->flush();
  QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 3000);
  QCOMPARE(LastEvent(spy, 0)["event"].toString(), QStringLiteral("ok"));
}

void TestBackendClient::encodesJsonCommand() {
  client_->setJsonSupported(true);
  QVERIFY(client_->sendCommand(
      QStringLiteral("set_audio_device"),
      {{QStringLiteral("id"), QStringLiteral("USB MIC Mono")}}));

  const QByteArray line = ReadOneLine();
  const QJsonDocument doc = QJsonDocument::fromJson(line);
  QVERIFY(doc.isObject());
  const QJsonObject obj = doc.object();
  QCOMPARE(obj["cmd"].toString(), QStringLiteral("set_audio_device"));
  QVERIFY(obj["id"].isDouble());
  QVERIFY(obj["id"].toInt() >= 1);
  QCOMPARE(obj["params"].toObject()["id"].toString(),
           QStringLiteral("USB MIC Mono"));
}

void TestBackendClient::fallsBackToTextEncoding() {
  client_->setJsonSupported(false);
  QVERIFY(client_->sendCommand(
      QStringLiteral("set_audio_device"),
      {{QStringLiteral("id"), QStringLiteral("USB MIC Mono")}}));
  QCOMPARE(ReadOneLine(),
           QByteArray("set_audio_device USB MIC Mono\n"));
}

void TestBackendClient::reportsDisconnect() {
  QSignalSpy spy(client_, &BackendClient::disconnected);
  peer_->disconnectFromServer();
  QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 3000);
}

void TestBackendClient::sendFailsWhenDisconnected() {
  client_->disconnectFromDaemon();
  QTRY_VERIFY_WITH_TIMEOUT(!client_->isConnected(), 3000);
  QVERIFY(!client_->sendCommand(QStringLiteral("video_on"), {}));
  QVERIFY(!client_->sendText(QStringLiteral("video_on")));
}

QTEST_MAIN(TestBackendClient)
#include "tst_backend_client.moc"
