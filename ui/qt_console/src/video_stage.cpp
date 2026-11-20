#include "video_stage.h"

#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

#include "shm_video_source.h"
#include "video_widget.h"

namespace {

QLabel* MakePlaceholder(const QString& text, const char* object_name) {
  auto* label = new QLabel(text);
  label->setObjectName(QString::fromLatin1(object_name));
  label->setAlignment(Qt::AlignCenter);
  label->setWordWrap(true);
  label->setStyleSheet("QLabel { color:#8B98A5; }");
  return label;
}

}  // namespace

VideoStage::VideoStage(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("videoStage"));
  setMinimumSize(480, 270);
  setStyleSheet(
      "QWidget#videoStage { background:#0B0E12; border:1px solid #2B3542; }");
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(8, 8, 8, 8);
  layout->setSpacing(6);

  auto* title = new QLabel(QStringLiteral("REMOTE VIDEO"), this);
  title->setStyleSheet("QLabel { color:#8B98A5; }");
  layout->addWidget(title);

  auto* remote_holder = new QWidget(this);
  auto* remote_layout = new QVBoxLayout(remote_holder);
  remote_layout->setContentsMargins(0, 0, 0, 0);
  remote_layout->setSpacing(0);
  remote_view_ = new VideoWidget(remote_holder);
  remote_view_->setObjectName(QStringLiteral("remoteVideo"));
  remote_view_->setMinimumSize(0, 0);
  remote_placeholder_ = MakePlaceholder(
      QStringLiteral("未接入 —— 等待后端渲染段"), "remoteStageText");
  remote_layout->addWidget(remote_view_, 1);
  remote_layout->addWidget(remote_placeholder_, 1);
  layout->addWidget(remote_holder, 1);

  auto* remote_row = new QHBoxLayout();
  remote_name_ = new QLabel(QStringLiteral("remote  未接入"), this);
  remote_name_->setObjectName(QStringLiteral("remoteShmName"));
  remote_name_->setStyleSheet("QLabel { color:#8B98A5; font-size:12px; }");
  remote_name_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  remote_copy_ = new QPushButton(QStringLiteral("复制段名"), this);
  remote_copy_->setObjectName(QStringLiteral("remoteCopy"));
  remote_copy_->setVisible(false);
  remote_row->addWidget(remote_name_, 1);
  remote_row->addWidget(remote_copy_);
  layout->addLayout(remote_row);

  auto* pip_row = new QHBoxLayout();
  pip_row->addStretch(1);
  auto* pip = new QWidget(this);
  auto* pip_layout = new QVBoxLayout(pip);
  pip_layout->setContentsMargins(4, 4, 4, 4);
  pip_layout->setSpacing(2);
  local_view_ = new VideoWidget(pip);
  local_view_->setObjectName(QStringLiteral("localVideo"));
  local_view_->setMinimumSize(0, 0);
  local_placeholder_ =
      MakePlaceholder(QStringLiteral("本地画面关闭"), "localPipText");
  pip_layout->addWidget(local_view_, 1);
  pip_layout->addWidget(local_placeholder_, 1);
  local_name_ = new QLabel(QStringLiteral("local  未接入"), pip);
  local_name_->setObjectName(QStringLiteral("localShmName"));
  local_name_->setStyleSheet("QLabel { color:#8B98A5; font-size:11px; }");
  local_name_->setWordWrap(true);
  local_copy_ = new QPushButton(QStringLiteral("复制"), pip);
  local_copy_->setObjectName(QStringLiteral("localCopy"));
  local_copy_->setVisible(false);
  pip_layout->addWidget(local_name_);
  pip_layout->addWidget(local_copy_);
  pip->setMinimumSize(240, 150);
  pip->setMaximumSize(360, 220);
  pip->setStyleSheet(
      "QWidget { background:#0F1216; border:1px solid #2B3542; }");
  pip_row->addWidget(pip);
  layout->addLayout(pip_row);

  remote_source_ = new ShmVideoSource(this);
  local_source_ = new ShmVideoSource(this);
  tick_timer_ = new QTimer(this);
  tick_timer_->setInterval(16);  // ~60fps；latest-frame 模型自动丢帧。
  connect(tick_timer_, &QTimer::timeout, this, &VideoStage::Tick);
  tick_timer_->start();

  connect(remote_copy_, &QPushButton::clicked, this, [this] {
    emit copyRequested(remote_shm_);
  });
  connect(local_copy_, &QPushButton::clicked, this, [this] {
    emit copyRequested(local_shm_);
  });

  UpdateVisibility();
}

