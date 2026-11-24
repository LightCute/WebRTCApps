#ifndef QT_CONSOLE_SESSION_BAR_H_
#define QT_CONSOLE_SESSION_BAR_H_

#include <QWidget>

#include "app_state.h"

class QLabel;
class QLineEdit;
class QPushButton;

// 顶部会话栏：只保留后端 IPC 的连接入口与状态胶囊。
// 信令注册、在线名单、呼叫等业务控件在连接页。
class SessionBar : public QWidget {
  Q_OBJECT

 public:
  explicit SessionBar(QWidget* parent = nullptr);

  void applyState(const AppStateData& state);

  QString socketPath() const;
  void setSocketPath(const QString& path);
  // 日志栏 / 配置页 的收起展开状态（checked = 可见）。
  void setLogPaneVisible(bool visible);
  void setTabsPaneVisible(bool visible);

 signals:
  void connectRequested(const QString& socketPath);
  void disconnectRequested();
  void logPaneToggled(bool visible);
  void tabsPaneToggled(bool visible);

 private:
  void OnConnectClicked();
  void SetChip(QLabel* chip, const QString& text, const char* color);

  QLabel* dot_ = nullptr;
  QLineEdit* socket_edit_ = nullptr;
  QPushButton* connect_button_ = nullptr;
  QPushButton* log_toggle_ = nullptr;
  QPushButton* tabs_toggle_ = nullptr;
  QLabel* signaling_chip_ = nullptr;
  QLabel* dc_chip_ = nullptr;
  QLabel* video_chip_ = nullptr;
  QLabel* audio_chip_ = nullptr;
  QLabel* speaker_chip_ = nullptr;

  bool connected_ = false;
};

#endif  // QT_CONSOLE_SESSION_BAR_H_
