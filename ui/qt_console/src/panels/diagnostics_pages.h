#ifndef QT_CONSOLE_DIAGNOSTICS_PAGES_H_
#define QT_CONSOLE_DIAGNOSTICS_PAGES_H_

#include <QString>
#include <QWidget>

#include "app_state.h"

class QComboBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QTableWidget;
class StatsController;

// 诊断页基类：接收归约后的状态，需要时向主窗口发命令。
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

// 连接：状态 / ICE / 传输与候选 / RTP 切片 / SDP 与候选。
class ConnDiagPage : public DiagPage {
  Q_OBJECT

 public:
  explicit ConnDiagPage(QWidget* parent = nullptr);
  void applyState(const AppStateData& state) override;

 private:
  QLabel* params_at_ = nullptr;
  QLabel* signed_in_ = nullptr;
  QLabel* my_id_ = nullptr;
  QLabel* name_ = nullptr;
  QLabel* peer_id_ = nullptr;
  QLabel* connected_ = nullptr;
  QLabel* dc_open_ = nullptr;
  QLabel* pc_state_ = nullptr;
  QLabel* dc_state_ = nullptr;
  QLabel* ice_mode_ = nullptr;
  QLabel* ice_stun_ = nullptr;
  QLabel* ice_turn_ = nullptr;
  QLabel* ice_user_ = nullptr;
  QLabel* ice_pass_ = nullptr;
  QLabel* transport_ = nullptr;
  QLabel* pair_ = nullptr;
  QTableWidget* local_candidates_ = nullptr;
  QTableWidget* remote_candidates_ = nullptr;
  QTableWidget* inbound_rtp_ = nullptr;
  QTableWidget* outbound_rtp_ = nullptr;
  QTableWidget* remote_rtp_ = nullptr;
  QPlainTextEdit* local_sdp_ = nullptr;
  QPlainTextEdit* remote_sdp_ = nullptr;
  QLabel* candidate_log_ = nullptr;
};

// 视频：参数 / 设备与能力 / 渲染 / 周期统计 / 快照切片。
class VideoDiagPage : public DiagPage {
  Q_OBJECT

 public:
  VideoDiagPage(StatsController* controller, QWidget* parent = nullptr);
  void applyState(const AppStateData& state) override;

 private:
  void UpdateStatsStatus(const AppStateData& state);

  StatsController* controller_ = nullptr;
  QLabel* params_at_ = nullptr;
  QLabel* enabled_ = nullptr;
  QLabel* in_call_ = nullptr;
  QLabel* device_ = nullptr;
  QLabel* device_name_ = nullptr;
  QLabel* synthetic_ = nullptr;
  QLabel* capture_ = nullptr;
  QLabel* capture_format_ = nullptr;
  QLabel* encode_ = nullptr;
  QLabel* bitrate_ = nullptr;
  QLabel* degradation_ = nullptr;
  QTableWidget* devices_ = nullptr;
  QTableWidget* capabilities_ = nullptr;
  QLabel* render_remote_ = nullptr;
  QLabel* render_local_ = nullptr;
  QPushButton* stats_toggle_ = nullptr;
  QComboBox* interval_ = nullptr;
  QLabel* stats_status_ = nullptr;
  QLabel* stats_text_ = nullptr;
  QLabel* slice_in_ = nullptr;
  QLabel* slice_out_ = nullptr;
  QLabel* slice_remote_ = nullptr;
};

// 音频：状态 / 配置与 APM / 设备 / 周期统计 / 快照切片。
class AudioDiagPage : public DiagPage {
  Q_OBJECT

 public:
  AudioDiagPage(StatsController* controller, QWidget* parent = nullptr);
  void applyState(const AppStateData& state) override;

 private:
  void UpdateStatsStatus(const AppStateData& state);

  StatsController* controller_ = nullptr;
  QLabel* params_at_ = nullptr;
  QLabel* enabled_ = nullptr;
  QLabel* in_call_ = nullptr;
  QLabel* input_ = nullptr;
  QLabel* output_ = nullptr;
  QLabel* adm_ = nullptr;
  QLabel* aec_ = nullptr;
  QLabel* ns_ = nullptr;
  QLabel* agc_ = nullptr;
  QLabel* speaker_ = nullptr;
  QLabel* mic_muted_ = nullptr;
  QLabel* volume_ = nullptr;
  QLabel* sample_rates_ = nullptr;
  QLabel* stereo_ = nullptr;
  QLabel* source_ = nullptr;
  QPlainTextEdit* apm_ = nullptr;
  QTableWidget* in_devices_ = nullptr;
  QTableWidget* out_devices_ = nullptr;
  QPushButton* stats_toggle_ = nullptr;
  QComboBox* interval_ = nullptr;
  QLabel* stats_status_ = nullptr;
  QLabel* stats_text_ = nullptr;
  QLabel* slice_in_ = nullptr;
  QLabel* slice_out_ = nullptr;
  QLabel* slice_remote_ = nullptr;
};

// 原始数据：接口清单 + 状态快照。
class RawJsonPage : public DiagPage {
  Q_OBJECT

 public:
  explicit RawJsonPage(QWidget* parent = nullptr);
  void applyState(const AppStateData& state) override;
  void setSnapshot(const QJsonObject& snapshot);

 private:
  QLabel* commands_count_ = nullptr;
  QPlainTextEdit* commands_ = nullptr;
  QPlainTextEdit* snapshot_ = nullptr;
};

#endif  // QT_CONSOLE_DIAGNOSTICS_PAGES_H_
