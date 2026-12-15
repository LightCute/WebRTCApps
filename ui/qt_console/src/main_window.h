#ifndef QT_CONSOLE_MAIN_WINDOW_H_
#define QT_CONSOLE_MAIN_WINDOW_H_

#include <QJsonObject>
#include <QMainWindow>
#include <QString>
#include <QStringList>
#include <QVariantMap>

class AppState;
class BackendClient;
class ConnectionPanel;
class EventLogModel;
class QCloseEvent;
class QCheckBox;
class QComboBox;
class QFrame;
class QLabel;
class QLocalSocket;
class QLineEdit;
class QListView;
class QProcess;
class QPushButton;
class QTabWidget;
class QTextEdit;
class QTimer;
class RawConsole;
class RemoteAgent;
class RemoteController;
class RemoteDevicesPanel;
class RobotAgent;
class RobotController;
class SessionBar;
class VideoPanel;
class AudioPanel;
class DiagnosticsPanel;
class VideoStage;
class StatsController;

// 单窗口控制台：会话栏 + 视频占位 + 四 tab + 日志 + 原始命令。
class MainWindow : public QMainWindow {
  Q_OBJECT

 public:
  explicit MainWindow(QWidget* parent = nullptr);
  ~MainWindow() override;

  void setSocketPath(const QString& path);
  void setServer(const QString& server);
  void setClientName(const QString& name);

  BackendClient* backend() const { return backend_; }
  AppState* appState() const { return app_state_; }

  void StartAutoConnect();
  void StartAutoRegister();
  void setReconnectDelayMs(int ms) { reconnect_delay_ms_ = ms; }
  // 关闭窗口时先给 daemon 发 quit 并等它退出（图标启动器使用）。
  void setQuitDaemonOnExit(bool on) { quit_daemon_on_exit_ = on; }
  // 小屏（板卡 1024x600）紧凑布局；默认按屏幕自动判断。
  void setCompactMode(bool on);
  bool compactMode() const { return compact_mode_; }
  // 日志栏 / 配置页 的收起展开（checked = 可见）。
  void SetLogPaneVisible(bool visible);
  void SetTabsPaneVisible(bool visible);
  bool logPaneVisible() const { return log_visible_; }
  bool tabsPaneVisible() const { return tabs_visible_; }
  void setStateJsonPath(const QString& path);
  void setCommandLogPath(const QString& path);
  bool writeStateJson(const QString& path);
  // 与 --state-json 相同的合并快照（含 VideoStage 渲染统计），供测试脚本断言。
  QJsonObject stateJson() const { return BuildStateJson(); }

 private:
  void BuildUi();
  void BuildVideoStage();
  void BuildTabs();
  void BuildBottomPane(class QVBoxLayout* layout);
  void ConnectSignals();
  void ApplyState();

  void OnEvent(const QJsonObject& event);
  void HandleRemoteEvent(const QJsonObject& event);
  void HandleRobotEvent(const QJsonObject& event);
  void Hydrate();
  void BeginHydrationTracking();
  void FinishHydration();
  void ScheduleRetry();
  void UpdateRetryCountdown();
  void ReconnectNow();
  QJsonObject BuildStateJson() const;
  void ScheduleStateWrite();
  void OnRawCommand(const QString& line, bool jsonMode);
  void SendCommand(const QString& cmd, const QVariantMap& params = {});
  void RegisterFromBar();
  void AppendLocalLog(const QString& event, const QString& msg);

  // 字幕
  void HandleCaption(const QString& text, const QString& kind);
  void SendCaption(const QString& text, const QString& kind, bool local_echo);
  void HandleLocalAsr(const QString& text);
  void StartSubtitleServer();
  void StartCaptionAsr();
  // 语音助手（板卡）
  void BuildAssistantTab();
  void StartAssistant();
  void StopAssistant();
  void SendAssistant(const QJsonObject& req);
  void OnAssistantData();
  void RefreshAssistant();
  void PauseAssistant(const QString& reason);
  void ResumeAssistant();
  void SetAssistantCallActive(bool active);
  bool AssistantAvailable() const;

