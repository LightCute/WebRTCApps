#include "main_window.h"

#include <algorithm>

#include <QCheckBox>
#include <QJsonArray>
#include <QClipboard>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QCloseEvent>
#include <QComboBox>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QTextCursor>
#include <QTextEdit>
#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QThread>
#include <QGuiApplication>
#include <QFrame>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QListView>
#include <QPushButton>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLocalSocket>
#include <QProcess>
#include <QProcessEnvironment>
#include <QFile>
#include <QSaveFile>
#include <QScreen>
#include <QScrollArea>
#include <QShortcut>
#include <QSettings>
#include <QSplitter>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>

#include "app_state.h"
#include "backend_client.h"
#include "command_registry.h"
#include "event_log_model.h"
#include "panels/audio_panel.h"
#include "panels/connection_panel.h"
#include "panels/diagnostics_panel.h"
#include "panels/remote_devices_panel.h"
#include "panels/video_panel.h"
#include "raw_console.h"
#include "remote/remote_agent.h"
#include "remote/remote_controller.h"
#include "robot/robot_agent.h"
#include "robot/robot_controller.h"
#include "session_bar.h"
#include "stats_controller.h"
#include "video_stage.h"

namespace {

bool EnvFlag(const char* name, bool fallback) {
  const QByteArray value = qgetenv(name).trimmed().toLower();
  if (value.isEmpty()) return fallback;
  if (value == "1" || value == "true" || value == "on") return true;
  if (value == "0" || value == "false" || value == "off") return false;
  return fallback;
}

}  // namespace

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
  remote_page_enabled_ = EnvFlag("WEBRTC_UI_REMOTE_PAGE", true);
  remote_agent_enabled_ = EnvFlag("WEBRTC_UI_REMOTE_AGENT", false);
  robot_agent_enabled_ = EnvFlag("WEBRTC_UI_ROBOT_AGENT", false);
  backend_ = new BackendClient(this);
  app_state_ = new AppState(this);
  if (remote_page_enabled_) {
    remote_controller_ = new RemoteController(backend_, this);
  }
  if (remote_agent_enabled_) {
    remote_agent_ = new RemoteAgent(backend_, app_state_, this);
  }
  if (remote_page_enabled_) {
    robot_controller_ = new RobotController(backend_, this);
  }
  if (robot_agent_enabled_) {
    robot_agent_ = new RobotAgent(backend_, this);
  }
  app_state_->setRemoteAgentEnabled(remote_agent_enabled_);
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
  // 渲染统计（fps/frames）在 VideoStage 内部更新，不经过 AppState；
  // 黑盒测试依赖 state.json 读到最新值，因此周期刷新快照（防抖写）。
  auto* render_state_timer = new QTimer(this);
  render_state_timer->setInterval(500);
  connect(render_state_timer, &QTimer::timeout, this, [this] {
    if (!state_json_path_.isEmpty() && backend_->isConnected()) {
      ScheduleStateWrite();
    }
  });
  render_state_timer->start();
  reconnect_timer_ = new QTimer(this);
  reconnect_timer_->setSingleShot(true);
  connect(reconnect_timer_, &QTimer::timeout, this, [this] {
    if (want_connected_ && !backend_->isConnected()) {
      backend_->connectToDaemon(session_bar_->socketPath());
    }
  });
  // 重试倒计时只影响状态条文案，不参与连接逻辑。
  retry_countdown_timer_ = new QTimer(this);
  retry_countdown_timer_->setInterval(200);
  connect(retry_countdown_timer_, &QTimer::timeout, this,
          &MainWindow::UpdateRetryCountdown);
  // 重连后的水合窗口：全部查询回齐或超时后解除“同步中”。
  hydration_timer_ = new QTimer(this);
  hydration_timer_->setSingleShot(true);
  hydration_timer_->setInterval(2000);
  connect(hydration_timer_, &QTimer::timeout, this,
          &MainWindow::FinishHydration);

  setWindowTitle(QStringLiteral("WebRTC 控制台"));
  setMinimumSize(640, 480);
  BuildUi();
  ConnectSignals();
  qApp->installEventFilter(this);
  if (remote_agent_ != nullptr &&
      !EnvFlag("WEBRTC_UI_REMOTE_ALLOW", true)) {
    remote_agent_->SetAllowed(false);
  }
  auto* log_shortcut = new QShortcut(QKeySequence(Qt::Key_F9), this);
  connect(log_shortcut, &QShortcut::activated, this,
          [this] { SetLogPaneVisible(!log_visible_); });
  auto* tabs_shortcut = new QShortcut(QKeySequence(Qt::Key_F10), this);
  connect(tabs_shortcut, &QShortcut::activated, this,
          [this] { SetTabsPaneVisible(!tabs_visible_); });
  RestoreSettings();
  ApplyState();
  StartSubtitleServer();
  StartCaptionAsr();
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
  main_splitter_->setObjectName(QStringLiteral("mainSplitter"));
  main_splitter_->setChildrenCollapsible(false);
  BuildVideoStage();
  BuildTabs();
  main_splitter_->addWidget(video_stage_);
  main_splitter_->addWidget(tabs_);
  main_splitter_->setStretchFactor(0, 3);
  main_splitter_->setStretchFactor(1, 2);
  main_splitter_->setSizes({960, 600});

  bottom_pane_ = new QWidget(root);
  bottom_pane_->setObjectName(QStringLiteral("bottomPane"));
  auto* bottom = bottom_pane_;
  auto* bottom_layout = new QVBoxLayout(bottom);
  bottom_layout->setContentsMargins(0, 0, 0, 0);
  bottom_layout->setSpacing(0);
  BuildBottomPane(bottom_layout);

  vertical_splitter_ = new QSplitter(Qt::Vertical, root);
  vertical_splitter_->setObjectName(QStringLiteral("verticalSplitter"));
  vertical_splitter_->setChildrenCollapsible(false);
  vertical_splitter_->addWidget(main_splitter_);
  vertical_splitter_->addWidget(bottom);
  vertical_splitter_->setStretchFactor(0, 4);
  vertical_splitter_->setStretchFactor(1, 1);
  vertical_splitter_->setSizes({680, 180});
  root_layout->addWidget(vertical_splitter_, 1);

  setCentralWidget(root);
}

void MainWindow::BuildVideoStage() {
  video_stage_ = new VideoStage(this);
  video_stage_->setObjectName(QStringLiteral("videoStage"));
  connect(video_stage_, &VideoStage::captionSubmitted, this,
          [this](const QString& text) {
            SendCaption(text, QStringLiteral("text"), true);
          });
}

