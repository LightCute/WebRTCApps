#include "diagnostics_panel.h"

#include <QCheckBox>
#include <QClipboard>
#include <QDateTime>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QSignalBlocker>
#include <QMouseEvent>
#include <QPushButton>
#include <QScrollArea>
#include <QStackedWidget>
#include <QVBoxLayout>

#include "panels/diagnostics_pages.h"
#include "stats_controller.h"

namespace {

QColor StatusGreen() { return QColor(0x3F, 0xB9, 0x50); }
QColor StatusAmber() { return QColor(0xD2, 0x99, 0x22); }
QColor StatusRed() { return QColor(0xF8, 0x51, 0x49); }
QColor StatusMuted() { return QColor(0x8B, 0x98, 0xA5); }

}  // namespace

DiagRailCard::DiagRailCard(int index, const QString& title,
                           const QString& object_name, QWidget* parent)
    : QFrame(parent), index_(index) {
  setObjectName(object_name);
  setWindowTitle(title);
  setCursor(Qt::PointingHandCursor);
  setFixedHeight(76);

  auto* layout = new QHBoxLayout(this);
  layout->setContentsMargins(10, 8, 10, 8);
  layout->setSpacing(8);

  dot_ = new QLabel(QStringLiteral("●"), this);
  dot_->setStyleSheet("QLabel { color:#8B98A5; font-size:10px; }");

  auto* text = new QVBoxLayout();
  text->setSpacing(2);
  title_ = new QLabel(title, this);
  title_->setStyleSheet("QLabel { color:#E6EDF3; font-size:13px; }");
  line1_ = new QLabel(this);
  line1_->setStyleSheet("QLabel { color:#8B98A5; font-size:11px; }");
  line2_ = new QLabel(this);
  line2_->setStyleSheet("QLabel { color:#8B98A5; font-size:11px; }");
  text->addWidget(title_);
  text->addWidget(line1_);
  text->addWidget(line2_);

  auto* chevron = new QLabel(QStringLiteral("›"), this);
  chevron->setStyleSheet("QLabel { color:#5B6673; font-size:16px; }");

  layout->addWidget(dot_);
  layout->addLayout(text, 1);
  layout->addWidget(chevron);

  ApplyStyle();
}

void DiagRailCard::ApplyStyle() {
  // 必须用 #objectName 限定，否则 QLabel 继承 QFrame 也会被套上背景/边框。
  const QString selector = QStringLiteral("QFrame#%1").arg(objectName());
  if (selected_) {
    setStyleSheet(selector +
                  QStringLiteral(" { background:#1D252F;"
                                 " border:1px solid #2B3542;"
                                 " border-left:3px solid #4CC2FF;"
                                 " border-radius:4px; }"));
  } else {
    setStyleSheet(selector +
                  QStringLiteral(" { background:#12171D;"
                                 " border:1px solid #232C37;"
                                 " border-radius:4px; }"));
  }
}

void DiagRailCard::setSummary(const QString& line1, const QString& line2) {
  line1_->setText(line1);
  line2_->setText(line2);
}

void DiagRailCard::setStatusColor(const QColor& color) {
  dot_->setStyleSheet(
      QStringLiteral("QLabel { color:%1; font-size:10px; }")
          .arg(color.name()));
}

void DiagRailCard::setSelected(bool selected) {
  selected_ = selected;
  ApplyStyle();
}

void DiagRailCard::mousePressEvent(QMouseEvent* event) {
  if (event->button() == Qt::LeftButton) emit clicked(index_);
  QFrame::mousePressEvent(event);
}

