#ifndef QT_CONSOLE_DIAGNOSTICS_PANEL_H_
#define QT_CONSOLE_DIAGNOSTICS_PANEL_H_

#include <QFrame>
#include <QJsonObject>
#include <QVector>
#include <QWidget>

#include "app_state.h"

class DiagPage;
class QCheckBox;
class QLabel;
class QStackedWidget;
class StatsController;

// 左侧导航卡：状态点 + 标题 + 两行摘要。
class DiagRailCard : public QFrame {
  Q_OBJECT

 public:
  DiagRailCard(int index, const QString& title, const QString& object_name,
               QWidget* parent = nullptr);

  void setSummary(const QString& line1, const QString& line2);
  void setStatusColor(const QColor& color);
  void setSelected(bool selected);

 signals:
  void clicked(int index);

 protected:
  void mousePressEvent(QMouseEvent* event) override;

 private:
  void ApplyStyle();

  int index_ = 0;
  bool selected_ = false;
  QLabel* dot_ = nullptr;
  QLabel* title_ = nullptr;
  QLabel* line1_ = nullptr;
  QLabel* line2_ = nullptr;
};

// 诊断：顶部动作栏 + 左侧四张导航卡（连接/视频/音频/原始数据）+ 右侧详情。
class DiagnosticsPanel : public QWidget {
  Q_OBJECT

 public:
  explicit DiagnosticsPanel(StatsController* controller,
                            QWidget* parent = nullptr);

  void applyState(const AppStateData& state);
  void setSnapshot(const QJsonObject& snapshot);
  void selectPage(int index) { SetPage(index); }
  int currentPage() const;
  // 切到诊断页/点“刷新全部”时发全部单次查询。
  void RefreshAll();

 signals:
  void commandRequested(const QString& cmd, const QVariantMap& params);
  void remoteAllowedChanged(bool allowed);

 private:
  void SetPage(int index);
  void UpdateRail(const AppStateData& state);

  QLabel* last_error_ = nullptr;
  QLabel* snapshot_at_ = nullptr;
  QWidget* remote_allow_row_ = nullptr;
  QCheckBox* remote_allow_ = nullptr;
  bool syncing_allow_ = false;
  QVector<DiagRailCard*> cards_;
  QVector<DiagPage*> pages_;
  QStackedWidget* stack_ = nullptr;
  QJsonObject snapshot_;
  AppStateData last_state_;
  StatsController* controller_ = nullptr;
};

#endif  // QT_CONSOLE_DIAGNOSTICS_PANEL_H_
