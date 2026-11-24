#include <QApplication>
#include <QScreen>
#include <QTabWidget>
#include <QTimer>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string>

#include "main_window.h"
#include "panels/diagnostics_panel.h"
#include "script_runner.h"
#include "theme.h"

namespace {

std::string ParseStr(int argc, char* argv[], const char* name,
                     const std::string& def) {
  const std::string prefix = std::string("--") + name + "=";
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (a.rfind(prefix, 0) == 0) return a.substr(prefix.size());
    if (a == std::string("--") + name && i + 1 < argc) return argv[i + 1];
  }
  return def;
}

bool HasFlag(int argc, char* argv[], const char* name) {
  const std::string flag = std::string("--") + name;
  for (int i = 1; i < argc; ++i) {
    if (flag == argv[i]) return true;
  }
  return false;
}

}  // namespace

int main(int argc, char* argv[]) {
  QApplication app(argc, argv);
  QCoreApplication::setOrganizationName("webrtc");
  QCoreApplication::setApplicationName("qt_console");
  theme::Apply(&app);

  MainWindow window;
  const std::string socket = ParseStr(argc, argv, "socket", "");
  const std::string server = ParseStr(argc, argv, "server", "");
  const std::string name = ParseStr(argc, argv, "name", "");
  if (!socket.empty()) window.setSocketPath(QString::fromStdString(socket));
  if (!server.empty()) window.setServer(QString::fromStdString(server));
  if (!name.empty()) window.setClientName(QString::fromStdString(name));
  const std::string state_json = ParseStr(argc, argv, "state-json", "");
  if (!state_json.empty()) {
    window.setStateJsonPath(QString::fromStdString(state_json));
  }
  const std::string command_log = ParseStr(argc, argv, "command-log", "");
  if (!command_log.empty()) {
    window.setCommandLogPath(QString::fromStdString(command_log));
  }
  const std::string reconnect_ms = ParseStr(argc, argv, "reconnect-delay-ms", "");
  if (!reconnect_ms.empty()) {
    window.setReconnectDelayMs(std::max(50, std::atoi(reconnect_ms.c_str())));
  }

  // 测试钩子：--size 1280x720（最小尺寸冒烟）。
  const std::string size = ParseStr(argc, argv, "size", "");
  if (!size.empty()) {
    const size_t sep = size.find('x');
    if (sep != std::string::npos) {
      const int w = std::atoi(size.substr(0, sep).c_str());
      const int h = std::atoi(size.substr(sep + 1).c_str());
      if (w > 0 && h > 0) window.resize(w, h);
    }
  }

  const bool auto_connect = HasFlag(argc, argv, "auto-connect");
  const bool auto_register = HasFlag(argc, argv, "auto-register");
  // 关闭窗口时先给 daemon 发 quit（板卡图标启动器使用）。CLI 优先于环境变量。
  bool quit_on_exit = HasFlag(argc, argv, "quit-daemon-on-exit");
  if (const char* env = std::getenv("WEBRTC_UI_QUIT_DAEMON")) {
    const std::string value(env);
    if (value == "1" || value == "true" || value == "on") {
      quit_on_exit = true;
    }
  }
  if (quit_on_exit) window.setQuitDaemonOnExit(true);
  const std::string script = ParseStr(argc, argv, "script", "");

  // 小屏（板卡 1024x600）适配：默认按屏幕可用区域判断；
  // --compact / WEBRTC_UI_COMPACT=1 可强制，--no-compact 可关闭。
  bool compact = false;
  if (QScreen* screen = QGuiApplication::primaryScreen()) {
    const QRect avail = screen->availableGeometry();
    compact = avail.width() < 1280 || avail.height() < 800;
  }
  if (HasFlag(argc, argv, "compact")) compact = true;
  if (HasFlag(argc, argv, "no-compact")) compact = false;
  if (const char* env = std::getenv("WEBRTC_UI_COMPACT")) {
    const std::string value(env);
    if (value == "1" || value == "true" || value == "on") compact = true;
    if (value == "0" || value == "false" || value == "off") compact = false;
  }
  window.setCompactMode(compact);
  if (compact) {
    window.showMaximized();
  } else {
    window.show();
  }
  const std::string tab = ParseStr(argc, argv, "tab", "");
  if (!tab.empty()) {
    if (auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("tabWidget"))) {
      tabs->setCurrentIndex(std::atoi(tab.c_str()));
    }
    // 显式指定 Tab 的自动化场景需要配置页可见。
    window.SetTabsPaneVisible(true);
  }
  const std::string diag_page = ParseStr(argc, argv, "diag-page", "");
  if (!diag_page.empty()) {
    if (auto* diagnostics = window.findChild<DiagnosticsPanel*>(
            QStringLiteral("diagnosticsTab"))) {
      diagnostics->selectPage(std::atoi(diag_page.c_str()));
    }
    window.SetTabsPaneVisible(true);
  }
  if (auto_connect) window.StartAutoConnect();
  if (auto_register) window.StartAutoRegister();

  ScriptRunner* runner = nullptr;
  if (!script.empty()) {
    runner = new ScriptRunner(window.backend(), window.appState(), &window,
                              &window);
    QString error;
    if (!runner->load(QString::fromStdString(script), &error)) {
      std::fprintf(stderr, "qt_console: %s\n", qPrintable(error));
      return 2;
    }
    runner->setDumpStateCallback(
        [&window](const QString& path) { return window.writeStateJson(path); });
    runner->setStateProvider([&window] { return window.stateJson(); });
    QObject::connect(runner, &ScriptRunner::finished, &app,
                     [&app](int code) { app.exit(code); });
    QTimer::singleShot(0, runner, &ScriptRunner::start);
  }

  int rc = 0;
  const std::string screenshot = ParseStr(argc, argv, "screenshot", "");
  const int shot_ms =
      std::max(0, std::atoi(ParseStr(argc, argv, "screenshot-after-ms", "500").c_str()));
  if (!screenshot.empty()) {
    QTimer::singleShot(shot_ms, &app, [&] {
      const bool ok = window.grab().save(QString::fromStdString(screenshot));
      if (!ok) {
        std::fprintf(stderr, "qt_console: screenshot failed: %s\n",
                     screenshot.c_str());
        rc = 1;
      }
    });
  }

  const int exit_ms =
      std::atoi(ParseStr(argc, argv, "exit-after-ms", "0").c_str());
  if (exit_ms > 0) {
    QTimer::singleShot(exit_ms, &app, [&] { app.quit(); });
  }

  app.exec();
  return rc;
}
