#ifndef QT_CONSOLE_SCRIPT_RUNNER_H_
#define QT_CONSOLE_SCRIPT_RUNNER_H_

#include <QElapsedTimer>
#include <QJsonObject>
#include <QObject>
#include <QStringList>

#include <functional>

class AppState;
class BackendClient;
class QWidget;

// 测试/自动驱动脚本：
//   wait <ms> / cmd <line> / cmdtext <line>
//   expect <state.path> ==|!= <value> / screenshot <path> / exit [code]
class ScriptRunner : public QObject {
  Q_OBJECT

 public:
  ScriptRunner(BackendClient* backend, AppState* state, QWidget* root,
               QObject* parent = nullptr);

  bool load(const QString& path, QString* error);
  void start();
  void setExpectTimeoutMs(int ms) { expect_timeout_ms_ = ms; }
  void setDumpStateCallback(std::function<bool(const QString&)> callback) {
    dump_state_ = std::move(callback);
  }
  // expect 使用与 --state-json 相同的合并快照（含渲染统计等 MainWindow 字段）。
  void setStateProvider(std::function<QJsonObject()> provider) {
    state_provider_ = std::move(provider);
  }

 signals:
  void finished(int code);

 private:
  void RunNext();
  void PollExpect();
  void Finish(int code);
  bool MatchesExpect(const QString& path, const QString& op,
                     const QString& value) const;
  bool SendLine(const QString& line);

  BackendClient* backend_ = nullptr;
  AppState* state_ = nullptr;
  QWidget* root_ = nullptr;

  QStringList lines_;
  int index_ = 0;
  bool running_ = false;
  int expect_timeout_ms_ = 5000;

  QString expect_path_;
  QString expect_op_;
  QString expect_value_;
  QElapsedTimer expect_timer_;
  std::function<bool(const QString&)> dump_state_;
  std::function<QJsonObject()> state_provider_;
  bool expect_soft_ = false;
  int soft_failures_ = 0;
};

#endif  // QT_CONSOLE_SCRIPT_RUNNER_H_