DiagnosticsPanel::DiagnosticsPanel(StatsController* controller, QWidget* parent)
    : QWidget(parent), controller_(controller) {
  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(8, 8, 8, 8);
  root->setSpacing(8);

  auto* top = new QHBoxLayout();
  last_error_ = new QLabel(this);
  last_error_->setObjectName(QStringLiteral("diagLastError"));
  last_error_->setStyleSheet("QLabel { color:#8B98A5; }");
  snapshot_at_ = new QLabel(QStringLiteral("快照：未采集"), this);
  snapshot_at_->setObjectName(QStringLiteral("diagSnapshotAt"));
  snapshot_at_->setStyleSheet("QLabel { color:#8B98A5; }");
  auto* refresh_all = new QPushButton(QStringLiteral("刷新全部"), this);
  refresh_all->setObjectName(QStringLiteral("diagRefreshAll"));
  auto* collect = new QPushButton(QStringLiteral("抓取性能快照"), this);
  collect->setObjectName(QStringLiteral("diagCollectStats"));
  auto* copy_all = new QPushButton(QStringLiteral("复制快照"), this);
  copy_all->setObjectName(QStringLiteral("diagCopyAll"));
  top->addWidget(last_error_, 1);
  top->addWidget(snapshot_at_);
  top->addWidget(refresh_all);
  top->addWidget(collect);
  top->addWidget(copy_all);
  root->addLayout(top);

  // 允许远端控制（仅板卡 agent 存在时显示）。
  remote_allow_row_ = new QWidget(this);
  remote_allow_row_->setObjectName(QStringLiteral("remoteAllowRow"));
  auto* allow_layout = new QHBoxLayout(remote_allow_row_);
  allow_layout->setContentsMargins(0, 0, 0, 0);
  allow_layout->setSpacing(8);
  remote_allow_ = new QCheckBox(QStringLiteral("允许远端控制"), remote_allow_row_);
  remote_allow_->setObjectName(QStringLiteral("remoteAllowCheck"));
  remote_allow_->setChecked(true);
  auto* allow_hint = new QLabel(
      QStringLiteral("关闭后对端无法操作本机摄像头/麦克风"), remote_allow_row_);
  allow_hint->setStyleSheet("QLabel { color:#8B98A5; }");
  allow_layout->addWidget(remote_allow_);
  allow_layout->addWidget(allow_hint, 1);
  remote_allow_row_->setVisible(false);
  root->addWidget(remote_allow_row_);
  connect(remote_allow_, &QCheckBox::toggled, this, [this](bool checked) {
    if (syncing_allow_) return;
    emit remoteAllowedChanged(checked);
  });

  auto* body = new QHBoxLayout();
  body->setSpacing(10);

  auto* rail = new QWidget(this);
  rail->setFixedWidth(240);
  auto* rail_layout = new QVBoxLayout(rail);
  rail_layout->setContentsMargins(0, 0, 0, 0);
  rail_layout->setSpacing(6);

  const char* titles[] = {"连接", "视频", "音频", "原始数据"};
  const char* object_names[] = {"railConnection", "railVideo", "railAudio",
                                "railRaw"};
  for (int i = 0; i < 4; ++i) {
    auto* card = new DiagRailCard(i, QString::fromUtf8(titles[i]),
                                  QString::fromLatin1(object_names[i]), rail);
    cards_.append(card);
    rail_layout->addWidget(card);
    connect(card, &DiagRailCard::clicked, this, &DiagnosticsPanel::SetPage);
  }
  rail_layout->addStretch(1);
  body->addWidget(rail);

  auto* detail = new QWidget(this);
  auto* detail_layout = new QVBoxLayout(detail);
  detail_layout->setContentsMargins(0, 0, 0, 0);
  detail_layout->setSpacing(6);
  auto* title = new QLabel(detail);
  title->setObjectName(QStringLiteral("diagPageTitle"));
  title->setStyleSheet("QLabel { color:#E6EDF3; font-size:16px; }");
  detail_layout->addWidget(title);

  stack_ = new QStackedWidget(detail);
  stack_->setObjectName(QStringLiteral("diagStack"));
  pages_.append(new ConnDiagPage(stack_));
  pages_.append(new VideoDiagPage(controller_, stack_));
  pages_.append(new AudioDiagPage(controller_, stack_));
  pages_.append(new RawJsonPage(stack_));
  for (auto* page : pages_) {
    auto* scroll = new QScrollArea(stack_);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidget(page);
    stack_->addWidget(scroll);
    connect(page, &DiagPage::commandRequested, this,
            &DiagnosticsPanel::commandRequested);
  }
  detail_layout->addWidget(stack_, 1);
  body->addWidget(detail, 1);

  root->addLayout(body, 1);

  connect(refresh_all, &QPushButton::clicked, this,
          &DiagnosticsPanel::RefreshAll);
  connect(collect, &QPushButton::clicked, this, [this] {
    emit commandRequested(QStringLiteral("get_stats"), {});
  });
  connect(copy_all, &QPushButton::clicked, this, [this] {
    QGuiApplication::clipboard()->setText(QString::fromUtf8(
        QJsonDocument(snapshot_).toJson(QJsonDocument::Indented)));
  });

  if (controller_ != nullptr) {
    connect(controller_, &StatsController::changed, this, [this] {
      UpdateRail(last_state_);
      for (auto* page : pages_) page->applyState(last_state_);
    });
  }
  SetPage(0);
  UpdateRail(AppStateData{});
}