void VideoStage::setRemoteChannel(const QString& shmName, bool ready) {
  remote_shm_ = shmName;
  remote_ready_ = ready;
  remote_name_->setText(shmName.isEmpty()
                            ? QStringLiteral("未接入")
                            : QStringLiteral("remote  %1").arg(shmName));
  remote_copy_->setVisible(!shmName.isEmpty());
  ApplySources();
  UpdateVisibility();
}

void VideoStage::clearRemote() { setRemoteChannel(QString(), false); }

void VideoStage::setLocalChannel(const QString& shmName, bool ready) {
  local_shm_ = shmName;
  local_ready_ = ready;
  local_name_->setText(shmName.isEmpty()
                           ? QStringLiteral("local  未接入")
                           : QStringLiteral("local  %1").arg(shmName));
  local_copy_->setVisible(!shmName.isEmpty());
  ApplySources();
  UpdateVisibility();
}

void VideoStage::clearLocal() { setLocalChannel(QString(), false); }

void VideoStage::setRemoteRenderEnabled(bool on) {
  remote_on_ = on;
  ApplySources();
  UpdateVisibility();
}

void VideoStage::setLocalRenderEnabled(bool on) {
  local_on_ = on;
  ApplySources();
  UpdateVisibility();
}

void VideoStage::ApplySources() {
  auto configure = [](ShmVideoSource* source, bool on, const QString& name,
                      QString* active, ChannelStats* stats) {
    if (!on || name.isEmpty()) {
      if (source->isRunning()) source->Stop();
      active->clear();
      *stats = ChannelStats{};
      return;
    }
    if (*active == name && source->isRunning()) return;
    if (source->isRunning()) source->Stop();
    source->Start(name);
    *active = name;
  };
  configure(remote_source_, remote_on_, remote_shm_, &remote_active_shm_,
            &remote_stats_);
  configure(local_source_, local_on_, local_shm_, &local_active_shm_,
            &local_stats_);
}

void VideoStage::UpdateVisibility() {
  const bool remote_live = remote_on_ && !remote_shm_.isEmpty();
  remote_view_->setVisible(remote_live);
  remote_placeholder_->setVisible(!remote_live);
  if (!remote_on_) {
    remote_placeholder_->setText(QStringLiteral("远端渲染已关闭"));
  } else if (remote_shm_.isEmpty()) {
    remote_placeholder_->setText(QStringLiteral("未接入 —— 等待后端渲染段"));
  } else {
    remote_placeholder_->setText(QStringLiteral("等待首帧…"));
  }

  const bool local_live = local_on_ && !local_shm_.isEmpty();
  local_view_->setVisible(local_live);
  local_placeholder_->setVisible(!local_live);
  if (!local_on_) {
    local_placeholder_->setText(QStringLiteral("本地渲染已关闭"));
  } else if (local_shm_.isEmpty()) {
    local_placeholder_->setText(QStringLiteral("本地未接入"));
  } else {
    local_placeholder_->setText(QStringLiteral("等待首帧…"));
  }
}

void VideoStage::Tick() {
  auto pump = [](ShmVideoSource* source, VideoWidget* view,
                 ChannelStats* stats, bool enabled) {
    if (!enabled || source == nullptr || !source->isRunning()) {
      *stats = ChannelStats{};
      return;
    }
    QImage image;
    ShmVideoSource::Stats sample;
    const bool got = source->TakeLatest(&image, &sample);
    if (got) view->setFrame(image);
    view->setStats(sample.width, sample.height, sample.source_fps,
                   sample.display_fps, sample.skipped, sample.writer_drops,
                   sample.displayed_frames);
    view->setStale(sample.stale, sample.stale_ms);
    stats->attached = sample.width > 0;
    stats->width = sample.width;
    stats->height = sample.height;
    stats->sourceFps = sample.source_fps;
    stats->displayFps = sample.display_fps;
    stats->skipped = sample.skipped;
    stats->drops = sample.writer_drops;
    stats->frames = sample.displayed_frames;
    stats->stale = sample.stale;
    stats->staleMs = sample.stale_ms;
  };
  pump(remote_source_, remote_view_, &remote_stats_, remote_on_);
  pump(local_source_, local_view_, &local_stats_, local_on_);
}
