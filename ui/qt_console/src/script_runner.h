#ifndef QT_CONSOLE_SCRIPT_RUNNER_H_
#define QT_CONSOLE_SCRIPT_RUNNER_H_

#include <QElapsedTimer>
#include <QObject>
#include <QStringList>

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
};

#endif  // QT_CONSOLE_SCRIPT_RUNNER_H_