  void RestoreSettings();
  void SaveSettings();
  void closeEvent(QCloseEvent* event) override;
  bool eventFilter(QObject* watched, QEvent* event) override;

  BackendClient* backend_ = nullptr;
  AppState* app_state_ = nullptr;
  class QLocalServer* subtitle_server_ = nullptr;
  class QProcess* asr_process_ = nullptr;
  QString subtitle_socket_;
  int caption_seq_ = 0;
  QWidget* assistant_tab_ = nullptr;
  QCheckBox* assistant_toggle_ = nullptr;
  QLabel* assistant_status_ = nullptr;
  QLabel* assistant_detail_ = nullptr;
  QTextEdit* assistant_log_ = nullptr;
  QPushButton* assistant_clear_ = nullptr;
  QPushButton* assistant_compact_ = nullptr;
  QProcess* assistant_proc_ = nullptr;
  QLocalSocket* assistant_sock_ = nullptr;
  QTimer* assistant_timer_ = nullptr;
  QByteArray assistant_buf_;
  bool assistant_enabled_ = false;
  bool assistant_owned_ = false;
  bool assistant_call_active_ = false;
  QString assistant_control_socket_;
  int assistant_history_count_ = -1;
  int assistant_restarts_ = 0;
  QString assistant_state_ = "OFFLINE";
  SessionBar* session_bar_ = nullptr;
  ConnectionPanel* connection_panel_ = nullptr;
  VideoPanel* video_panel_ = nullptr;
  AudioPanel* audio_panel_ = nullptr;
  DiagnosticsPanel* diagnostics_panel_ = nullptr;
  RemoteDevicesPanel* remote_panel_ = nullptr;
  RemoteController* remote_controller_ = nullptr;
  RemoteAgent* remote_agent_ = nullptr;
  RobotController* robot_controller_ = nullptr;
  RobotAgent* robot_agent_ = nullptr;
  StatsController* stats_controller_ = nullptr;
  EventLogModel* log_model_ = nullptr;
  QListView* log_view_ = nullptr;
  RawConsole* raw_console_ = nullptr;
  QComboBox* log_filter_ = nullptr;
  QPushButton* pause_button_ = nullptr;
  QPushButton* clear_button_ = nullptr;
  VideoStage* video_stage_ = nullptr;
  class QSplitter* main_splitter_ = nullptr;
  class QSplitter* vertical_splitter_ = nullptr;
  QTabWidget* tabs_ = nullptr;
  QWidget* bottom_pane_ = nullptr;
  bool auto_register_requested_ = false;
  bool auto_register_pending_ = false;
  bool want_connected_ = false;
  bool quit_daemon_on_exit_ = false;
  bool remote_page_enabled_ = true;
  bool remote_agent_enabled_ = false;
  bool robot_agent_enabled_ = false;
  bool compact_mode_ = false;
  bool log_visible_ = true;
  bool tabs_visible_ = true;
  QList<int> saved_v_sizes_;
  QList<int> saved_h_sizes_;
  bool roster_requested_ = false;
  QTimer* reconnect_timer_ = nullptr;
  QTimer* retry_countdown_timer_ = nullptr;
  QTimer* hydration_timer_ = nullptr;
  QStringList pending_hydration_;
  int retry_attempt_ = 0;
  qint64 retry_at_ms_ = 0;
  int reconnect_delay_ms_ = 2000;
  QString caps_requested_for_;
  QString state_json_path_;
  QTimer* state_write_timer_ = nullptr;
  // command.result 统一日志去重（同秒同命令同结果只记一条）。
  QString last_result_key_;
  qint64 last_result_ms_ = 0;
};

#endif  // QT_CONSOLE_MAIN_WINDOW_H_
