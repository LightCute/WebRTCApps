#ifndef QT_CONSOLE_SESSION_BAR_H_
#define QT_CONSOLE_SESSION_BAR_H_

#include <QWidget>

#include "app_state.h"

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;

// 顶部会话栏：socket / 注册 / roster / 呼叫挂断 / 状态胶囊。
class SessionBar : public QWidget {
  Q_OBJECT

 public:
  explicit SessionBar(QWidget* parent = nullptr);

  void applyState(const AppStateData& state);

  QString socketPath() const;
  QString server() const;
  QString clientName() const;
  void setSocketPath(const QString& path);
  void setServer(const QString& server);
  void setClientName(const QString& name);

 signals:
  void connectRequested(const QString& socketPath);
  void disconnectRequested();
  void registerRequested(const QString& server, const QString& name);
  void callRequested(int peerId);
  void hangupRequested();
  void refreshRosterRequested();

 private:
  void OnConnectClicked();
  void OnRegisterClicked();
  void OnCallClicked();
  void UpdateCallEnabled();
  void UpdateRoster(const QVector<PeerInfo>& roster, int myId);
  void SetChip(QLabel* chip, const QString& text, const char* color);

  QLabel* dot_ = nullptr;
  QLineEdit* socket_edit_ = nullptr;
  QPushButton* connect_button_ = nullptr;
  QLineEdit* server_edit_ = nullptr;
  QLineEdit* name_edit_ = nullptr;
  QPushButton* register_button_ = nullptr;
  QComboBox* roster_combo_ = nullptr;
  QPushButton* refresh_button_ = nullptr;
  QPushButton* call_button_ = nullptr;
  QPushButton* hangup_button_ = nullptr;
  QLabel* signaling_chip_ = nullptr;
  QLabel* dc_chip_ = nullptr;
  QLabel* video_chip_ = nullptr;
  QLabel* audio_chip_ = nullptr;
  QLabel* speaker_chip_ = nullptr;

  bool connected_ = false;
  bool signed_in_ = false;
  bool in_call_ = false;
  int my_id_ = 0;
};

#endif  // QT_CONSOLE_SESSION_BAR_H_