void DiagnosticsPanel::RefreshAll() {
  for (const char* cmd :
       {"peer_connection_status", "get_ice_config", "get_stats",
        "get_video_status", "get_video_devices", "get_audio_status",
        "get_audio_config", "get_audio_devices",
        "get_audio_output_devices"}) {
    emit commandRequested(QString::fromLatin1(cmd), {});
  }
  if (!last_state_.videoDeviceId.isEmpty()) {
    emit commandRequested(
        QStringLiteral("get_video_device_capabilities"),
        {{"id", last_state_.videoDeviceId}});
  }
  emit commandRequested(QStringLiteral("get_video_render"),
                        {{"channel", QStringLiteral("remote")}});
  emit commandRequested(QStringLiteral("get_video_render"),
                        {{"channel", QStringLiteral("local")}});
}

int DiagnosticsPanel::currentPage() const {
  return stack_ != nullptr ? stack_->currentIndex() : 0;
}

void DiagnosticsPanel::SetPage(int index) {
  if (index < 0 || index >= pages_.size()) return;
  stack_->setCurrentIndex(index);
  auto* title = findChild<QLabel*>(QStringLiteral("diagPageTitle"));
  if (title != nullptr) {
    title->setText(cards_.at(index)->windowTitle().isEmpty()
                       ? QString()
                       : cards_.at(index)->windowTitle());
  }
  for (int i = 0; i < cards_.size(); ++i) {
    cards_.at(i)->setSelected(i == index);
  }
}

void DiagnosticsPanel::setSnapshot(const QJsonObject& snapshot) {
  snapshot_ = snapshot;
  if (pages_.size() > 3) {
    if (auto* raw = qobject_cast<RawJsonPage*>(pages_.at(3))) {
      raw->setSnapshot(snapshot);
    }
  }
}

void DiagnosticsPanel::UpdateRail(const AppStateData& state) {
  cards_[0]->setSummary(
      state.signedIn
          ? QStringLiteral("已登录 #%1 %2").arg(state.myId).arg(state.name)
          : (state.socketConnected ? QStringLiteral("已连接 · 未登录")
                                   : QStringLiteral("未连接")),
      QStringLiteral("DC %1 · ICE %2")
          .arg(state.dcOpen ? QStringLiteral("open") : QStringLiteral("–"))
          .arg(state.iceMode.isEmpty() ? QStringLiteral("–") : state.iceMode));
  cards_[0]->setStatusColor(!state.socketConnected
                                ? StatusRed()
                                : state.signedIn ? StatusGreen() : StatusAmber());

  cards_[1]->setSummary(
      state.videoEnabled ? QStringLiteral("on") : QStringLiteral("off"),
      state.videoDeviceId.isEmpty() ? QStringLiteral("设备 –")
                                    : state.videoDeviceId);
  cards_[1]->setStatusColor(state.videoEnabled ? StatusGreen() : StatusMuted());

  cards_[2]->setSummary(
      state.audioEnabled ? QStringLiteral("on") : QStringLiteral("off"),
      state.audioInName.isEmpty() ? QStringLiteral("输入 –")
                                  : state.audioInName);
  cards_[2]->setStatusColor(state.audioEnabled ? StatusGreen() : StatusMuted());

  cards_[3]->setSummary(
      QStringLiteral("命令 %1 条").arg(state.availableCommands.size()),
      QStringLiteral("快照 %1")
          .arg(state.statsSnapshotAtMs > 0 ? QStringLiteral("已采集")
                                           : QStringLiteral("未采集")));
  cards_[3]->setStatusColor(StatusMuted());
}

void DiagnosticsPanel::applyState(const AppStateData& state) {
  last_state_ = state;
  if (remote_allow_row_ != nullptr) {
    remote_allow_row_->setVisible(state.remote.agentEnabled);
    syncing_allow_ = true;
    remote_allow_->setChecked(state.remote.agentAllowed);
    syncing_allow_ = false;
  }
  last_error_->setText(state.lastError.isEmpty()
                           ? QStringLiteral("最近错误：无")
                           : QStringLiteral("最近错误：%1").arg(state.lastError));
  last_error_->setStyleSheet(state.lastError.isEmpty()
                                 ? "QLabel { color:#8B98A5; }"
                                 : "QLabel { color:#F85149; }");
  snapshot_at_->setText(
      state.statsSnapshotAtMs > 0
          ? QStringLiteral("快照：%1")
                .arg(QDateTime::fromMSecsSinceEpoch(state.statsSnapshotAtMs)
                         .toString("HH:mm:ss"))
          : QStringLiteral("快照：未采集"));
  UpdateRail(state);
  for (auto* page : pages_) page->applyState(state);
  if (pages_.size() > 3) {
    if (auto* raw = qobject_cast<RawJsonPage*>(pages_.at(3))) {
      raw->setSnapshot(snapshot_);
    }
  }
}
