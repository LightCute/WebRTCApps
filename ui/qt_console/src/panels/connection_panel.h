#ifndef QT_CONSOLE_CONNECTION_PANEL_H_
#define QT_CONSOLE_CONNECTION_PANEL_H_

#include <QWidget>

#include "app_state.h"

class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;

// 连接 tab：后端链路状态条、信令注册/注销、在线名单与呼叫、ICE、消息。
class ConnectionPanel : public QWidget {
  Q_OBJECT

 public:
  explicit ConnectionPanel(QWidget* parent = nullptr);

  void applyState(const AppStateData& state);

  QString server() const;
  QString clientName() const;
  void setServer(const QString& server);
  void setClientName(const QString& name);

 signals:
  void commandRequested(const QString& cmd, const QVariantMap& params);
  void registerRequested();
  void reconnectNowRequested();

 private:
  void Emit(const QString& cmd, const QVariantMap& params = {});
  void UpdateBanner();

  QLabel* banner_ = nullptr;
  QPushButton* reconnect_now_ = nullptr;
  QLabel* status_ = nullptr;
  QLabel* signal_status_ = nullptr;
  QLineEdit* server_edit_ = nullptr;
  QLineEdit* name_edit_ = nullptr;
  QPushButton* register_ = nullptr;
  QPushButton* logout_ = nullptr;
  QListWidget* roster_ = nullptr;
  QPushButton* refresh_ = nullptr;
  QPushButton* call_ = nullptr;
  QPushButton* hangup_ = nullptr;
  QComboBox* ice_mode_ = nullptr;
  QPushButton* ice_apply_ = nullptr;
  QPushButton* reconnect_ = nullptr;
  QLineEdit* dc_text_ = nullptr;
  QPushButton* dc_send_ = nullptr;
  QLineEdit* signal_peer_ = nullptr;
  QLineEdit* signal_text_ = nullptr;
  QPushButton* signal_send_ = nullptr;

  QString link_ = QStringLiteral("disconnected");
  int attempt_ = 0;
  int retry_in_ms_ = 0;
  bool signed_in_ = false;
  bool in_call_ = false;
  bool syncing_ = false;
};

#endif  // QT_CONSOLE_CONNECTION_PANEL_H_
