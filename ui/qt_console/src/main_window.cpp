#include "main_window.h"

#include <QClipboard>
#include <QCloseEvent>
#include <QComboBox>
#include <QGuiApplication>
#include <QFrame>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QListView>
#include <QPushButton>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSettings>
#include <QSplitter>
#include <QStatusBar>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>

#include "app_state.h"
#include "backend_client.h"
#include "command_registry.h"
#include "event_log_model.h"
#include "panels/audio_panel.h"
#include "panels/call_panel.h"
#include "panels/diagnostics_panel.h"
#include "panels/video_panel.h"
#include "raw_console.h"
#include "session_bar.h"
#include "stats_controller.h"
#include "video_stage.h"

namespace {

QLabel* MakePlaceholder(const QString& text) {
  auto* label = new QLabel(text);
  label->setAlignment(Qt::AlignCenter);
  label->setStyleSheet("QLabel { color:#8B98A5; }");
  return label;
}

}  // namespace

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
  backend_ = new BackendClient(this);
  app_state_ = new AppState(this);
  log_model_ = new EventLogModel(this);
  log_model_->setObjectName(QStringLiteral("eventLogModel"));
  stats_controller_ = new StatsController(this);
  stats_controller_->setSender(
      [this](const QString& cmd, const QVariantMap& params) {
        return backend_->sendCommand(cmd, params);
      });
  state_write_timer_ = new QTimer(this);
  state_write_timer_->setSingleShot(true);
  state_write_timer_->setInterval(100);
  connect(state_write_timer_, &QTimer::timeout, this, [this] {
    writeStateJson(state_json_path_);
  });
  reconnect_timer_ = new QTimer(this);
  reconnect_timer_->setSingleShot(true);
  connect(reconnect_timer_, &QTimer::timeout, this, [this] {
    if (want_connected_ && !backend_->isConnected()) {
      backend_->connectToDaemon(session_bar_->socketPath());
    }
  });

  setWindowTitle(QStringLiteral("WebRTC 控制台"));
  setMinimumSize(1280, 720);
  BuildUi();
  ConnectSignals();
  RestoreSettings();
  ApplyState();
}

void MainWindow::BuildUi() {
  auto* root = new QWidget(this);
  auto* root_layout = new QVBoxLayout(root);
  root_layout->setContentsMargins(0, 0, 0, 0);
  root_layout->setSpacing(0);

  session_bar_ = new SessionBar(root);
  session_bar_->setFixedHeight(40);
  root_layout->addWidget(session_bar_);

  main_splitter_ = new QSplitter(Qt::Horizontal, root);
  main_splitter_->setChildrenCollapsible(false);
  BuildVideoStage();
  BuildTabs();
  main_splitter_->addWidget(video_stage_);
  main_splitter_->addWidget(tabs_);
  main_splitter_->setStretchFactor(0, 3);
  main_splitter_->setStretchFactor(1, 2);
  main_splitter_->setSizes({960, 600});

  auto* bottom = new QWidget(root);
  auto* bottom_layout = new QVBoxLayout(bottom);
  bottom_layout->setContentsMargins(0, 0, 0, 0);
  bottom_layout->setSpacing(0);
  BuildBottomPane(bottom_layout);

  auto* vertical = new QSplitter(Qt::Vertical, root);
  vertical->setChildrenCollapsible(false);
  vertical->addWidget(main_splitter_);
  vertical->addWidget(bottom);
  vertical->setStretchFactor(0, 4);
  vertical->setStretchFactor(1, 1);
  vertical->setSizes({680, 180});
  root_layout->addWidget(vertical, 1);

  setCentralWidget(root);

  auto make_metric = [this]() {
    auto* label = new QLabel(this);
    label->setStyleSheet("QLabel { color:#8B98A5; padding:0 6px; }");
    return label;
  };
  sb_peer_ = make_metric();
  sb_fps_ = make_metric();
  sb_bitrate_ = make_metric();
  sb_rtt_ = make_metric();
  sb_loss_ = make_metric();
  sb_level_ = make_metric();
  statusBar()->addPermanentWidget(sb_peer_);
  statusBar()->addPermanentWidget(sb_fps_);
  statusBar()->addPermanentWidget(sb_bitrate_);
  statusBar()->addPermanentWidget(sb_rtt_);
  statusBar()->addPermanentWidget(sb_loss_);
  statusBar()->addPermanentWidget(sb_level_);
}

