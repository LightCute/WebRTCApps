#ifndef QT_CONSOLE_DIAGNOSTICS_PAGES_H_
#define QT_CONSOLE_DIAGNOSTICS_PAGES_H_

#include <QWidget>

#include "app_state.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;
class QTableWidget;
class QTextEdit;
class Sparkline;
class StatsController;

class DiagPage : public QWidget {
  Q_OBJECT

 public:
  explicit DiagPage(QWidget* parent = nullptr);
  virtual void applyState(const AppStateData& state) = 0;

 signals:
  void commandRequested(const QString& cmd, const QVariantMap& params);

 protected:
  void Emit(const QString& cmd, const QVariantMap& params = {});
};

class ConnectionPage : public DiagPage {
  Q_OBJECT
 public:
  explicit ConnectionPage(QWidget* parent = nullptr);
  void applyState(const AppStateData& state) override;

 private:
  QLabel* signed_in_ = nullptr;
  QLabel* my_id_ = nullptr;
  QLabel* name_ = nullptr;
  QLabel* peer_id_ = nullptr;
  QLabel* call_state_ = nullptr;
  QLabel* dc_state_ = nullptr;
  QLabel* ice_mode_ = nullptr;
  QLabel* ice_stun_ = nullptr;
  QLabel* ice_turn_ = nullptr;
  QLabel* ice_user_ = nullptr;
};

class ConnStatsPage : public DiagPage {
  Q_OBJECT
 public:
  explicit ConnStatsPage(QWidget* parent = nullptr);
  void applyState(const AppStateData& state) override;

 private:
  QLabel* info_ = nullptr;
};

class VideoDiagPage : public DiagPage {
  Q_OBJECT
 public:
  explicit VideoDiagPage(StatsController* controller,
                         QWidget* parent = nullptr);
  void applyState(const AppStateData& state) override;

 private:
  void UpdateStatsStatus();

  StatsController* controller_ = nullptr;
  QLabel* device_ = nullptr;
  QLabel* capture_ = nullptr;
  QLabel* encode_ = nullptr;
  QLabel* status_ = nullptr;
  QLabel* snapshot_in_ = nullptr;
  QLabel* snapshot_out_ = nullptr;
  QLabel* snapshot_remote_ = nullptr;
  QLabel* snapshot_at_ = nullptr;
  QLabel* render_info_ = nullptr;
  QLabel* keyframe_info_ = nullptr;
  QPushButton* collect_ = nullptr;
  QPushButton* render_refresh_ = nullptr;
  QPushButton* keyframe_ = nullptr;
  QLabel* fps_ = nullptr;
  QLabel* bitrate_ = nullptr;
  QLabel* loss_ = nullptr;
  QLabel* rtt_ = nullptr;
  QLabel* jitter_ = nullptr;
  QLabel* limitation_ = nullptr;
  QLabel* frames_ = nullptr;
  QLabel* keyframes_ = nullptr;
  QLabel* pli_ = nullptr;
  QLabel* nack_ = nullptr;
  QLabel* avail_ = nullptr;
  Sparkline* fps_spark_ = nullptr;
  Sparkline* bitrate_spark_ = nullptr;
  Sparkline* loss_spark_ = nullptr;
  QCheckBox* stats_toggle_ = nullptr;
  QComboBox* interval_ = nullptr;
  int last_seq_ = 0;
  bool in_call_ = false;
  bool video_enabled_ = false;
};

class AudioDiagPage : public DiagPage {
  Q_OBJECT
 public:
  explicit AudioDiagPage(StatsController* controller,
                         QWidget* parent = nullptr);
  void applyState(const AppStateData& state) override;

 private:
  void UpdateStatsStatus();

  StatsController* controller_ = nullptr;
  QLabel* status_ = nullptr;
  QLabel* snapshot_in_ = nullptr;
  QLabel* snapshot_out_ = nullptr;
  QLabel* snapshot_remote_ = nullptr;
  QLabel* snapshot_at_ = nullptr;
  QPushButton* collect_ = nullptr;
  QLabel* input_ = nullptr;
  QLabel* output_ = nullptr;
  QLabel* speaker_ = nullptr;
  QLabel* volume_ = nullptr;
  QLabel* apm_ = nullptr;
  QLabel* level_ = nullptr;
  QLabel* recv_lost_ = nullptr;
  QLabel* jitter_ = nullptr;
  QLabel* send_bitrate_ = nullptr;
  QLabel* remote_rtt_ = nullptr;
  QLabel* remote_loss_ = nullptr;
  QLabel* echo_ = nullptr;
  QLabel* erl_ = nullptr;
  QLabel* apm_delay_ = nullptr;
  QLabel* playout_ = nullptr;
  QLabel* underruns_ = nullptr;
  QLabel* playout_delay_ = nullptr;
  QLabel* playout_device_ = nullptr;
  Sparkline* level_spark_ = nullptr;
  Sparkline* jitter_spark_ = nullptr;
  QCheckBox* stats_toggle_ = nullptr;
  QComboBox* interval_ = nullptr;
  int last_seq_ = 0;
  bool in_call_ = false;
};

class DevicesPage : public DiagPage {
  Q_OBJECT
 public:
  explicit DevicesPage(QWidget* parent = nullptr);
  void applyState(const AppStateData& state) override;

 private:
  QTableWidget* video_table_ = nullptr;
  QTableWidget* capabilities_table_ = nullptr;
  QTableWidget* audio_in_table_ = nullptr;
  QTableWidget* audio_out_table_ = nullptr;
  QString video_signature_;
  QString capabilities_signature_;
  QString audio_signature_;
};

class RawJsonPage : public DiagPage {
  Q_OBJECT
 public:
  explicit RawJsonPage(QWidget* parent = nullptr);
  void applyState(const AppStateData& state) override;
  void setSnapshot(const QJsonObject& snapshot);

 private:
  QTextEdit* conn_stats_ = nullptr;
  QTextEdit* audio_config_ = nullptr;
  QTextEdit* capabilities_ = nullptr;
  QTextEdit* snapshot_ = nullptr;
  QString conn_text_;
  QString audio_text_;
  QString caps_text_;
  QString snapshot_text_;
};

#endif  // QT_CONSOLE_DIAGNOSTICS_PAGES_H_
