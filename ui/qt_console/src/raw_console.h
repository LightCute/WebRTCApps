#ifndef QT_CONSOLE_RAW_CONSOLE_H_
#define QT_CONSOLE_RAW_CONSOLE_H_

#include <QStringList>
#include <QWidget>

class QLineEdit;
class QPushButton;

// 原始命令输入：JSON/文本切换、历史、基于命令表的补全。
class RawConsole : public QWidget {
  Q_OBJECT

 public:
  explicit RawConsole(QWidget* parent = nullptr);

  void setJsonEnabled(bool enabled);
  bool jsonMode() const { return json_mode_; }
  void setHistoryLimit(int limit);

 signals:
  void commandEntered(const QString& line, bool jsonMode);

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override;

 private:
  void Submit();
  void ToggleMode();
  void RecallHistory(int delta);

  QLineEdit* edit_ = nullptr;
  QPushButton* mode_button_ = nullptr;
  QPushButton* send_button_ = nullptr;
  bool json_mode_ = true;
  bool json_enabled_ = true;
  int history_limit_ = 100;
  QStringList history_;
  int history_pos_ = -1;
};

#endif  // QT_CONSOLE_RAW_CONSOLE_H_