void MainWindow::BuildVideoStage() {
  video_stage_ = new VideoStage(this);
}

void MainWindow::BuildTabs() {
  tabs_ = new QTabWidget(this);
  tabs_->setObjectName(QStringLiteral("tabWidget"));

  call_panel_ = new CallPanel(tabs_);
  call_panel_->setObjectName(QStringLiteral("callPanel"));
  tabs_->addTab(call_panel_, QStringLiteral("通话"));

  video_panel_ = new VideoPanel(tabs_);
  tabs_->addTab(video_panel_, QStringLiteral("视频"));

  audio_panel_ = new AudioPanel(tabs_);
  tabs_->addTab(audio_panel_, QStringLiteral("音频"));

  diagnostics_panel_ = new DiagnosticsPanel(stats_controller_, tabs_);
  diagnostics_panel_->setObjectName(QStringLiteral("diagnosticsTab"));
  tabs_->addTab(diagnostics_panel_, QStringLiteral("诊断"));
}

void MainWindow::BuildBottomPane(QVBoxLayout* layout) {
  auto* filter_row = new QWidget(this);
  auto* filter_layout = new QHBoxLayout(filter_row);
  filter_layout->setContentsMargins(8, 4, 8, 2);
  filter_layout->setSpacing(6);
  auto* label = new QLabel(QStringLiteral("事件日志"), filter_row);
  label->setStyleSheet("QLabel { color:#8B98A5; }");
  filter_layout->addWidget(label);

  log_filter_ = new QComboBox(filter_row);
  log_filter_->setObjectName(QStringLiteral("logFilter"));
  log_filter_->addItem(QStringLiteral("全部"), "all");
  log_filter_->addItem(QStringLiteral("信令"), "signal");
  log_filter_->addItem(QStringLiteral("媒体"), "media");
  log_filter_->addItem(QStringLiteral("错误"), "error");
  filter_layout->addWidget(log_filter_);

  pause_button_ = new QPushButton(QStringLiteral("暂停"), filter_row);
  pause_button_->setObjectName(QStringLiteral("logPause"));
  pause_button_->setCheckable(true);
  filter_layout->addWidget(pause_button_);
  clear_button_ = new QPushButton(QStringLiteral("清空"), filter_row);
  clear_button_->setObjectName(QStringLiteral("logClear"));
  filter_layout->addWidget(clear_button_);
  filter_layout->addStretch(1);
  layout->addWidget(filter_row);

  log_view_ = new QListView(this);
  log_view_->setObjectName(QStringLiteral("eventLog"));
  log_view_->setModel(log_model_);
  log_view_->setUniformItemSizes(true);
  log_view_->setStyleSheet(
      "QListView { background:#0B0E12; color:#C9D1D9;"
      " font-family:monospace; font-size:13px; }");
  layout->addWidget(log_view_, 1);

  raw_console_ = new RawConsole(this);
  raw_console_->setObjectName(QStringLiteral("rawConsole"));
  layout->addWidget(raw_console_);
}

