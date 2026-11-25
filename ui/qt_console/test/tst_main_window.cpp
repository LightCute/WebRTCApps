#include <QtTest>

#include <QApplication>

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLocalServer>
#include <QLocalSocket>
#include <QCheckBox>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScreen>
#include <QShortcut>
#include <QScrollArea>
#include <QSettings>
#include <QSplitter>
#include <QTabWidget>

#include "app_state.h"
#include "event_log_model.h"
#include "main_window.h"
#include "raw_console.h"

class TestMainWindow : public QObject {
  Q_OBJECT
 private slots:
  void init();
  void cleanup();

  void autoRegisterSkipsSignedInDaemon();
  void autoRegisterRegistersSignedOutDaemon();
  void reconnectsAfterSocketLoss();
  void messageSendIsEchoedInLog();
  void capabilitiesRequestedOncePerDevice();
  void signedInHydrationRequestsRoster();
  void collectStatsSendsGetStats();
  void writesStateJsonOnChange();
  void linkStateSyncsThenConnects();
  void socketLossShowsRetryState();
  void logoutSendsSignalDisconnect();
  void diagnosticsKeepsVideoStageVisible();
  void diagnosticsTabRefreshesAll();
  void renderTogglesFlowIntoSnapshot();
  void profileSuccessReQueriesStatus();
  void commandResultLoggedAndDeduped();
  void quitOnExitOff();
  void quitOnExitOn();
  void quitOnExitTimeout();
  void quitOnExitDisconnected();
  void compactLayoutForSmallScreen();
  void compactOffKeepsDefaultMinimum();
  void panesDefaultByMode();
  void panesToggleRestore();
  void panesSnapshotAndShortcuts();
  void remoteTabPresentByDefault();
  void remoteTabHiddenByEnv();
  void remoteAllowRowOnlyForAgent();
  void rcMessageDoesNotReachChatLog();
  void robotKeyboardRouting();

 private:
  bool Accept(int timeout_ms = 3000);
  QStringList ReadFor(int ms);
  bool ContainsCommand(const QStringList& lines, const QString& cmd) const;
  int CountRaw(const QStringList& lines, const QString& line) const;
  void SendHydrationReplies();

  QString path_;
  QLocalServer server_;
  MainWindow* window_ = nullptr;
  QLocalSocket* peer_ = nullptr;
};