void MainWindow::BuildTabs() {
  tabs_ = new QTabWidget(this);
  tabs_->setObjectName(QStringLiteral("tabWidget"));

  // 小屏（1024x600）下页面内容可能超出高度：给三个配置页套滚动区，
  // 诊断页自身已带滚动，保持原样。
  auto add_scrolled = [this](QWidget* page, const QString& title) {
    auto* scroll = new QScrollArea(tabs_);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidget(page);
    tabs_->addTab(scroll, title);
  };

  connection_panel_ = new ConnectionPanel(tabs_);
  connection_panel_->setObjectName(QStringLiteral("connectionPanel"));
  add_scrolled(connection_panel_, QStringLiteral("连接"));

  video_panel_ = new VideoPanel(tabs_);
  add_scrolled(video_panel_, QStringLiteral("视频"));

  audio_panel_ = new AudioPanel(tabs_);
  add_scrolled(audio_panel_, QStringLiteral("音频"));

  diagnostics_panel_ = new DiagnosticsPanel(stats_controller_, tabs_);
  diagnostics_panel_->setObjectName(QStringLiteral("diagnosticsTab"));
  tabs_->addTab(diagnostics_panel_, QStringLiteral("诊断"));

  // 远端设备页只给 PC；板卡通过 WEBRTC_UI_REMOTE_PAGE=0 隐藏，
  // 但 agent 逻辑仍常驻。追加在最后，避免改变现有页签索引。
  if (remote_page_enabled_) {
    remote_panel_ = new RemoteDevicesPanel(tabs_);
    remote_panel_->setObjectName(QStringLiteral("remoteDevicesPanel"));
    add_scrolled(remote_panel_, QStringLiteral("远端设备"));
  }
  BuildAssistantTab();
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
  log_filter_->addItem(QStringLiteral("连接"), "connection");
  log_filter_->addItem(QStringLiteral("信令"), "signal");
  log_filter_->addItem(QStringLiteral("DC"), "dc");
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
    if (remote_controller_ != nullptr) remote_controller_->OnDcClosed();
    if (remote_agent_ != nullptr) remote_agent_->SetDcOpen(false);
    if (robot_controller_ != nullptr) robot_controller_->SetDcOpen(false);
    if (robot_agent_ != nullptr) robot_agent_->SetDcOpen(false);
    stats_controller_->OnDisconnected();
    roster_requested_ = false;
    hydration_timer_->stop();
    pending_hydration_.clear();
    if (want_connected_) {
      ++retry_attempt_;
      ScheduleRetry();
    } else {
      reconnect_timer_->stop();
      retry_countdown_timer_->stop();
      app_state_->setBackendLink(QStringLiteral("disconnected"));
    }
  });
  connect(backend_, &BackendClient::connected, this, [this] {
    reconnect_timer_->stop();
    retry_countdown_timer_->stop();
    stats_controller_->OnConnected();
    // 链路已恢复但还没握手：先显示“同步中”，2s 内没等到 ipc.connected
    // 也解除同步，避免状态条永久卡住。
    app_state_->setBackendLink(QStringLiteral("syncing"));
    if (pending_hydration_.isEmpty()) hydration_timer_->start();
  });

  connect(app_state_, &AppState::changed, this, &MainWindow::ApplyState);
  connect(stats_controller_, &StatsController::changed, this,
          &MainWindow::ApplyState);

  connect(session_bar_, &SessionBar::logPaneToggled, this,
          &MainWindow::SetLogPaneVisible);
  connect(session_bar_, &SessionBar::tabsPaneToggled, this,
          &MainWindow::SetTabsPaneVisible);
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
    retry_countdown_timer_->stop();
    hydration_timer_->stop();
    pending_hydration_.clear();
    app_state_->setBackendLink(QStringLiteral("disconnected"));
    backend_->disconnectFromDaemon();
  });

  connect(connection_panel_, &ConnectionPanel::commandRequested, this,
          [this](const QString& cmd, const QVariantMap& params) {
            SendCommand(cmd, params);
          });
  connect(connection_panel_, &ConnectionPanel::registerRequested, this,
          &MainWindow::RegisterFromBar);
  connect(connection_panel_, &ConnectionPanel::reconnectNowRequested, this,
          &MainWindow::ReconnectNow);
  connect(video_panel_, &VideoPanel::commandRequested, this,
          [this](const QString& cmd, const QVariantMap& params) {
            SendCommand(cmd, params);
          });
  connect(video_panel_, &VideoPanel::remoteRenderToggled, this, [this](bool on) {
    video_stage_->setRemoteRenderEnabled(on);
    QSettings().setValue("ui/renderRemote2", on);
  });
  connect(video_panel_, &VideoPanel::localRenderToggled, this, [this](bool on) {
    video_stage_->setLocalRenderEnabled(on);
    QSettings().setValue("ui/renderLocal2", on);
  });
  connect(audio_panel_, &AudioPanel::commandRequested, this,
          [this](const QString& cmd, const QVariantMap& params) {
            SendCommand(cmd, params);
          });
  connect(diagnostics_panel_, &DiagnosticsPanel::commandRequested, this,
          [this](const QString& cmd, const QVariantMap& params) {
            SendCommand(cmd, params);
          });
  connect(diagnostics_panel_, &DiagnosticsPanel::remoteAllowedChanged, this,
          [this](bool allowed) {
            if (remote_agent_) remote_agent_->SetAllowed(allowed);
          });
  if (remote_panel_ != nullptr && remote_controller_ != nullptr) {
    connect(remote_panel_, &RemoteDevicesPanel::remoteRequested, this,
            [this](const QString& op, const QVariantMap& params) {
              remote_controller_->Request(op, params);
            });
  }
  if (remote_controller_ != nullptr) {
    connect(remote_controller_, &RemoteController::eventReceived, this,
            &MainWindow::HandleRemoteEvent);
  }
  if (remote_agent_ != nullptr) {
    connect(remote_agent_, &RemoteAgent::eventReceived, this,
            &MainWindow::HandleRemoteEvent);
  }
  if (robot_controller_ != nullptr) {
    connect(robot_controller_, &RobotController::eventReceived, this,
            &MainWindow::HandleRobotEvent);
  }
  if (robot_agent_ != nullptr) {
    connect(robot_agent_, &RobotAgent::eventReceived, this,
            &MainWindow::HandleRobotEvent);
  }
  if (remote_panel_ != nullptr && robot_controller_ != nullptr) {
    connect(remote_panel_, &RemoteDevicesPanel::robotEnableChanged, this,
            [this](bool on) { robot_controller_->Enable(on); });
    connect(remote_panel_, &RemoteDevicesPanel::robotSpeedChanged, this,
            [this](int percent) {
              robot_controller_->SetSpeedPercent(percent);
            });
    connect(remote_panel_, &RemoteDevicesPanel::robotStopRequested, this,
            [this] { robot_controller_->EmergencyStop(); });
  }
  connect(video_stage_, &VideoStage::copyRequested, this,
          [this](const QString& text) {
            QGuiApplication::clipboard()->setText(text);
            AppendLocalLog(QStringLiteral("local.info"),
                           QStringLiteral("已复制段名：%1").arg(text));
          });
  connect(tabs_, &QTabWidget::currentChanged, this, [this](int index) {
    if (!backend_->isConnected()) return;
    if (index == 1) {
      SendCommand(QStringLiteral("get_video_status"));
      SendCommand(QStringLiteral("get_video_devices"));
      // 视频页不做手动刷新，切页时补一次渲染段查询。
      SendCommand(QStringLiteral("get_video_render"),
                  {{"channel", QStringLiteral("remote")}});
      SendCommand(QStringLiteral("get_video_render"),
                  {{"channel", QStringLiteral("local")}});
    } else if (index == 2) {
      SendCommand(QStringLiteral("get_audio_status"));
      SendCommand(QStringLiteral("get_audio_devices"));
      SendCommand(QStringLiteral("get_audio_output_devices"));
      SendCommand(QStringLiteral("get_audio_config"));
    } else if (index == 3) {
      diagnostics_panel_->RefreshAll();
    } else if (index == 4 && remote_controller_ != nullptr) {
      remote_controller_->EnsureHandshake();
      remote_controller_->Request(QStringLiteral("list"));
      remote_controller_->Request(QStringLiteral("status"));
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
  // 语音助手与通话互斥：来电/接通即暂停，挂断/失败恢复。
  if (name == "signal_client.incoming_call") {
    SetAssistantCallActive(true);
  } else if (name == "peer_connection.state") {
    const QString st = event.value("state").toString();
    if (st == "connected") SetAssistantCallActive(true);
    else if (st == "closed" || st == "failed")
      SetAssistantCallActive(false);
  } else if (name == "signal_client.call_ended") {
    SetAssistantCallActive(false);
  }
  // rc 协议消息优先消费，不进入聊天日志；普通 data_channel_msg 原样处理。
  if (name == "data_channel_msg") {
    const QString text = event.value("text").toString();
    // 字幕协议优先：{"cap":{"v":1,"text":...,"kind":"text|asr"}}
    const QJsonDocument cap_doc = QJsonDocument::fromJson(text.toUtf8());
    if (cap_doc.isObject() && cap_doc.object().contains(QStringLiteral("cap"))) {
      const QJsonObject cap =
          cap_doc.object().value(QStringLiteral("cap")).toObject();
      if (cap.value(QStringLiteral("v")).toInt() == 1) {
        const QString cap_text =
            cap.value(QStringLiteral("text")).toString().left(200);
        const QString cap_kind =
            cap.value(QStringLiteral("kind")).toString(
                QStringLiteral("text"));
        if (!cap_text.isEmpty()) {
          HandleCaption(cap_text, cap_kind);
          return;
        }
      }
    }
    if (remote_controller_ != nullptr &&
        remote_controller_->HandleDcMessage(text)) {
      return;
    }
    if (remote_agent_ != nullptr && remote_agent_->HandleDcMessage(text)) {
      return;
    }
    if (robot_controller_ != nullptr &&
        robot_controller_->HandleDcMessage(text)) {
      return;
    }
    if (robot_agent_ != nullptr && robot_agent_->HandleDcMessage(text)) {
      return;
    }
  }
  if (name == "command.result") {
    const int ipc_id = event.value("id").toInt(-1);
    const bool internal =
        (remote_controller_ != nullptr &&
         remote_controller_->IsInternalIpcId(ipc_id)) ||
        (remote_agent_ != nullptr && remote_agent_->IsInternalIpcId(ipc_id)) ||
        (robot_controller_ != nullptr &&
         robot_controller_->IsInternalIpcId(ipc_id)) ||
        (robot_agent_ != nullptr && robot_agent_->IsInternalIpcId(ipc_id));
    if (internal) {
      // agent 仍需消费自己的 command.result；但不写入用户可见的 actions。
      if (remote_agent_ != nullptr) remote_agent_->OnBackendEvent(event);
      return;
    }
  }
  if (name == "ipc.connected") {
    backend_->setJsonSupported(event.value("json").toBool(false));
    raw_console_->setJsonEnabled(backend_->jsonSupported());
    // 等 peer_connection_status 回来再决定是否注册：直接 register 会关闭
    // 已有信令连接并挂断正在进行的通话。
    auto_register_pending_ = auto_register_requested_;
    roster_requested_ = false;
    retry_attempt_ = 0;
    app_state_->setBackendLink(QStringLiteral("syncing"));
    BeginHydrationTracking();
    Hydrate();
  }
  log_model_->append(event);
  app_state_->apply(event);
  if (name == "data_channel.state") {
    const bool open =
        event.value("state").toString() == QStringLiteral("open");
    if (remote_controller_ != nullptr) remote_controller_->SetDcOpen(open);
    if (remote_agent_ != nullptr) remote_agent_->SetDcOpen(open);
    if (robot_controller_ != nullptr) robot_controller_->SetDcOpen(open);
    if (robot_agent_ != nullptr) robot_agent_->SetDcOpen(open);
  }
  if (name == "peer_connection_status") {
    const bool open = app_state_->data().dcOpen;
    if (remote_controller_ != nullptr) remote_controller_->SetDcOpen(open);
    if (remote_agent_ != nullptr) remote_agent_->SetDcOpen(open);
    if (robot_controller_ != nullptr) robot_controller_->SetDcOpen(open);
    if (robot_agent_ != nullptr) robot_agent_->SetDcOpen(open);
  }
  if (remote_agent_ != nullptr) remote_agent_->OnBackendEvent(event);
  stats_controller_->OnEvent(event);
  if (name == "command.result") {
    // 统一给每条命令一条可见的成功/失败反馈（黑盒按日志着色断言）。
    const QString cmd = event.value("cmd").toString();
    const bool ok = event.value("ok").toBool(true);
    const QString code = event.value("code").toString();
    const QString msg = event.value("msg").toString();
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const QString key = cmd + (ok ? "|ok|" : "|fail|") + code;
    if (key != last_result_key_ || now - last_result_ms_ > 1000) {
      last_result_key_ = key;
      last_result_ms_ = now;
      QString text = cmd.isEmpty() ? (ok ? QStringLiteral("ok")
                                         : QStringLiteral("failed"))
                                   : cmd + (ok ? QStringLiteral(" ok")
                                               : QStringLiteral(" failed"));
      if (!code.isEmpty()) text += QStringLiteral(" code=") + code;
      if (!msg.isEmpty()) text += QStringLiteral(" ") + msg;
      AppendLocalLog(ok ? QStringLiteral("local.result")
                        : QStringLiteral("local.error"),
                     text);
    }
  }
  if (!pending_hydration_.isEmpty()) {
    // 失败的水合查询只回 command.result（例如渲染段还没建），
    // 也要算该查询已完成，否则要空等 2s 超时。
    QString completed = name;
    if (name == "command.result") {
      const QString cmd = event.value("cmd").toString();
      if (cmd == "peer_connection_status") {
        completed = QStringLiteral("peer_connection_status");
      } else if (cmd == "get_ice_config") {
        completed = QStringLiteral("ice_config");
      } else if (cmd == "get_video_status") {
        completed = QStringLiteral("video_params");
      } else if (cmd == "get_video_devices") {
        completed = QStringLiteral("video_devices");
      } else if (cmd == "get_audio_status") {
        completed = QStringLiteral("audio_status");
      } else if (cmd == "get_audio_devices") {
        completed = QStringLiteral("audio_devices");
      } else if (cmd == "get_audio_output_devices") {
        completed = QStringLiteral("audio_output_devices");
      } else if (cmd == "get_audio_config") {
        completed = QStringLiteral("audio_config");
      } else if (cmd == "get_video_render") {
        completed = QStringLiteral("video_render");
      } else {
        completed.clear();
      }
    }
    const int index = pending_hydration_.indexOf(completed);
    if (!completed.isEmpty() && index >= 0) {
      pending_hydration_.removeAt(index);
      if (pending_hydration_.isEmpty()) FinishHydration();
    }
  }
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
  // 档位应用成功后回查一次权威状态：切换采集源可能伴随异步变化，
  // 以 video_params 为准修正 UI 显示的档位。
  if (name == "video_profile" &&
      event.value("result").toString() == "success") {
    SendCommand(QStringLiteral("get_video_status"));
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

void MainWindow::BeginHydrationTracking() {
  // 每条水合查询都有一个回显事件；video_render 发两次（remote/local）。
  pending_hydration_ = QStringList{
      QStringLiteral("peer_connection_status"),
      QStringLiteral("ice_config"),
      QStringLiteral("video_params"),
      QStringLiteral("video_devices"),
      QStringLiteral("audio_status"),
      QStringLiteral("audio_devices"),
      QStringLiteral("audio_output_devices"),
      QStringLiteral("audio_config"),
      QStringLiteral("video_render"),
      QStringLiteral("video_render"),
  };
  hydration_timer_->start();
}

void MainWindow::FinishHydration() {
  hydration_timer_->stop();
  pending_hydration_.clear();
  app_state_->setBackendLink(QStringLiteral("connected"));
}

void MainWindow::ScheduleRetry() {
  retry_at_ms_ =
      QDateTime::currentMSecsSinceEpoch() + reconnect_delay_ms_;
  app_state_->setBackendLink(QStringLiteral("retrying"), retry_attempt_,
                             reconnect_delay_ms_);
  retry_countdown_timer_->start();
  reconnect_timer_->start(reconnect_delay_ms_);
}

void MainWindow::UpdateRetryCountdown() {
  const qint64 remaining =
      retry_at_ms_ - QDateTime::currentMSecsSinceEpoch();
  if (remaining <= 0) {
    retry_countdown_timer_->stop();
    app_state_->setBackendLink(QStringLiteral("retrying"), retry_attempt_, 0);
    return;
  }
  app_state_->setBackendLink(QStringLiteral("retrying"), retry_attempt_,
                             static_cast<int>(remaining));
}

void MainWindow::ReconnectNow() {
  if (backend_->isConnected()) return;
  want_connected_ = true;
  reconnect_timer_->stop();
  retry_countdown_timer_->stop();
  app_state_->setBackendLink(QStringLiteral("retrying"), retry_attempt_, 0);
  backend_->connectToDaemon(session_bar_->socketPath());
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

void MainWindow::HandleCaption(const QString& text, const QString& kind) {
  qInfo() << "subtitle" << kind << text;
  if (kind == QStringLiteral("asr")) {
    video_stage_->ShowAsrCaption(text);
    AppendLocalLog(QStringLiteral("subtitle.asr"),
                   QStringLiteral("识别: %1").arg(text));
  } else {
    video_stage_->ShowTextCaption(text);
    AppendLocalLog(QStringLiteral("subtitle.text"),
                   QStringLiteral("字幕: %1").arg(text));
  }
  ScheduleStateWrite();
}

void MainWindow::SendCaption(const QString& text, const QString& kind,
                             bool local_echo) {
  const QString clean = text.left(200);
  if (clean.isEmpty()) return;
  QJsonObject cap;
  cap[QStringLiteral("v")] = 1;
  cap[QStringLiteral("seq")] = ++caption_seq_;
  cap[QStringLiteral("text")] = clean;
  cap[QStringLiteral("kind")] = kind;
  QJsonObject root;
  root[QStringLiteral("cap")] = cap;
  SendCommand(QStringLiteral("data_channel_msg"),
              {{QStringLiteral("text"),
                QString::fromUtf8(
                    QJsonDocument(root).toJson(QJsonDocument::Compact))}});
  if (local_echo) HandleCaption(clean, kind);
}

void MainWindow::HandleLocalAsr(const QString& text) {
  const QString clean = text.trimmed().left(200);
  if (clean.isEmpty()) return;
  HandleCaption(clean, QStringLiteral("asr"));   // 本端底部显示
  SendCaption(clean, QStringLiteral("asr"), false);  // 回传对端确认
}

void MainWindow::StartSubtitleServer() {
  subtitle_socket_ = qEnvironmentVariable(
      "WEBRTC_SUBTITLE_SOCKET", "/tmp/wc_subtitle.sock");
  QLocalServer::removeServer(subtitle_socket_);
  subtitle_server_ = new QLocalServer(this);
  connect(subtitle_server_, &QLocalServer::newConnection, this, [this] {
    while (QLocalSocket* sock = subtitle_server_->nextPendingConnection()) {
      connect(sock, &QLocalSocket::readyRead, this, [this, sock] {
        while (sock->canReadLine()) {
          const QByteArray line = sock->readLine().trimmed();
          const QJsonDocument doc = QJsonDocument::fromJson(line);
          if (!doc.isObject()) continue;
          const QString text =
              doc.object().value(QStringLiteral("text")).toString();
          if (!text.isEmpty()) HandleLocalAsr(text);
        }
      });
      connect(sock, &QLocalSocket::disconnected, sock,
              &QObject::deleteLater);
    }
  });
  if (!subtitle_server_->listen(subtitle_socket_)) {
    qWarning() << "subtitle server listen failed" << subtitle_socket_
               << subtitle_server_->errorString();
  }
}

void MainWindow::StartCaptionAsr() {
  if (asr_process_ != nullptr) return;  // 幂等：已在运行
  const QString script = qEnvironmentVariable(
      "WEBRTC_CAPTION_ASR",
      "/home/elf/voice_assistant/remote_asr_caption.py");
  if (!QFile::exists(script)) return;  // PC 上不启动
  QString python = qEnvironmentVariable(
      "VOICE_PYTHON", "/home/elf/miniconda3/envs/tts/bin/python");
  if (!QFile::exists(python)) python = QStringLiteral("/usr/bin/python3");
  asr_process_ = new QProcess(this);
  asr_process_->setProcessChannelMode(QProcess::MergedChannels);
  const QString pcm_socket = qEnvironmentVariable(
      "WEBRTC_REMOTE_AUDIO_TAP", "/tmp/wc_remote_audio.sock");
  connect(asr_process_, &QProcess::readyRead, this, [this] {
    const QByteArray out = asr_process_->readAll().trimmed();
    if (!out.isEmpty()) {
      qInfo().noquote() << "caption_asr:" << QString::fromUtf8(out);
    }
  });
  connect(asr_process_,
          QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
          [this](int code, QProcess::ExitStatus) {
            qWarning() << "caption_asr exited" << code;
            // 清空指针：之后关闭助手时会重新拉起（StartCaptionAsr 幂等）。
            if (asr_process_ != nullptr) {
              asr_process_->deleteLater();
              asr_process_ = nullptr;
            }
          });
  asr_process_->start(python,
                      {script, QStringLiteral("--pcm-socket"), pcm_socket,
                       QStringLiteral("--caption-socket"), subtitle_socket_});
  qInfo() << "caption_asr start" << python << script << pcm_socket;
}


// ============================ 语音助手（板卡） ============================

bool MainWindow::AssistantAvailable() const {
  return QFile::exists(QStringLiteral("/home/elf/voice_assistant/voice_chat.py"));
}

void MainWindow::BuildAssistantTab() {
  if (!AssistantAvailable()) return;
  assistant_control_socket_ = QStringLiteral("/tmp/voice_chat.sock");
  assistant_tab_ = new QWidget(this);
  auto* lay = new QVBoxLayout(assistant_tab_);
  lay->setContentsMargins(12, 10, 12, 10);
  lay->setSpacing(6);
  assistant_toggle_ = new QCheckBox(
      QStringLiteral("启用语音助手（唤醒词：你好小伴 / 小伴小伴）"),
      assistant_tab_);
  assistant_status_ = new QLabel(QStringLiteral("状态：未启动"), assistant_tab_);
  assistant_detail_ = new QLabel(QString(), assistant_tab_);
  assistant_detail_->setWordWrap(true);
  assistant_detail_->setStyleSheet("color:#8B98A5;");
  assistant_log_ = new QTextEdit(assistant_tab_);
  assistant_log_->setReadOnly(true);
  assistant_log_->setPlaceholderText(QStringLiteral("最近对话"));
  assistant_clear_ = new QPushButton(QStringLiteral("清空会话"), assistant_tab_);
  assistant_compact_ = new QPushButton(QStringLiteral("压缩上下文"), assistant_tab_);
  auto* row = new QHBoxLayout();
  row->addWidget(assistant_clear_);
  row->addWidget(assistant_compact_);
  row->addStretch(1);
  lay->addWidget(assistant_toggle_);
  lay->addWidget(assistant_status_);
  lay->addWidget(assistant_detail_);
  lay->addLayout(row);
  lay->addWidget(assistant_log_, 1);
  tabs_->addTab(assistant_tab_, QStringLiteral("助手"));

  connect(assistant_toggle_, &QCheckBox::toggled, this, [this](bool on) {
    if (assistant_call_active_ && on) {
      assistant_toggle_->blockSignals(true);
      assistant_toggle_->setChecked(false);
      assistant_toggle_->blockSignals(false);
      return;
    }
    assistant_enabled_ = on;
    QSettings().setValue("assistant/enabled", on);
    if (on) {
      assistant_restarts_ = 0;
      StartAssistant();
    } else {
      StopAssistant();
      StartCaptionAsr();
    }
  });
  connect(assistant_clear_, &QPushButton::clicked, this, [this] {
    SendAssistant({{"cmd", "reset"}});
    assistant_history_count_ = -1;
    assistant_log_->clear();
  });
  connect(assistant_compact_, &QPushButton::clicked, this, [this] {
    SendAssistant({{"cmd", "compact"}});
  });

  assistant_timer_ = new QTimer(this);
  assistant_timer_->setInterval(1000);
  connect(assistant_timer_, &QTimer::timeout, this,
          &MainWindow::RefreshAssistant);
  assistant_timer_->start();
}

void MainWindow::StartAssistant() {
  if (!AssistantAvailable()) return;
  // 字幕 ASR 与语音助手共用 asr_server.py（同一份 SenseVoice），可同时运行。
  if (assistant_sock_ == nullptr) {
    assistant_sock_ = new QLocalSocket(this);
    connect(assistant_sock_, &QLocalSocket::readyRead, this,
            &MainWindow::OnAssistantData);
    connect(assistant_sock_, &QLocalSocket::errorOccurred, this,
            [this](QLocalSocket::LocalSocketError) {
              qWarning() << "assistant socket error"
                         << assistant_sock_->errorString();
            });
    connect(assistant_sock_, &QLocalSocket::connected, this, [this] {
      qInfo() << "assistant socket connected";
    });
  }
  if (assistant_sock_->state() != QLocalSocket::ConnectedState) {
    assistant_sock_->abort();
    assistant_sock_->connectToServer(assistant_control_socket_);
  }
  if (assistant_proc_ == nullptr) {
    assistant_proc_ = new QProcess(this);
    assistant_proc_->setProcessChannelMode(QProcess::MergedChannels);
    QProcessEnvironment envp = QProcessEnvironment::systemEnvironment();
    envp.insert("HOME", "/home/elf");
    envp.insert("XDG_RUNTIME_DIR", "/run/user/1000");
    assistant_proc_->setProcessEnvironment(envp);
    connect(assistant_proc_,
            QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this](int code, QProcess::ExitStatus) {
              qWarning() << "voice_chat exited" << code;
              assistant_proc_->deleteLater();
              assistant_proc_ = nullptr;
              if (assistant_enabled_ && !assistant_call_active_ &&
                  assistant_restarts_ < 3) {
                ++assistant_restarts_;
                QTimer::singleShot(2000, this, &MainWindow::StartAssistant);
              } else if (assistant_status_ != nullptr) {
                assistant_status_->setText(QStringLiteral("状态：已退出"));
              }
            });
    const QString py = QStringLiteral("/home/elf/miniconda3/envs/tts/bin/python");
    const QString script =
        QStringLiteral("/home/elf/voice_assistant/voice_chat.py");
    assistant_proc_->start(py, {script, "--backend", "auto",
                                "--state-file", "/tmp/voice_chat_state.json",
                                "--session-dir",
                                "/home/elf/voice_assistant/sessions",
                                "--control-socket",
                                assistant_control_socket_});
    assistant_owned_ = true;
    qInfo() << "voice_chat start";
    if (assistant_status_ != nullptr) {
      assistant_status_->setText(QStringLiteral("状态：启动中…"));
    }
  }
}

void MainWindow::StopAssistant() {
  if (assistant_sock_ != nullptr &&
      assistant_sock_->state() == QLocalSocket::ConnectedState) {
    SendAssistant({{"cmd", "stop"}});
    assistant_sock_->flush();
    assistant_sock_->waitForBytesWritten(200);
  }
  if (assistant_sock_ != nullptr) {
    assistant_sock_->abort();
    assistant_sock_->deleteLater();
    assistant_sock_ = nullptr;
  }
  if (assistant_proc_ != nullptr && assistant_owned_) {
    if (!assistant_proc_->waitForFinished(1500)) {
      assistant_proc_->terminate();
      if (!assistant_proc_->waitForFinished(1500)) assistant_proc_->kill();
    }
  }
  assistant_owned_ = false;
  if (assistant_status_ != nullptr) {
    assistant_status_->setText(QStringLiteral("状态：未启动"));
    assistant_detail_->clear();
  }
}

void MainWindow::SendAssistant(const QJsonObject& req) {
  if (assistant_sock_ == nullptr ||
      assistant_sock_->state() != QLocalSocket::ConnectedState) {
    return;
  }
  const QByteArray line =
      QJsonDocument(req).toJson(QJsonDocument::Compact) + "\n";
  assistant_sock_->write(line);
  assistant_sock_->flush();
}

void MainWindow::OnAssistantData() {
  if (assistant_sock_ == nullptr) return;
  assistant_buf_ += assistant_sock_->readAll();
  while (true) {
    const int idx = assistant_buf_.indexOf('\n');
    if (idx < 0) break;
    const QByteArray line = assistant_buf_.left(idx);
    assistant_buf_.remove(0, idx + 1);
    const QJsonDocument doc = QJsonDocument::fromJson(line);
    if (!doc.isObject()) continue;
    const QJsonObject obj = doc.object();
    if (!obj.value("ok").toBool(false)) continue;
    if (obj.contains("state")) {
      const QString state = obj.value("state").toString();
      static QString last_state;
      if (state != last_state) { last_state = state;
        qInfo() << "assistant state" << state; }
      assistant_state_ = state;
      QString label = state;
      if (state == "STANDBY") label = QStringLiteral("待机（监听唤醒词）");
      else if (state == "ACTIVE") label = QStringLiteral("会话中");
      else if (state == "PAUSED") {
        label = obj.value("paused_reason").toString() == "call"
                    ? QStringLiteral("通话中已暂停")
                    : QStringLiteral("已暂停");
      }
      if (assistant_status_ != nullptr) {
        assistant_status_->setText(QStringLiteral("状态：") + label);
      }
      const QString backend = obj.value("llm_backend").toString();
      const int turns = obj.value("turn_count").toInt();
      const int mem_mb = obj.value("mem_available_kb").toInt() / 1024;
      const bool unloaded = obj.value("llm_unloaded").toBool(false);
      if (assistant_detail_ != nullptr) {
        assistant_detail_->setText(
            QStringLiteral("后端：%1 · 轮次：%2 · 可用内存：%3MB%4")
                .arg(backend.isEmpty() ? QStringLiteral("-") : backend)
                .arg(turns)
                .arg(mem_mb)
                .arg(unloaded ? QStringLiteral(" · 本地模型已卸载") : QString()));
      }
      if (assistant_call_active_ && state != QStringLiteral("PAUSED")) {
        PauseAssistant(QStringLiteral("call"));
      }
      const int tc = obj.value("transcript_count").toInt(-1);
      if (tc >= 0 && tc != assistant_history_count_) {
        SendAssistant({{"cmd", "history"}});
      }
    }
    if (obj.contains("turns")) {
      const QJsonArray turns = obj.value("turns").toArray();
      assistant_history_count_ = turns.size();
      QString text;
      for (const auto& v : turns) {
        const QJsonObject t = v.toObject();
        const QString role = t.value("role").toString();
        text += (role == "user" ? QStringLiteral("你：")
                                : QStringLiteral("机器人："));
        text += t.value("text").toString();
        text += QStringLiteral("\n\n");
      }
      if (assistant_log_ != nullptr &&
          assistant_log_->toPlainText() != text.trimmed()) {
        assistant_log_->setPlainText(text.trimmed());
        assistant_log_->moveCursor(QTextCursor::End);
      }
    }
  }
}

void MainWindow::RefreshAssistant() {
  if (!assistant_enabled_) return;
  if (assistant_sock_ == nullptr) StartAssistant();
  if (assistant_sock_ != nullptr &&
      assistant_sock_->state() != QLocalSocket::ConnectedState) {
    assistant_sock_->abort();
    assistant_sock_->connectToServer(assistant_control_socket_);
    if (assistant_proc_ == nullptr && assistant_restarts_ < 3) {
      StartAssistant();
    }
    return;
  }
  if (assistant_sock_ != nullptr &&
      assistant_sock_->state() == QLocalSocket::ConnectedState) {
    static bool logged = false;
    if (!logged) { logged = true; qInfo() << "assistant polling"; }
    assistant_restarts_ = 0;
    SendAssistant({{"cmd", "status"}});
  }
}

void MainWindow::PauseAssistant(const QString& reason) {
  assistant_call_active_ = true;
  if (assistant_toggle_ != nullptr) assistant_toggle_->setEnabled(false);
  if (!assistant_enabled_) return;
  SendAssistant({{"cmd", "pause"}, {"reason", reason}});
  if (assistant_status_ != nullptr) {
    assistant_status_->setText(QStringLiteral("状态：通话中已暂停"));
  }
}

void MainWindow::ResumeAssistant() {
  assistant_call_active_ = false;
  if (assistant_toggle_ != nullptr) assistant_toggle_->setEnabled(true);
  if (!assistant_enabled_) return;
  SendAssistant({{"cmd", "resume"}});
  if (assistant_status_ != nullptr) {
    assistant_status_->setText(QStringLiteral("状态：恢复监听"));
  }
}

void MainWindow::SetAssistantCallActive(bool active) {
  if (active == assistant_call_active_) {
    if (active) PauseAssistant(QStringLiteral("call"));
    return;
  }
  if (active) {
    PauseAssistant(QStringLiteral("call"));
  } else {
    ResumeAssistant();
  }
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
  const QString name = connection_panel_->clientName();
  if (name.isEmpty()) {
    AppendLocalLog(QStringLiteral("local.error"),
                   QStringLiteral("名字不能为空"));
    return;
  }
  QString host = connection_panel_->server();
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

MainWindow::~MainWindow() {
  if (robot_agent_ != nullptr) robot_agent_->Shutdown();
  if (asr_process_ != nullptr) {
    asr_process_->terminate();
    if (!asr_process_->waitForFinished(1500)) asr_process_->kill();
  }
  if (subtitle_server_ != nullptr) subtitle_server_->close();
}

void MainWindow::HandleRobotEvent(const QJsonObject& event) {
  const QString name = event.value("event").toString();
  if (name == "dc.robot" || name == "dc.control") {
    AppendLocalLog(name, event.value("msg").toString());
    return;
  }
  const QString error = event.value("lastError").toString(
      event.value("error").toString());
  if (!error.isEmpty()) {
    AppendLocalLog(QStringLiteral("local.error"),
                   QStringLiteral("机器人：%1").arg(error));
  } else if (name == "robot_ack" &&
             !event.value("ok").toBool(true)) {
    AppendLocalLog(QStringLiteral("local.error"),
                   QStringLiteral("机器人：指令执行失败"));
  }
  app_state_->apply(event);
}

void MainWindow::HandleRemoteEvent(const QJsonObject& event) {
  const QString name = event.value("event").toString();
  if (name == "dc.control" || name == "dc.robot") {
    AppendLocalLog(name, event.value("msg").toString());
    return;
  }
  if (name == "remote_control.result") {
    const bool ok = event.value("ok").toBool(true);
    const QString cmd = event.value("cmd").toString();
    QString text = cmd.isEmpty() ? (ok ? QStringLiteral("ok")
                                      : QStringLiteral("failed"))
                                 : cmd + (ok ? QStringLiteral(" ok")
                                             : QStringLiteral(" failed"));
    const QString code = event.value("code").toString();
    const QString msg = event.value("msg").toString();
    if (!code.isEmpty()) text += QStringLiteral(" code=") + code;
    if (!msg.isEmpty()) text += QStringLiteral(" ") + msg;
    AppendLocalLog(ok ? QStringLiteral("local.result")
                      : QStringLiteral("local.error"),
                   text);
  } else if (name == "remote_policy") {
    AppendLocalLog(QStringLiteral("local.info"),
                   event.value("allowed").toBool(true)
                       ? QStringLiteral("远端控制：允许")
                       : QStringLiteral("远端控制：已关闭"));
  }
  app_state_->apply(event);
}

void MainWindow::ApplyState() {
  const AppStateData& state = app_state_->data();
  session_bar_->applyState(state);
  connection_panel_->applyState(state);
  video_panel_->applyState(state);
  audio_panel_->applyState(state);
  diagnostics_panel_->setSnapshot(app_state_->snapshot());
  diagnostics_panel_->applyState(state);
  if (remote_panel_ != nullptr) remote_panel_->applyState(state);

  if (state.remoteShmReady || !state.remoteShm.isEmpty()) {
    video_stage_->setRemoteChannel(state.remoteShm, state.remoteShmReady,
                                   state.remoteRender.dmaSocket,
                                   state.remoteRender.mode);
  } else {
    video_stage_->clearRemote();
  }
  if (state.localShmReady || !state.localShm.isEmpty()) {
    video_stage_->setLocalChannel(state.localShm, state.localShmReady,
                                  state.localRender.dmaSocket,
                                  state.localRender.mode);
  } else {
    video_stage_->clearLocal();
  }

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
  QJsonObject render = video.value("render").toObject();
  render["backend"] = video_stage_->renderBackend();
  render["remoteEnabled"] = video_stage_->remoteRenderEnabled();
  render["localEnabled"] = video_stage_->localRenderEnabled();
  render["mainChannel"] = video_stage_->mainChannel();
  auto merge_render_stats = [](QJsonObject target,
                               const VideoStage::ChannelStats& stats) {
    target["attached"] = stats.attached;
    target["frames"] = static_cast<double>(stats.frames);
    target["sourceFps"] = stats.sourceFps;
    target["displayFps"] = stats.displayFps;
    target["skipped"] = static_cast<double>(stats.skipped);
    target["drops"] = static_cast<double>(stats.drops);
    target["stale"] = stats.stale;
    target["staleMs"] = stats.staleMs;
    target["frameAgeMs"] = stats.frameAgeMs;
    target["e2eAgeMs"] = stats.e2eAgeMs;
    target["captureToRecvMs"] = stats.captureToRecvMs;
    target["jitterMs"] = stats.jitterMs;
    target["decodeMs"] = stats.decodeMs;
    target["shmMs"] = stats.shmMs;
    target["pipelineMs"] = stats.pipelineMs;
    target["uiWaitMs"] = stats.uiWaitMs;
    target["frameId"] = static_cast<double>(stats.frameId);
    if (stats.width > 0) target["width"] = stats.width;
    if (stats.height > 0) target["height"] = stats.height;
    return target;
  };
  render["remote"] =
      merge_render_stats(render.value("remote").toObject(),
                         video_stage_->remoteStats());
  render["local"] = merge_render_stats(render.value("local").toObject(),
                                       video_stage_->localStats());
  video["render"] = render;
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

  QJsonObject assistant;
  assistant["available"] = AssistantAvailable();
  assistant["enabled"] = assistant_enabled_;
  assistant["state"] = assistant_state_;
  assistant["callActive"] = assistant_call_active_;
  root["assistant"] = assistant;

  QJsonObject subtitle;
  subtitle["top"] = video_stage_ != nullptr ? video_stage_->TextCaption()
                                            : QString();
  subtitle["bottom"] = video_stage_ != nullptr ? video_stage_->AsrCaption()
                                               : QString();
  root["subtitle"] = subtitle;

  QJsonObject ui;
  ui["tab"] = tabs_ != nullptr ? tabs_->currentIndex() : 0;
  ui["diagPage"] =
      diagnostics_panel_ != nullptr ? diagnostics_panel_->currentPage() : 0;
  ui["compact"] = compact_mode_;
  ui["logVisible"] = log_visible_;
  ui["tabsVisible"] = tabs_visible_;
  ui["windowWidth"] = width();
  ui["windowHeight"] = height();
  if (screen() != nullptr) {
    const QRect avail = screen()->availableGeometry();
    ui["screenWidth"] = avail.width();
    ui["screenHeight"] = avail.height();
  }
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
  connection_panel_->setServer(server);
}

void MainWindow::setClientName(const QString& name) {
  connection_panel_->setClientName(name);
}

void MainWindow::SetLogPaneVisible(bool visible) {
  log_visible_ = visible;
  if (bottom_pane_ != nullptr && vertical_splitter_ != nullptr) {
    if (visible) {
      bottom_pane_->show();
      if (!saved_v_sizes_.isEmpty()) {
        vertical_splitter_->setSizes(saved_v_sizes_);
      }
    } else {
      saved_v_sizes_ = vertical_splitter_->sizes();
      bottom_pane_->hide();
    }
  }
  if (session_bar_ != nullptr) session_bar_->setLogPaneVisible(visible);
}

void MainWindow::SetTabsPaneVisible(bool visible) {
  tabs_visible_ = visible;
  if (tabs_ != nullptr && main_splitter_ != nullptr) {
    if (visible) {
      tabs_->show();
      if (compact_mode_) {
        // 小屏优先保证配置页可用宽度，否则连接页会出现横向滚动并裁掉左边缘。
        const int total = main_splitter_->width() > 0
                              ? main_splitter_->width()
                              : width();
        const int tabs_w =
            std::min(std::max(480, total - 480), std::max(320, total - 320));
        const int video_w = std::max(320, total - tabs_w);
        main_splitter_->setStretchFactor(0, 1);
        main_splitter_->setStretchFactor(1, 1);
        main_splitter_->setSizes({video_w, tabs_w});
      } else if (!saved_h_sizes_.isEmpty()) {
        main_splitter_->setSizes(saved_h_sizes_);
      }
    } else {
      saved_h_sizes_ = main_splitter_->sizes();
      tabs_->hide();
    }
  }
  if (session_bar_ != nullptr) session_bar_->setTabsPaneVisible(visible);
}

void MainWindow::setCompactMode(bool on) {
  compact_mode_ = on;
  const QRect avail = screen() != nullptr
                          ? screen()->availableGeometry()
                          : QRect(0, 0, 1024, 600);
  const int target_w = std::min(avail.width(), std::max(1, width()));
  const int target_h = std::min(avail.height(), std::max(1, height()));
  if (on) {
    setMinimumSize(640, 480);
    resize(target_w, target_h);
    if (session_bar_ != nullptr) session_bar_->setFixedHeight(34);
    if (main_splitter_ != nullptr) {
      main_splitter_->setStretchFactor(0, 1);
      main_splitter_->setStretchFactor(1, 1);
      main_splitter_->setSizes({target_w * 52 / 100, target_w * 48 / 100});
    }
    if (vertical_splitter_ != nullptr) {
      const int bottom = std::clamp(target_h / 4, 100, 150);
      vertical_splitter_->setChildrenCollapsible(true);
      vertical_splitter_->setSizes(
          {std::max(240, target_h - bottom), bottom});
    }
    if (log_view_ != nullptr) {
      log_view_->setStyleSheet(
          "QListView { background:#0B0E12; color:#C9D1D9;"
          " font-family:monospace; font-size:11px; }");
    }
    // 紧凑边距/标签内边距（只影响 Tab 外观）。
    setStyleSheet(QStringLiteral(
        "QTabWidget::pane { border:0; }"
        "QTabBar::tab { padding:3px 8px; }"));
    // 板卡小屏默认：日志与配置都收起，视频满屏；每次启动恢复该默认。
    SetLogPaneVisible(false);
    SetTabsPaneVisible(false);
  } else {
    setMinimumSize(1280, 720);
    if (session_bar_ != nullptr) session_bar_->setFixedHeight(40);
    if (main_splitter_ != nullptr) {
      main_splitter_->setStretchFactor(0, 3);
      main_splitter_->setStretchFactor(1, 2);
      main_splitter_->setSizes({960, 600});
    }
    if (vertical_splitter_ != nullptr) {
      vertical_splitter_->setChildrenCollapsible(false);
      vertical_splitter_->setSizes({680, 180});
    }
    if (log_view_ != nullptr) {
      log_view_->setStyleSheet(
          "QListView { background:#0B0E12; color:#C9D1D9;"
          " font-family:monospace; font-size:13px; }");
    }
    setStyleSheet(QString());
    SetLogPaneVisible(true);
    SetTabsPaneVisible(true);
  }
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
  connection_panel_->setServer(settings.value("session/server").toString());
  connection_panel_->setClientName(settings.value("session/name").toString());
  // v2 键：旧版本可能把本端预览持久化成 false（板卡上就出现过），
  // 导致双向视频时 PiP 永远不显示。换新键默认开启，用户仍可手动关闭。
  const bool render_remote = settings.value("ui/renderRemote2", true).toBool();
  const bool render_local = settings.value("ui/renderLocal2", true).toBool();
  video_panel_->setRemoteRenderEnabled(render_remote);
  video_panel_->setLocalRenderEnabled(render_local);
  video_stage_->setRemoteRenderEnabled(render_remote);
  video_stage_->setLocalRenderEnabled(render_local);
  if (assistant_toggle_ != nullptr) {
    const bool on = settings.value("assistant/enabled", false).toBool();
    assistant_toggle_->blockSignals(true);
    assistant_toggle_->setChecked(on);
    assistant_toggle_->blockSignals(false);
    assistant_enabled_ = on;
    if (on) QTimer::singleShot(0, this, &MainWindow::StartAssistant);
  }
}

void MainWindow::SaveSettings() {
  QSettings settings;
  settings.setValue("window/geometry", saveGeometry());
  settings.setValue("session/socket", session_bar_->socketPath());
  settings.setValue("session/server", connection_panel_->server());
  settings.setValue("session/name", connection_panel_->clientName());
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event) {
  if (robot_controller_ == nullptr) {
    return QMainWindow::eventFilter(watched, event);
  }
  const QEvent::Type type = event->type();
  if (type == QEvent::ApplicationDeactivate ||
      (type == QEvent::WindowDeactivate && watched == this)) {
    robot_controller_->FocusLost();
    return QMainWindow::eventFilter(watched, event);
  }
  if (type == QEvent::ApplicationActivate ||
      (type == QEvent::WindowActivate && watched == this)) {
    robot_controller_->SetWindowActive(true);
    return QMainWindow::eventFilter(watched, event);
  }
  if (type != QEvent::KeyPress && type != QEvent::KeyRelease) {
    return QMainWindow::eventFilter(watched, event);
  }
  if (!robot_controller_->enabled()) {
    return QMainWindow::eventFilter(watched, event);
  }
  auto* key_event = static_cast<QKeyEvent*>(event);
  const int key = key_event->key();
  if (key != Qt::Key_W && key != Qt::Key_A && key != Qt::Key_S &&
      key != Qt::Key_D && key != Qt::Key_Space) {
    return QMainWindow::eventFilter(watched, event);
  }
  if (key_event->isAutoRepeat()) return true;
  if (key == Qt::Key_Space) {
    if (type == QEvent::KeyPress) robot_controller_->EmergencyStop();
    return true;
  }
  if (key_event->modifiers() &
      (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) {
    return QMainWindow::eventFilter(watched, event);
  }
  QWidget* focus = QApplication::focusWidget();
  if (qobject_cast<QLineEdit*>(focus) != nullptr ||
      qobject_cast<QTextEdit*>(focus) != nullptr ||
      qobject_cast<QPlainTextEdit*>(focus) != nullptr ||
      qobject_cast<QAbstractSpinBox*>(focus) != nullptr ||
      (qobject_cast<QComboBox*>(focus) != nullptr &&
       qobject_cast<QComboBox*>(focus)->isEditable())) {
    return QMainWindow::eventFilter(watched, event);
  }
  const QString name =
      key == Qt::Key_W ? QStringLiteral("w")
      : key == Qt::Key_A ? QStringLiteral("a")
      : key == Qt::Key_S ? QStringLiteral("s")
                         : QStringLiteral("d");
  if (type == QEvent::KeyPress) {
    robot_controller_->KeyDown(name);
  } else {
    robot_controller_->KeyUp(name);
  }
  return true;
}

void MainWindow::closeEvent(QCloseEvent* event) {
  if (assistant_owned_) StopAssistant();
  if (robot_controller_ != nullptr) robot_controller_->EmergencyStop();
  if (robot_agent_ != nullptr) robot_agent_->Shutdown();
  SaveSettings();
  if (!state_json_path_.isEmpty()) writeStateJson(state_json_path_);
  if (quit_daemon_on_exit_ && backend_->isConnected()) {
    // 关窗即停后端：先断开重连意图，避免 quit 之后又自动重连。
    want_connected_ = false;
    if (reconnect_timer_) reconnect_timer_->stop();
    if (retry_countdown_timer_) retry_countdown_timer_->stop();
    if (hydration_timer_) hydration_timer_->stop();
    backend_->sendText(QStringLiteral("quit"));
    // 等 daemon 退出（socket 断开）；最多 1.5s，超时也关窗。
    QElapsedTimer timer;
    timer.start();
    while (backend_->isConnected() && timer.elapsed() < 1500) {
      QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
      QThread::msleep(10);
    }
  }
  backend_->disconnectFromDaemon();
  QMainWindow::closeEvent(event);
}