void MainWindow::ConnectSignals() {
  connect(backend_, &BackendClient::eventReceived, this, &MainWindow::OnEvent);
  connect(backend_, &BackendClient::localError, this,
          [this](const QString& message) {
            AppendLocalLog(QStringLiteral("local.error"), message);
          });
  connect(backend_, &BackendClient::disconnected, this, [this] {
    QJsonObject event;
    event["event"] = "ipc.disconnected";
    app_state_->apply(event);
    stats_controller_->OnDisconnected();
    roster_requested_ = false;
    statusBar()->showMessage(QStringLiteral("已断开"));
    if (want_connected_) {
      reconnect_timer_->start(reconnect_delay_ms_);
    }
  });
  connect(backend_, &BackendClient::connected, this, [this] {
    reconnect_timer_->stop();
    stats_controller_->OnConnected();
    statusBar()->showMessage(QStringLiteral("已连接，等待握手"));
  });

  connect(app_state_, &AppState::changed, this, &MainWindow::ApplyState);
  connect(stats_controller_, &StatsController::changed, this,
          &MainWindow::ApplyState);

  connect(session_bar_, &SessionBar::connectRequested, this,
          [this](const QString& path) {
            if (path.isEmpty()) {
              AppendLocalLog(QStringLiteral("local.error"),
                             QStringLiteral("socket 路径为空"));
              return;
            }
            want_connected_ = true;
            reconnect_timer_->stop();
            backend_->connectToDaemon(path);
          });
  connect(session_bar_, &SessionBar::disconnectRequested, this, [this] {
    want_connected_ = false;
    reconnect_timer_->stop();
    backend_->disconnectFromDaemon();
  });
  connect(session_bar_, &SessionBar::registerRequested, this,
          [this](const QString&, const QString&) { RegisterFromBar(); });
  connect(session_bar_, &SessionBar::callRequested, this, [this](int peer) {
    SendCommand(QStringLiteral("call"), {{"peer_id", peer}});
  });
  connect(session_bar_, &SessionBar::hangupRequested, this,
          [this] { SendCommand(QStringLiteral("leave")); });
  connect(session_bar_, &SessionBar::refreshRosterRequested, this,
          [this] { SendCommand(QStringLiteral("get_roster")); });

  connect(call_panel_, &CallPanel::commandRequested, this,
          [this](const QString& cmd, const QVariantMap& params) {
            SendCommand(cmd, params);
          });
  connect(video_panel_, &VideoPanel::commandRequested, this,
          [this](const QString& cmd, const QVariantMap& params) {
            SendCommand(cmd, params);
          });
  connect(audio_panel_, &AudioPanel::commandRequested, this,
          [this](const QString& cmd, const QVariantMap& params) {
            SendCommand(cmd, params);
          });
  connect(diagnostics_panel_, &DiagnosticsPanel::commandRequested, this,
          [this](const QString& cmd, const QVariantMap& params) {
            SendCommand(cmd, params);
          });
  connect(video_stage_, &VideoStage::copyRequested, this,
          [this](const QString& text) {
            QGuiApplication::clipboard()->setText(text);
            AppendLocalLog(QStringLiteral("local.info"),
                           QStringLiteral("已复制段名：%1").arg(text));
          });
  connect(tabs_, &QTabWidget::currentChanged, this, [this](int index) {
    // 诊断页占满主区：隐藏视频占位，让详情有足够空间。
    video_stage_->setVisible(index != 3);
    if (index != 3 && video_stage_->width() == 0) {
      main_splitter_->setSizes({960, 600});
    }
    if (!backend_->isConnected()) return;
    if (index == 1) {
      SendCommand(QStringLiteral("get_video_status"));
      SendCommand(QStringLiteral("get_video_devices"));
    } else if (index == 2) {
      SendCommand(QStringLiteral("get_audio_status"));
      SendCommand(QStringLiteral("get_audio_devices"));
      SendCommand(QStringLiteral("get_audio_output_devices"));
      SendCommand(QStringLiteral("get_audio_config"));
    } else if (index == 3) {
      SendCommand(QStringLiteral("peer_connection_status"));
      SendCommand(QStringLiteral("get_ice_config"));
      SendCommand(QStringLiteral("get_video_status"));
      SendCommand(QStringLiteral("get_video_devices"));
      SendCommand(QStringLiteral("get_audio_status"));
      SendCommand(QStringLiteral("get_audio_config"));
      SendCommand(QStringLiteral("get_audio_devices"));
      SendCommand(QStringLiteral("get_audio_output_devices"));
    }
  });

  connect(raw_console_, &RawConsole::commandEntered, this,
          &MainWindow::OnRawCommand);

  connect(log_filter_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
          [this](int) {
            log_model_->setFilter(log_filter_->currentData().toString());
          });
  connect(pause_button_, &QPushButton::toggled, this, [this](bool paused) {
    log_model_->setPaused(paused);
    pause_button_->setText(paused ? QStringLiteral("继续")
                                  : QStringLiteral("暂停"));
  });
  connect(clear_button_, &QPushButton::clicked, log_model_,
          &EventLogModel::clear);
}