void TestMainWindow::init() {
  qunsetenv("WEBRTC_UI_REMOTE_PAGE");
  qunsetenv("WEBRTC_UI_REMOTE_AGENT");
  qunsetenv("WEBRTC_UI_REMOTE_ALLOW");
  QSettings().clear();  // 测试隔离：不继承本机上一轮的窗口/渲染设置。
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

int TestMainWindow::CountRaw(const QStringList& lines,
                             const QString& line) const {
  int count = 0;
  for (const QString& item : lines) {
    if (item.trimmed() == line) ++count;
  }
  return count;
}

void TestMainWindow::SendHydrationReplies() {
  peer_->write(
      "{\"event\":\"peer_connection_status\",\"signed_in\":false,"
      "\"my_id\":0,\"name\":\"\",\"connected\":false,"
      "\"data_channel_open\":false,\"peer_id\":0}\n");
  peer_->write("{\"event\":\"ice_config\",\"mode\":\"host\"}\n");
  peer_->write("{\"event\":\"video_params\",\"enabled\":false}\n");
  peer_->write("{\"event\":\"video_devices\",\"current\":\"\","
               "\"devices\":[]}\n");
  peer_->write("{\"event\":\"audio_status\",\"enabled\":false}\n");
  peer_->write("{\"event\":\"audio_devices\",\"current\":\"\","
               "\"devices\":[]}\n");
  peer_->write("{\"event\":\"audio_output_devices\",\"current\":\"\","
               "\"devices\":[]}\n");
  peer_->write(
      "{\"event\":\"audio_config\",\"processing\":{},\"source\":{},"
      "\"pending_source\":[],\"device\":{}}\n");
  peer_->write("{\"event\":\"video_render\",\"channel\":\"remote\"}\n");
  peer_->write("{\"event\":\"video_render\",\"channel\":\"local\"}\n");
  peer_->flush();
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

void TestMainWindow::messageSendIsEchoedInLog() {
  window_->StartAutoConnect();
  QVERIFY(Accept());
  auto* log = window_->findChild<EventLogModel*>(QStringLiteral("eventLogModel"));
  auto* raw = window_->findChild<RawConsole*>(QStringLiteral("rawConsole"));
  QVERIFY(log != nullptr);
  QVERIFY(raw != nullptr);

  QMetaObject::invokeMethod(
      raw, "commandEntered",
      Q_ARG(QString, QStringLiteral("data_channel_msg hello")),
      Q_ARG(bool, true));
  QCoreApplication::processEvents();

  QVERIFY(log->rowCount() > 0);
  const QString display =
      log->data(log->index(log->rowCount() - 1), Qt::DisplayRole).toString();
  QVERIFY(display.contains(QStringLiteral("hello")));
}

void TestMainWindow::commandResultLoggedAndDeduped() {
  window_->StartAutoConnect();
  QVERIFY(Accept());
  auto* log = window_->findChild<EventLogModel*>(
      QStringLiteral("eventLogModel"));
  QVERIFY(log != nullptr);
  ReadFor(200);

  // 同秒内相同回执只记一条，避免刷屏。
  peer_->write("{\"event\":\"command.result\",\"cmd\":\"set_bitrate\","
               "\"ok\":true}\n");
  peer_->write("{\"event\":\"command.result\",\"cmd\":\"set_bitrate\","
               "\"ok\":true}\n");
  peer_->flush();
  QTest::qWait(150);
  QCoreApplication::processEvents();

  int success = 0;
  for (int i = 0; i < log->rowCount(); ++i) {
    const QModelIndex idx = log->index(i);
    if (log->data(idx, EventLogModel::EventRole).toString() ==
            QStringLiteral("local.result") &&
        log->data(idx, Qt::DisplayRole).toString().contains(
            QStringLiteral("set_bitrate"))) {
      ++success;
    }
  }
  QCOMPARE(success, 1);

  peer_->write("{\"event\":\"command.result\",\"cmd\":\"call\","
               "\"ok\":false,\"code\":\"peer_offline\"}\n");
  peer_->flush();
  QTest::qWait(150);
  QCoreApplication::processEvents();
  bool failed = false;
  for (int i = 0; i < log->rowCount(); ++i) {
    const QModelIndex idx = log->index(i);
    if (log->data(idx, EventLogModel::EventRole).toString() ==
            QStringLiteral("local.error") &&
        log->data(idx, Qt::DisplayRole).toString().contains(
            QStringLiteral("peer_offline"))) {
      failed = true;
    }
  }
  QVERIFY(failed);
}

void TestMainWindow::quitOnExitOff() {
  window_->StartAutoConnect();
  QVERIFY(Accept());
  window_->close();
  const QStringList lines = ReadFor(400);
  QCOMPARE(CountRaw(lines, QStringLiteral("quit")), 0);
}

void TestMainWindow::quitOnExitOn() {
  window_->setQuitDaemonOnExit(true);
  window_->StartAutoConnect();
  QVERIFY(Accept());
  QElapsedTimer timer;
  timer.start();
  window_->close();
  const qint64 elapsed = timer.elapsed();
  const QStringList lines = ReadFor(300);
  QCOMPARE(CountRaw(lines, QStringLiteral("quit")), 1);
  QVERIFY(elapsed < 3000);
  // 关闭后不得重连。
  QTest::qWait(400);
  QVERIFY(!server_.hasPendingConnections());
}

void TestMainWindow::quitOnExitTimeout() {
  window_->setQuitDaemonOnExit(true);
  window_->StartAutoConnect();
  QVERIFY(Accept());
  QElapsedTimer timer;
  timer.start();
  window_->close();
  const qint64 elapsed = timer.elapsed();
  // 对端不主动断开：最多等 1.5s 左右也必须关窗。
  QVERIFY(elapsed >= 1000);
  QVERIFY(elapsed < 3200);
}

void TestMainWindow::quitOnExitDisconnected() {
  window_->setQuitDaemonOnExit(true);
  QElapsedTimer timer;
  timer.start();
  window_->close();
  QVERIFY(timer.elapsed() < 1000);
}

void TestMainWindow::compactLayoutForSmallScreen() {
  window_->show();
  window_->resize(1024, 600);
  window_->setCompactMode(true);
  // 默认两个面板收起；这里展开后检查分栏比例。
  window_->SetTabsPaneVisible(true);
  window_->SetLogPaneVisible(true);
  QCoreApplication::processEvents();
  QVERIFY(window_->compactMode());
  QVERIFY(window_->minimumWidth() <= 1024);
  QVERIFY(window_->minimumHeight() <= 600);

  auto* main = window_->findChild<QSplitter*>(QStringLiteral("mainSplitter"));
  auto* vert =
      window_->findChild<QSplitter*>(QStringLiteral("verticalSplitter"));
  QVERIFY(main != nullptr);
  QVERIFY(vert != nullptr);
  const QList<int> ms = main->sizes();
  QCOMPARE(ms.size(), 2);
  const int total = ms[0] + ms[1];
  QVERIFY(total > 0);
  QVERIFY(total <= 1025);
  QVERIFY(ms[1] * 100 / total >= 38);  // Tab 区占比不低于 ~42%
  const QList<int> vs = vert->sizes();
  QVERIFY(vs[0] >= 240);
  QVERIFY(vs[0] + vs[1] <= 601);
  // 连接/视频/音频三个页可滚动。
  QVERIFY(window_->findChildren<QScrollArea*>().size() >= 3);

  const QJsonObject ui = window_->stateJson().value(QStringLiteral("ui"))
                             .toObject();
  QVERIFY(ui.value(QStringLiteral("compact")).toBool());
  QVERIFY(ui.value(QStringLiteral("windowWidth")).toInt() <= 1024);
  QVERIFY(ui.value(QStringLiteral("windowHeight")).toInt() <= 600);
}

void TestMainWindow::compactOffKeepsDefaultMinimum() {
  window_->setCompactMode(false);
  QVERIFY(!window_->compactMode());
  QVERIFY(window_->minimumWidth() >= 1280);
  QVERIFY(window_->minimumHeight() >= 720);
}

void TestMainWindow::panesDefaultByMode() {
  window_->show();
  QCoreApplication::processEvents();
  window_->setCompactMode(true);
  QCoreApplication::processEvents();
  QVERIFY(!window_->logPaneVisible());
  QVERIFY(!window_->tabsPaneVisible());
  QVERIFY(window_->findChild<QWidget*>(QStringLiteral("bottomPane"))
              ->isHidden());
  auto* tabs = window_->findChild<QTabWidget*>(QStringLiteral("tabWidget"));
  QVERIFY(tabs != nullptr);
  QVERIFY(tabs->isHidden());

  window_->setCompactMode(false);
  QCoreApplication::processEvents();
  QVERIFY(window_->logPaneVisible());
  QVERIFY(window_->tabsPaneVisible());
  QVERIFY(!window_->findChild<QWidget*>(QStringLiteral("bottomPane"))
               ->isHidden());
  QVERIFY(!tabs->isHidden());
}

void TestMainWindow::panesToggleRestore() {
  window_->show();
  window_->resize(1024, 600);
  window_->setCompactMode(true);
  QCoreApplication::processEvents();
  auto* bottom = window_->findChild<QWidget*>(QStringLiteral("bottomPane"));
  auto* tabs = window_->findChild<QTabWidget*>(QStringLiteral("tabWidget"));
  QVERIFY(bottom != nullptr);
  QVERIFY(tabs != nullptr);

  window_->SetLogPaneVisible(true);
  window_->SetTabsPaneVisible(true);
  QCoreApplication::processEvents();
  auto* vert = window_->findChild<QSplitter*>(QStringLiteral("verticalSplitter"));
  auto* main = window_->findChild<QSplitter*>(QStringLiteral("mainSplitter"));
  const QList<int> v_before = vert->sizes();
  const QList<int> h_before = main->sizes();

  window_->SetLogPaneVisible(false);
  window_->SetTabsPaneVisible(false);
  QCoreApplication::processEvents();
  QVERIFY(bottom->isHidden());
  QVERIFY(tabs->isHidden());

  window_->SetLogPaneVisible(true);
  window_->SetTabsPaneVisible(true);
  QCoreApplication::processEvents();
  QVERIFY(!bottom->isHidden());
  QVERIFY(!tabs->isHidden());
  QCOMPARE(vert->sizes().size(), v_before.size());
  QCOMPARE(main->sizes().size(), h_before.size());
  QVERIFY(vert->sizes().at(1) > 0);
  QVERIFY(main->sizes().at(1) > 0);
}

void TestMainWindow::panesSnapshotAndShortcuts() {
  window_->setCompactMode(true);
  QCoreApplication::processEvents();
  const QJsonObject ui = window_->stateJson().value(QStringLiteral("ui"))
                             .toObject();
  QCOMPARE(ui.value(QStringLiteral("logVisible")).toBool(), false);
  QCOMPARE(ui.value(QStringLiteral("tabsVisible")).toBool(), false);
  bool f9 = false;
  bool f10 = false;
  for (QShortcut* shortcut : window_->findChildren<QShortcut*>()) {
    if (shortcut->key() == QKeySequence(Qt::Key_F9)) f9 = true;
    if (shortcut->key() == QKeySequence(Qt::Key_F10)) f10 = true;
  }
  QVERIFY(f9);
  QVERIFY(f10);
}

void TestMainWindow::capabilitiesRequestedOncePerDevice() {
  window_->StartAutoConnect();
  QVERIFY(Accept());
  peer_->write("{\"event\":\"ipc.connected\",\"json\":true}\n");
  peer_->flush();
  ReadFor(250);

  peer_->write("{\"event\":\"video_params\",\"enabled\":true,"
               "\"device_id\":\"synthetic\"}\n");
  peer_->write("{\"event\":\"video_params\",\"enabled\":true,"
               "\"device_id\":\"synthetic\"}\n");
  peer_->flush();
  const QStringList lines = ReadFor(400);

  int count = 0;
  for (const QString& line : lines) {
    const QJsonObject obj = QJsonDocument::fromJson(line.toUtf8()).object();
    if (obj.value("cmd").toString() ==
        QStringLiteral("get_video_device_capabilities")) {
      ++count;
      QCOMPARE(obj.value("params").toObject().value("id").toString(),
               QStringLiteral("synthetic"));
    }
  }
  QCOMPARE(count, 1);
}

void TestMainWindow::signedInHydrationRequestsRoster() {
  window_->StartAutoConnect();
  QVERIFY(Accept());
  peer_->write("{\"event\":\"ipc.connected\",\"json\":true}\n");
  peer_->flush();
  ReadFor(250);

  peer_->write(
      "{\"event\":\"peer_connection_status\",\"signed_in\":true,"
      "\"my_id\":1,\"name\":\"robot01\",\"connected\":false,"
      "\"data_channel_open\":false,\"peer_id\":0}\n");
  peer_->flush();
  const QStringList lines = ReadFor(400);
  QVERIFY(ContainsCommand(lines, QStringLiteral("get_roster")));
  QVERIFY(!ContainsCommand(lines, QStringLiteral("register")));
}

void TestMainWindow::collectStatsSendsGetStats() {
  window_->StartAutoConnect();
  QVERIFY(Accept());
  peer_->write("{\"event\":\"ipc.connected\",\"json\":true}\n");
  peer_->flush();
  ReadFor(250);

  auto* collect =
      window_->findChild<QPushButton*>(QStringLiteral("diagCollectStats"));
  QVERIFY(collect != nullptr);
  collect->click();
  const QStringList lines = ReadFor(300);
  QVERIFY(ContainsCommand(lines, QStringLiteral("get_stats")));
}

void TestMainWindow::writesStateJsonOnChange() {
  const QString path =
      QDir::tempPath() + QStringLiteral("/tst_state_%1.json")
                             .arg(QCoreApplication::applicationPid());
  QFile::remove(path);
  window_->setStateJsonPath(path);
  window_->StartAutoConnect();
  QVERIFY(Accept());

  peer_->write("{\"event\":\"ipc.connected\",\"json\":true}\n");
  peer_->write("{\"event\":\"signal_client.signed_in\",\"id\":7}\n");
  peer_->write("{\"event\":\"signal_client.roster\",\"peers\":["
               "{\"id\":2,\"name\":\"beta\",\"state\":\"idle\"}]}\n");
  peer_->flush();

  auto read_state = [&]() -> QJsonObject {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    return QJsonDocument::fromJson(file.readAll()).object();
  };
  QTRY_VERIFY_WITH_TIMEOUT(read_state().value("schema").toInt() == 1, 3000);
  QTRY_VERIFY_WITH_TIMEOUT(
      read_state().value("connection").toObject().value("signedIn").toBool(),
      3000);
  QTRY_VERIFY_WITH_TIMEOUT(
      read_state().value("roster").toArray().size() == 1, 3000);
  QCOMPARE(read_state().value("roster").toArray().at(0).toObject()
               .value("name").toString(),
           QStringLiteral("beta"));

  const QString explicit_path =
      QDir::tempPath() + QStringLiteral("/tst_state_explicit_%1.json")
                             .arg(QCoreApplication::applicationPid());
  QFile::remove(explicit_path);
  QVERIFY(window_->writeStateJson(explicit_path));
  QFile file(explicit_path);
  QVERIFY(file.open(QIODevice::ReadOnly));
  const QJsonObject explicit_state =
      QJsonDocument::fromJson(file.readAll()).object();
  QCOMPARE(explicit_state.value("schema").toInt(), 1);
  QCOMPARE(explicit_state.value("connection").toObject()
               .value("signedIn").toBool(),
           true);

  QFile::remove(path);
  QFile::remove(explicit_path);
}

void TestMainWindow::linkStateSyncsThenConnects() {
  window_->StartAutoConnect();
  QVERIFY(Accept());
  peer_->write("{\"event\":\"ipc.connected\",\"json\":true}\n");
  peer_->flush();
  ReadFor(250);
  QCOMPARE(window_->appState()->data().backendLink,
           QStringLiteral("syncing"));

  SendHydrationReplies();
  QTRY_COMPARE_WITH_TIMEOUT(window_->appState()->data().backendLink,
                            QStringLiteral("connected"), 2000);
}

void TestMainWindow::socketLossShowsRetryState() {
  window_->StartAutoConnect();
  QVERIFY(Accept());
  peer_->write("{\"event\":\"ipc.connected\",\"json\":true}\n");
  peer_->flush();
  ReadFor(250);
  SendHydrationReplies();
  QTRY_COMPARE_WITH_TIMEOUT(window_->appState()->data().backendLink,
                            QStringLiteral("connected"), 2000);

  peer_->close();
  peer_->deleteLater();
  peer_ = nullptr;
  QTRY_COMPARE_WITH_TIMEOUT(window_->appState()->data().backendLink,
                            QStringLiteral("retrying"), 2000);
  QVERIFY(window_->appState()->data().reconnectAttempt >= 1);

  QTRY_VERIFY_WITH_TIMEOUT(server_.hasPendingConnections(), 3000);
  peer_ = server_.nextPendingConnection();
  QVERIFY(peer_ != nullptr);
  // 链路恢复但未握手：显示同步中；握手超时后回到 connected。
  QTRY_COMPARE_WITH_TIMEOUT(window_->appState()->data().backendLink,
                            QStringLiteral("connected"), 4000);
}

void TestMainWindow::logoutSendsSignalDisconnect() {
  window_->StartAutoConnect();
  QVERIFY(Accept());
  peer_->write("{\"event\":\"ipc.connected\",\"json\":true}\n");
  peer_->flush();
  ReadFor(250);
  SendHydrationReplies();
  QTRY_COMPARE_WITH_TIMEOUT(window_->appState()->data().backendLink,
                            QStringLiteral("connected"), 2000);

  peer_->write(
      "{\"event\":\"peer_connection_status\",\"signed_in\":true,"
      "\"my_id\":1,\"name\":\"robot01\",\"connected\":false,"
      "\"data_channel_open\":false,\"peer_id\":0}\n");
  peer_->flush();
  ReadFor(300);

  auto* logout =
      window_->findChild<QPushButton*>(QStringLiteral("logoutButton"));
  QVERIFY(logout != nullptr);
  QVERIFY(logout->isEnabled());
  logout->click();
  const QStringList lines = ReadFor(300);
  QVERIFY(ContainsCommand(lines, QStringLiteral("signal_disconnect")));
}

void TestMainWindow::diagnosticsKeepsVideoStageVisible() {
  window_->StartAutoConnect();
  QVERIFY(Accept());
  auto* tabs = window_->findChild<QTabWidget*>(QStringLiteral("tabWidget"));
  auto* stage = window_->findChild<QWidget*>(QStringLiteral("videoStage"));
  QVERIFY(tabs != nullptr);
  QVERIFY(stage != nullptr);
  tabs->setCurrentIndex(3);
  QCoreApplication::processEvents();
  QVERIFY(!stage->isHidden());
}

void TestMainWindow::diagnosticsTabRefreshesAll() {
  window_->StartAutoConnect();
  QVERIFY(Accept());
  auto* tabs = window_->findChild<QTabWidget*>(QStringLiteral("tabWidget"));
  QVERIFY(tabs != nullptr);
  tabs->setCurrentIndex(3);
  const QStringList lines = ReadFor(400);
  QVERIFY(ContainsCommand(lines, QStringLiteral("peer_connection_status")));
  QVERIFY(ContainsCommand(lines, QStringLiteral("get_ice_config")));
  QVERIFY(ContainsCommand(lines, QStringLiteral("get_stats")));
  QVERIFY(ContainsCommand(lines, QStringLiteral("get_video_status")));
  QVERIFY(ContainsCommand(lines, QStringLiteral("get_audio_config")));
  QVERIFY(ContainsCommand(lines, QStringLiteral("get_video_render")));
}

void TestMainWindow::renderTogglesFlowIntoSnapshot() {
  auto* remote =
      window_->findChild<QCheckBox*>(QStringLiteral("renderRemoteCheck"));
  auto* local = window_->findChild<QCheckBox*>(QStringLiteral("renderLocalCheck"));
  QVERIFY(remote && local);
  QVERIFY(remote->isChecked());
  QVERIFY(local->isChecked());

  remote->setChecked(false);
  const QString path =
      QDir::tempPath() + QStringLiteral("/tst_render_%1.json")
                             .arg(QCoreApplication::applicationPid());
  QFile::remove(path);
  QVERIFY(window_->writeStateJson(path));
  QFile file(path);
  QVERIFY(file.open(QIODevice::ReadOnly));
  const QJsonObject state =
      QJsonDocument::fromJson(file.readAll()).object();
  file.close();
  QFile::remove(path);

  const QJsonObject render =
      state.value("video").toObject().value("render").toObject();
  QCOMPARE(render.value("remoteEnabled").toBool(), false);
  QCOMPARE(render.value("localEnabled").toBool(), true);
  QCOMPARE(render.value("mainChannel").toString(), QStringLiteral("remote"));
  QVERIFY(render.value("remote").toObject().contains("frames"));
  QVERIFY(render.value("local").toObject().contains("stale"));
}

void TestMainWindow::profileSuccessReQueriesStatus() {
  window_->StartAutoConnect();
  QVERIFY(Accept());
  peer_->write("{\"event\":\"ipc.connected\",\"json\":true}\n");
  peer_->flush();
  ReadFor(300);
  peer_->write(
      "{\"event\":\"video_profile\",\"width\":1280,\"height\":720,"
      "\"fps\":30,\"result\":\"success\"}\n");
  peer_->flush();
  const QStringList lines = ReadFor(400);
  QVERIFY(ContainsCommand(lines, QStringLiteral("get_video_status")));
}


void TestMainWindow::remoteTabPresentByDefault() {
  auto* tabs = window_->findChild<QTabWidget*>(QStringLiteral("tabWidget"));
  QVERIFY(tabs != nullptr);
  QCOMPARE(tabs->count(), 5);
  QCOMPARE(tabs->tabText(4), QStringLiteral("远端设备"));
  QVERIFY(window_->findChild<QWidget*>(
              QStringLiteral("remoteDevicesPanel")) != nullptr);
}

void TestMainWindow::remoteTabHiddenByEnv() {
  qputenv("WEBRTC_UI_REMOTE_PAGE", "0");
  MainWindow hidden;
  qunsetenv("WEBRTC_UI_REMOTE_PAGE");
  auto* tabs = hidden.findChild<QTabWidget*>(QStringLiteral("tabWidget"));
  QVERIFY(tabs != nullptr);
  QCOMPARE(tabs->count(), 4);
  QVERIFY(hidden.findChild<QWidget*>(
              QStringLiteral("remoteDevicesPanel")) == nullptr);
}

void TestMainWindow::remoteAllowRowOnlyForAgent() {
  auto* row =
      window_->findChild<QWidget*>(QStringLiteral("remoteAllowRow"));
  QVERIFY(row != nullptr);
  QVERIFY(row->isHidden());

  qputenv("WEBRTC_UI_REMOTE_AGENT", "1");
  MainWindow agent;
  qunsetenv("WEBRTC_UI_REMOTE_AGENT");
  auto* agent_row =
      agent.findChild<QWidget*>(QStringLiteral("remoteAllowRow"));
  QVERIFY(agent_row != nullptr);
  QVERIFY(!agent_row->isHidden());
  auto* check =
      agent.findChild<QCheckBox*>(QStringLiteral("remoteAllowCheck"));
  QVERIFY(check != nullptr);
  QVERIFY(check->isChecked());
}

void TestMainWindow::rcMessageDoesNotReachChatLog() {
  window_->StartAutoConnect();
  QVERIFY(Accept());
  peer_->write("{\"event\":\"ipc.connected\",\"json\":true}\n");
  peer_->flush();
  ReadFor(200);
  peer_->write(
      "{\"event\":\"data_channel_msg\",\"text\":"
      "\"{\\\"rc\\\":{\\\"v\\\":1,\\\"id\\\":1,\\\"ok\\\":true}}\"}\n");
  peer_->write(
      "{\"event\":\"data_channel_msg\",\"text\":\"plain chat\"}\n");
  peer_->flush();
  QTest::qWait(200);
  const auto& messages = window_->appState()->data().recentMessages;
  QCOMPARE(messages.size(), 1);
  QCOMPARE(messages.first().text, QStringLiteral("plain chat"));
}


void TestMainWindow::robotKeyboardRouting() {
  window_->StartAutoConnect();
  QVERIFY(Accept());
  peer_->write("{\"event\":\"ipc.connected\",\"json\":true}\n");
  peer_->flush();
  ReadFor(200);
  peer_->write("{\"event\":\"signal_client.incoming_call\",\"from\":2}\n");
  peer_->write("{\"event\":\"data_channel.state\",\"state\":\"open\"}\n");
  peer_->flush();
  QTest::qWait(200);

  auto robot_move = [](const QStringList& lines) {
    for (const QString& line : lines) {
      const QJsonObject obj = QJsonDocument::fromJson(line.toUtf8()).object();
      if (obj.value("cmd").toString() != "data_channel_msg") continue;
      const QString text =
          obj.value("params").toObject().value("text").toString();
      const QJsonObject robot =
          QJsonDocument::fromJson(text.toUtf8()).object()
              .value("robot").toObject();
      if (robot.value("type").toString() == "move") return true;
    }
    return false;
  };
  auto robot_stop = [](const QStringList& lines) {
    for (const QString& line : lines) {
      const QJsonObject obj = QJsonDocument::fromJson(line.toUtf8()).object();
      if (obj.value("cmd").toString() != "data_channel_msg") continue;
      const QString text =
          obj.value("params").toObject().value("text").toString();
      const QJsonObject robot =
          QJsonDocument::fromJson(text.toUtf8()).object()
              .value("robot").toObject();
      if (robot.value("type").toString() == "stop") return true;
    }
    return false;
  };

  auto* enable =
      window_->findChild<QCheckBox*>(QStringLiteral("robotEnableCheck"));
  QVERIFY(enable != nullptr);
  QVERIFY(enable->isEnabled());
  enable->setChecked(true);
  QTest::qWait(50);
  window_->activateWindow();
  QApplication::setActiveWindow(window_);
  if (QWidget* focus = QApplication::focusWidget()) focus->clearFocus();
  window_->setFocus(Qt::OtherFocusReason);
  QTest::qWait(120);
  QApplication::sendEvent(window_, new QEvent(QEvent::WindowActivate));
  QVERIFY(qobject_cast<QLineEdit*>(QApplication::focusWidget()) == nullptr);
  int ack_seq = 1;
  auto send_ack = [this, &ack_seq] {
    const QString text = QStringLiteral(
        "{\"robot\":{\"v\":1,\"ack\":%1,\"ok\":true,"
        "\"serial\":true}}").arg(ack_seq++);
    QJsonObject event;
    event["event"] = "data_channel_msg";
    event["text"] = text;
    peer_->write(QJsonDocument(event).toJson(QJsonDocument::Compact) + "\n");
    peer_->flush();
    QTest::qWait(30);
  };
  QTest::keyPress(window_, Qt::Key_W);
  QVERIFY(robot_move(ReadFor(300)));
  send_ack();
  QTest::keyRelease(window_, Qt::Key_W);
  QVERIFY(robot_stop(ReadFor(300)));
  send_ack();

  auto* log_model =
      window_->findChild<EventLogModel*>(QStringLiteral("eventLogModel"));
  QVERIFY(log_model != nullptr);
  bool saw_key_log = false;
  for (int i = 0; i < log_model->rowCount(); ++i) {
    const QString text =
        log_model->data(log_model->index(i), Qt::DisplayRole).toString();
    if (text.contains(QStringLiteral("dc.robot")) &&
        text.contains(QStringLiteral("按下 W"))) {
      saw_key_log = true;
    }
  }
  QVERIFY(saw_key_log);

  // 输入框聚焦时不采集 WASD。
  auto* raw = window_->findChild<QLineEdit*>(
      QStringLiteral("rawConsoleEdit"));
  QVERIFY(raw != nullptr);
  window_->activateWindow();
  QApplication::setActiveWindow(window_);
  raw->setFocus(Qt::OtherFocusReason);
  QTest::qWait(100);
  QCOMPARE(QApplication::focusWidget(), static_cast<QWidget*>(raw));
  QTest::keyPress(window_, Qt::Key_W);
  QVERIFY(!robot_move(ReadFor(250)));
  QTest::keyRelease(window_, Qt::Key_W);

  // 窗口失焦：移动后立即停止。
  raw->clearFocus();
  if (QWidget* focus = QApplication::focusWidget()) focus->clearFocus();
  window_->setFocus(Qt::OtherFocusReason);
  QTest::qWait(80);
  QTest::keyPress(window_, Qt::Key_W);
  QVERIFY(robot_move(ReadFor(300)));
  send_ack();
  QEvent deactivate(QEvent::WindowDeactivate);
  QApplication::sendEvent(window_, &deactivate);
  QVERIFY(robot_stop(ReadFor(300)));
  send_ack();
  QTest::keyRelease(window_, Qt::Key_W);
  QEvent activate(QEvent::WindowActivate);
  QApplication::sendEvent(window_, &activate);

  // 空格急停：取消启用。
  QTest::keyPress(window_, Qt::Key_W);
  QTest::qWait(30);
  QTest::keyPress(window_, Qt::Key_Space);
  QTest::keyRelease(window_, Qt::Key_Space);
  QTest::qWait(80);
  QVERIFY(!enable->isChecked());
}


QTEST_MAIN(TestMainWindow)
#include "tst_main_window.moc"
