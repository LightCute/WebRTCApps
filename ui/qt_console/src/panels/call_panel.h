#ifndef QT_CONSOLE_CALL_PANEL_H_
#define QT_CONSOLE_CALL_PANEL_H_

#include <QWidget>

#include "app_state.h"

class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;

// 通话 tab：状态卡、roster、呼叫/挂断、ICE、消息。
class CallPanel : public QWidget {
  Q_OBJECT

 public:
  explicit CallPanel(QWidget* parent = nullptr);

  void applyState(const AppStateData& state);

 signals:
  void commandRequested(const QString& cmd, const QVariantMap& params);

 private:
  void Emit(const QString& cmd, const QVariantMap& params = {});

  QLabel* status_ = nullptr;
  QListWidget* roster_ = nullptr;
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
  QPushButton* stats_ = nullptr;

  bool signed_in_ = false;
  bool in_call_ = false;
};

#endif  // QT_CONSOLE_CALL_PANEL_H_