void MainWindow::OnEvent(const QJsonObject& event) {
  const QString name = event.value("event").toString();
  if (name == "ipc.connected") {
    backend_->setJsonSupported(event.value("json").toBool(false));
    raw_console_->setJsonEnabled(backend_->jsonSupported());
    // 等 peer_connection_status 回来再决定是否注册：直接 register 会关闭
    // 已有信令连接并挂断正在进行的通话。
    auto_register_pending_ = auto_register_requested_;
    roster_requested_ = false;
    Hydrate();
  }
  log_model_->append(event);
  app_state_->apply(event);
  stats_controller_->OnEvent(event);
  if (name == "peer_connection_status" && auto_register_pending_) {
    if (!app_state_->data().signedIn) RegisterFromBar();
    auto_register_pending_ = false;
  }
  // 连接到已登录的 daemon 时，服务器不会重推 roster，需要主动拉一次。
  if (name == "peer_connection_status" && app_state_->data().signedIn &&
      !roster_requested_) {
    roster_requested_ = true;
    SendCommand(QStringLiteral("get_roster"));
  }
  // 选定设备（含水合）后自动拉一次能力，驱动档位列表。
  if ((name == "video_params" || name == "video_devices" ||
       name == "video_device") &&
      !app_state_->data().videoDeviceId.isEmpty() &&
      app_state_->data().videoDeviceId != caps_requested_for_) {
    caps_requested_for_ = app_state_->data().videoDeviceId;
    SendCommand(QStringLiteral("get_video_device_capabilities"),
                {{"id", caps_requested_for_}});
  }
  if (!log_model_->paused()) log_view_->scrollToBottom();
}

void MainWindow::Hydrate() {
  SendCommand(QStringLiteral("peer_connection_status"));
  SendCommand(QStringLiteral("get_ice_config"));
  SendCommand(QStringLiteral("get_video_status"));
  SendCommand(QStringLiteral("get_video_devices"));
  SendCommand(QStringLiteral("get_audio_status"));
  SendCommand(QStringLiteral("get_audio_devices"));
  SendCommand(QStringLiteral("get_audio_output_devices"));
  SendCommand(QStringLiteral("get_audio_config"));
  SendCommand(QStringLiteral("get_video_render"),
              {{"channel", QStringLiteral("remote")}});
  SendCommand(QStringLiteral("get_video_render"),
              {{"channel", QStringLiteral("local")}});
}

void MainWindow::OnRawCommand(const QString& line, bool jsonMode) {
  if (line.startsWith('{')) {
    backend_->sendText(line);
    return;
  }
  if (!jsonMode) {
    backend_->sendText(line);
    return;
  }
  QString cmd;
  QStringList args;
  QString error;
  if (!CommandRegistry::parseLine(line, &cmd, &args, &error)) {
    AppendLocalLog(QStringLiteral("command.parse_error"), error);
    return;
  }
  QVariantMap params;
  if (!CommandRegistry::argsToParams(cmd, args, &params, &error)) {
    AppendLocalLog(QStringLiteral("command.parse_error"), error);
    return;
  }
  SendCommand(cmd, params);
}

void MainWindow::SendCommand(const QString& cmd, const QVariantMap& params) {
  if (!backend_->sendCommand(cmd, params)) {
    AppendLocalLog(QStringLiteral("local.error"),
                   QStringLiteral("命令未发送：%1").arg(cmd));
    return;
  }
  if (cmd == QStringLiteral("call") && !app_state_->data().inCall) {
    app_state_->setOutgoingCallPeer(params.value("peer_id").toInt());
  }
  // 消息类命令本地回显：daemon 不会把“自己发出的消息”广播回来。
  if (cmd == QStringLiteral("data_channel_msg")) {
    AppendLocalLog(
        QStringLiteral("local.sent"),
        QStringLiteral("数据通道已发送: %1").arg(params.value("text").toString()));
  } else if (cmd == QStringLiteral("signal_msg")) {
    AppendLocalLog(
        QStringLiteral("local.sent"),
        QStringLiteral("信令已发送 #%1: %2")
            .arg(params.value("peer_id").toInt())
            .arg(params.value("text").toString()));
  }
}

void MainWindow::RegisterFromBar() {
  const QString name = session_bar_->clientName();
  if (name.isEmpty()) {
    AppendLocalLog(QStringLiteral("local.error"),
                   QStringLiteral("名字不能为空"));
    return;
  }
  QString host = session_bar_->server();
  int port = 0;
  const int colon = host.lastIndexOf(':');
  if (colon > 0) {
    bool ok = false;
    const int parsed = host.mid(colon + 1).toInt(&ok);
    if (ok) {
      port = parsed;
      host = host.left(colon);
    }
  }
  QVariantMap params;
  params["name"] = name;
  if (!host.isEmpty()) params["server"] = host;
  if (port > 0) params["port"] = port;
  SendCommand(QStringLiteral("register"), params);
}

void MainWindow::StartAutoConnect() {
  want_connected_ = true;
  QTimer::singleShot(0, this, [this] {
    backend_->connectToDaemon(session_bar_->socketPath());
  });
}

void MainWindow::StartAutoRegister() {
  auto_register_requested_ = true;
  auto_register_pending_ = true;
}

void MainWindow::AppendLocalLog(const QString& event, const QString& msg) {
  QJsonObject object;
  object["event"] = event;
  object["msg"] = msg;
  log_model_->append(object);
}

void MainWindow::ApplyState() {
  const AppStateData& state = app_state_->data();
  session_bar_->applyState(state);
  call_panel_->applyState(state);
  video_panel_->applyState(state);
  audio_panel_->applyState(state);
  diagnostics_panel_->setSnapshot(app_state_->snapshot());
  diagnostics_panel_->applyState(state);

  if (state.remoteShmReady || !state.remoteShm.isEmpty()) {
    video_stage_->setRemoteChannel(state.remoteShm, state.remoteShmReady);
  } else {
    video_stage_->clearRemote();
  }
  if (state.localShmReady || !state.localShm.isEmpty()) {
    video_stage_->setLocalChannel(state.localShm, state.localShmReady);
  } else {
    video_stage_->clearLocal();
  }

  QString status;
  if (!state.socketConnected) {
    status = QStringLiteral("未连接");
  } else if (!state.signedIn) {
    status = QStringLiteral("已连接 · 未登录信令");
  } else {
    status = QStringLiteral("已登录 #%1").arg(state.myId);
    if (state.inCall) {
      status += QStringLiteral(" · 通话中 peer #%1").arg(state.peerId);
    } else {
      status += QStringLiteral(" · 空闲");
    }
  }
  if (!state.lastError.isEmpty()) {
    status += QStringLiteral(" · %1").arg(state.lastError);
  }
  statusBar()->showMessage(status);

  const bool video_fresh =
      stats_controller_ != nullptr && stats_controller_->videoFresh();
  const bool audio_fresh =
      stats_controller_ != nullptr && stats_controller_->audioFresh();
  sb_peer_->setText(state.inCall ? QStringLiteral("peer #%1").arg(state.peerId)
                                 : QStringLiteral("peer –"));
  sb_fps_->setText(video_fresh && state.videoStats.fps > 0
                       ? QStringLiteral("fps %1").arg(state.videoStats.fps)
                       : QStringLiteral("fps –"));
  sb_bitrate_->setText(
      video_fresh && state.actualBitrateBps > 0
          ? QStringLiteral("%1 kbps").arg(state.actualBitrateBps / 1000)
          : QStringLiteral("码率 –"));
  const int rtt = video_fresh && state.videoStats.rttMs > 0
                      ? state.videoStats.rttMs
                      : audio_fresh ? state.audioStats.remoteRttMs : 0;
  sb_rtt_->setText(rtt > 0 ? QStringLiteral("rtt %1ms").arg(rtt)
                           : QStringLiteral("rtt –"));
  sb_loss_->setText(video_fresh && state.videoStats.packetsLost > 0
                        ? QStringLiteral("loss %1").arg(state.videoStats.packetsLost)
                        : QStringLiteral("loss –"));
  sb_level_->setText(audio_fresh && state.audioStats.recvLevel > 0
                         ? QStringLiteral("level %1").arg(
                               state.audioStats.recvLevel, 0, 'f', 2)
                         : QStringLiteral("level –"));
  ScheduleStateWrite();
}

void MainWindow::setStateJsonPath(const QString& path) {
  state_json_path_ = path;
  if (!state_json_path_.isEmpty()) ScheduleStateWrite();
}

void MainWindow::setCommandLogPath(const QString& path) {
  backend_->setCommandLogPath(path);
}

void MainWindow::ScheduleStateWrite() {
  if (state_json_path_.isEmpty() || state_write_timer_ == nullptr) return;
  state_write_timer_->start();
}

QJsonObject MainWindow::BuildStateJson() const {
  QJsonObject root = app_state_->snapshot();

  QJsonObject video = root.value("video").toObject();
  QJsonObject video_stats;
  video_stats["continuous"] = stats_controller_->videoContinuous();
  video_stats["intervalMs"] = stats_controller_->videoIntervalMs();
  video_stats["fresh"] = stats_controller_->videoFresh();
  video_stats["ageMs"] = stats_controller_->videoAgeMs();
  video["stats"] = video_stats;
  root["video"] = video;

  QJsonObject audio = root.value("audio").toObject();
  QJsonObject audio_stats;
  audio_stats["continuous"] = stats_controller_->audioContinuous();
  audio_stats["intervalMs"] = stats_controller_->audioIntervalMs();
  audio_stats["fresh"] = stats_controller_->audioFresh();
  audio_stats["ageMs"] = stats_controller_->audioAgeMs();
  audio["stats"] = audio_stats;
  root["audio"] = audio;

  QJsonObject ui;
  ui["tab"] = tabs_ != nullptr ? tabs_->currentIndex() : 0;
  ui["diagPage"] =
      diagnostics_panel_ != nullptr ? diagnostics_panel_->currentPage() : 0;
  root["ui"] = ui;
  return root;
}

bool MainWindow::writeStateJson(const QString& path) {
  if (path.isEmpty()) return false;
  QSaveFile file(path);
  if (!file.open(QIODevice::WriteOnly)) return false;
  file.write(QJsonDocument(BuildStateJson()).toJson(QJsonDocument::Indented));
  return file.commit();
}

void MainWindow::setSocketPath(const QString& path) {
  session_bar_->setSocketPath(path);
}

void MainWindow::setServer(const QString& server) {
  session_bar_->setServer(server);
}

void MainWindow::setClientName(const QString& name) {
  session_bar_->setClientName(name);
}

void MainWindow::RestoreSettings() {
  QSettings settings;
  const QByteArray geometry = settings.value("window/geometry").toByteArray();
  if (!geometry.isEmpty()) {
    restoreGeometry(geometry);
  } else {
    resize(1600, 900);
  }
  session_bar_->setSocketPath(
      settings.value("session/socket", "/tmp/webrtc_engine.sock").toString());
  session_bar_->setServer(settings.value("session/server").toString());
  session_bar_->setClientName(settings.value("session/name").toString());
}

void MainWindow::SaveSettings() {
  QSettings settings;
  settings.setValue("window/geometry", saveGeometry());
  settings.setValue("session/socket", session_bar_->socketPath());
  settings.setValue("session/server", session_bar_->server());
  settings.setValue("session/name", session_bar_->clientName());
}

void MainWindow::closeEvent(QCloseEvent* event) {
  SaveSettings();
  if (!state_json_path_.isEmpty()) writeStateJson(state_json_path_);
  backend_->disconnectFromDaemon();
  QMainWindow::closeEvent(event);
}
