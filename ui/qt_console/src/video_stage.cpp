#include "video_stage.h"

#include <QDateTime>
#include <QFrame>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QPushButton>
#include <QResizeEvent>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <QDebug>

#include "shm_video_source.h"
#include "dma_buf_source.h"
#include "video_widget.h"

namespace {

constexpr int kPipMargin = 16;
constexpr int kOverlayMargin = 12;

QLabel* MakeOverlayLabel(const QString& text, const char* object_name,
                         QWidget* parent) {
  auto* label = new QLabel(text, parent);
  label->setObjectName(QString::fromLatin1(object_name));
  label->setStyleSheet(
      "QLabel { color:#C9D1D9; background:rgba(11,14,18,205);"
      " border-radius:6px; padding:3px 8px; font-size:12px; }");
  return label;
}

}  // namespace

VideoStage::VideoStage(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("videoStage"));
  setMinimumSize(480, 270);
  setStyleSheet("QWidget#videoStage { background:#0B0E12; }");

  remote_source_ = new ShmVideoSource(this);
  remote_source_->setThreadName(QStringLiteral("shm-remote"));
  local_source_ = new ShmVideoSource(this);
  local_source_->setThreadName(QStringLiteral("shm-local"));
  local_dma_source_ = new DmaBufSource(this);

  remote_view_ = new VideoWidget(this);
  remote_view_->setObjectName(QStringLiteral("remoteVideo"));
  remote_view_->setMinimumSize(0, 0);
  remote_view_->setCompact(true);
  remote_view_->setWaitingText(QStringLiteral("等待首帧…"));
  remote_view_->setNoSignalText(QStringLiteral("无信号"));
  local_view_ = new VideoWidget(this);
  local_view_->setObjectName(QStringLiteral("localVideo"));
  local_view_->setMinimumSize(0, 0);
  local_view_->setCompact(true);
  local_view_->setWaitingText(QStringLiteral("等待首帧…"));
  local_view_->setNoSignalText(QStringLiteral("无信号"));

  remote_placeholder_ = new QLabel(QStringLiteral("等待后端渲染段"), this);
  remote_placeholder_->setObjectName(QStringLiteral("remoteStageText"));
  remote_placeholder_->setAlignment(Qt::AlignCenter);
  remote_placeholder_->setWordWrap(true);
  remote_placeholder_->setStyleSheet("QLabel { color:#8B98A5; font-size:14px; }");
  local_placeholder_ = new QLabel(QStringLiteral("本地未接入"), this);
  local_placeholder_->setObjectName(QStringLiteral("localPipText"));
  local_placeholder_->setAlignment(Qt::AlignCenter);
  local_placeholder_->setWordWrap(true);
  local_placeholder_->setStyleSheet("QLabel { color:#8B98A5; font-size:12px; }");

  pip_frame_ = new QFrame(this);
  pip_frame_->setObjectName(QStringLiteral("pipFrame"));
  pip_frame_->setAttribute(Qt::WA_TransparentForMouseEvents);
  pip_frame_->setStyleSheet(
      "QFrame#pipFrame { background:transparent;"
      " border:1px solid #3A4656; border-radius:8px; }");

  pip_tag_ = MakeOverlayLabel(QStringLiteral("本地"), "pipTag", this);
  pip_tag_->setStyleSheet(
      "QLabel { color:#C9D1D9; background:rgba(11,14,18,190);"
      " border-radius:4px; padding:1px 6px; font-size:11px; }");

  status_label_ =
      MakeOverlayLabel(QStringLiteral("等待画面"), "stageStatus", this);

  controls_ = new QWidget(this);
  controls_->setObjectName(QStringLiteral("stageControls"));
  controls_->setStyleSheet(
      "QWidget#stageControls { background:rgba(11,14,18,200);"
      " border-radius:6px; }");
  auto* controls_layout = new QHBoxLayout(controls_);
  controls_layout->setContentsMargins(6, 3, 6, 3);
  controls_layout->setSpacing(6);
  swap_button_ = new QPushButton(QStringLiteral("交换"), controls_);
  swap_button_->setObjectName(QStringLiteral("swapViewsButton"));
  swap_button_->setFlat(true);
  swap_button_->setStyleSheet(
      "QPushButton { color:#C9D1D9; border:1px solid #3A4656;"
      " border-radius:4px; padding:1px 8px; }"
      "QPushButton:hover { background:#1D252F; }");
  copy_button_ = new QPushButton(QStringLiteral("复制段名"), controls_);
  copy_button_->setObjectName(QStringLiteral("copyShmButton"));
  copy_button_->setFlat(true);
  copy_button_->setStyleSheet(
      "QPushButton { color:#C9D1D9; border:1px solid #3A4656;"
      " border-radius:4px; padding:1px 8px; }"
      "QPushButton:hover { background:#1D252F; }");
  controls_layout->addWidget(swap_button_);
  controls_layout->addWidget(copy_button_);

  tick_timer_ = new QTimer(this);
  tick_timer_->setInterval(200);  // 无流时低频；ApplySources 会按需调到 16ms。
  connect(tick_timer_, &QTimer::timeout, this, &VideoStage::Tick);
  tick_timer_->start();

  connect(swap_button_, &QPushButton::clicked, this, &VideoStage::swapViews);
  connect(copy_button_, &QPushButton::clicked, this, [this] {
    emit copyRequested(EffectiveLocalIsMain() ? local_shm_ : remote_shm_);
  });

  UpdateVisibility();
  UpdateLayout();
}

VideoStage::~VideoStage() {
  if (local_dma_source_) {
    local_dma_source_->Stop();
  }
  if (local_source_ && local_source_->isRunning()) local_source_->Stop();
  if (remote_source_ && remote_source_->isRunning()) remote_source_->Stop();
}

void VideoStage::setRemoteChannel(const QString& shmName, bool ready) {
  remote_shm_ = shmName;
  remote_ready_ = ready;
  ApplySources();
  UpdateVisibility();
}

void VideoStage::clearRemote() { setRemoteChannel(QString(), false); }

void VideoStage::setLocalChannel(const QString& shmName, bool ready,
                                 const QString& dmaSocket,
                                 const QString& mode) {
  local_shm_name_ = shmName;
  QString chosen_socket = dmaSocket;
  if (qEnvironmentVariable("WEBRTC_UI_VIDEO_MODE", "auto") == "shm") {
    chosen_socket.clear();
  }
  local_dma_socket_ = chosen_socket;
  local_mode_ = local_dma_socket_.isEmpty() ? QStringLiteral("shm")
                                            : QStringLiteral("dmabuf");
  (void)mode;
  local_shm_ = local_dma_socket_.isEmpty() ? shmName : local_dma_socket_;
  local_ready_ = ready;
  qInfo() << "VideoStage local mode" << local_mode_ << "shm" << local_shm_name_
          << "dma" << local_dma_socket_;
  ApplySources();
  UpdateVisibility();
}

void VideoStage::clearLocal() {
  local_shm_name_.clear();
  local_dma_socket_.clear();
  local_mode_ = QStringLiteral("shm");
  setLocalChannel(QString(), false);
}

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

bool VideoStage::EffectiveLocalIsMain() const {
  const bool remote_live = remote_on_ && !remote_shm_.isEmpty();
  const bool local_live = local_on_ && !local_shm_.isEmpty();
  if (!remote_live && local_live) return true;
  if (remote_live && !local_live) return false;
  return local_is_main_;
}

QString VideoStage::mainChannel() const {
  return EffectiveLocalIsMain() ? QStringLiteral("local")
                                : QStringLiteral("remote");
}

void VideoStage::swapViews() {
  local_is_main_ = !local_is_main_;
  UpdateVisibility();
  UpdateLayout();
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
  if (local_dma_socket_.isEmpty()) {
    if (local_dma_source_->isRunning()) local_dma_source_->Stop();
    local_dma_active_socket_.clear();
    configure(local_source_, local_on_, local_shm_, &local_active_shm_,
              &local_stats_);
  } else {
    if (local_source_->isRunning()) local_source_->Stop();
    local_active_shm_.clear();
    // 设备/档位切换会换 helper socket，必须重启到新地址。
    if (local_dma_source_->isRunning() &&
        local_dma_active_socket_ != local_dma_socket_) {
      local_dma_source_->Stop();
    }
    if (local_on_) {
      if (!local_dma_source_->isRunning()) {
        local_dma_source_->Start(local_dma_socket_);
        local_dma_active_socket_ = local_dma_socket_;
      }
    } else if (local_dma_source_->isRunning()) {
      local_dma_source_->Stop();
      local_dma_active_socket_.clear();
    }
  }
  const bool active = remote_source_->isRunning() ||
                      local_source_->isRunning() ||
                      local_dma_source_->isRunning();
  // 有流时按 ~60fps 取帧；没有流时降到 5Hz，避免空转唤醒。
  tick_timer_->setInterval(active ? 16 : 200);
}

void VideoStage::UpdateVisibility() {
  const bool local_main = EffectiveLocalIsMain();
  const bool remote_live = remote_on_ && !remote_shm_.isEmpty();
  const bool local_live = local_on_ && !local_shm_.isEmpty();

  VideoWidget* main_view = local_main ? local_view_ : remote_view_;
  VideoWidget* pip_view = local_main ? remote_view_ : local_view_;
  QLabel* main_placeholder = local_main ? local_placeholder_ : remote_placeholder_;
  QLabel* pip_placeholder = local_main ? remote_placeholder_ : local_placeholder_;
  const bool main_live = local_main ? local_live : remote_live;
  const bool pip_live = local_main ? remote_live : local_live;
  const bool main_on = local_main ? local_on_ : remote_on_;
  const bool pip_on = local_main ? remote_on_ : local_on_;
  const bool main_has = local_main ? !local_shm_.isEmpty()
                                   : !remote_shm_.isEmpty();

  main_view->setVisible(main_live);
  main_placeholder->setVisible(!main_live);
  pip_view->setVisible(pip_live);
  // 副画面不可用时直接隐藏（不占位、不改变主画面布局）。
  pip_placeholder->setVisible(false);

  QString main_text = local_main ? QStringLiteral("本地未接入")
                                 : QStringLiteral("等待后端渲染段");
  if (!main_on) {
    main_text = local_main ? QStringLiteral("本地渲染已关闭")
                           : QStringLiteral("远端渲染已关闭");
  } else if (!main_has) {
    main_text = local_main ? QStringLiteral("本地未接入")
                           : QStringLiteral("等待后端渲染段");
  }
  main_placeholder->setText(main_text);

  QString pip_text = local_main ? QStringLiteral("等待后端渲染段")
                                : QStringLiteral("本地未接入");
  if (!pip_on) {
    pip_text = local_main ? QStringLiteral("远端渲染已关闭")
                          : QStringLiteral("本地渲染已关闭");
  } else if ((local_main && remote_shm_.isEmpty()) ||
             (!local_main && local_shm_.isEmpty())) {
    pip_text = local_main ? QStringLiteral("等待后端渲染段")
                          : QStringLiteral("本地未接入");
  }
  pip_placeholder->setText(pip_text);

  const bool both_live = remote_live && local_live;
  swap_button_->setVisible(both_live);
  pip_frame_->setVisible(pip_live);
  pip_tag_->setVisible(pip_live);
  pip_tag_->setText(local_main
                        ? QStringLiteral("远端")
                        : (local_dma_socket_.isEmpty()
                               ? QStringLiteral("本地 · SHM")
                               : QStringLiteral("本地 · DMA")));
  copy_button_->setVisible(main_has);
  controls_->setVisible(!swap_button_->isHidden() || !copy_button_->isHidden());
  UpdateOverlayText();
  UpdateLayout();
}

void VideoStage::UpdateOverlayText() {
  const bool local_main = EffectiveLocalIsMain();
  const ChannelStats& stats = local_main ? local_stats_ : remote_stats_;
  QString text = local_main ? QStringLiteral("本地") : QStringLiteral("远端");
  if (local_main) {
    text += local_dma_socket_.isEmpty() ? QStringLiteral(" · SHM")
                                        : QStringLiteral(" · DMA-BUF");
    if (!local_dma_socket_.isEmpty() && !stats.connected) {
      text += QStringLiteral(" · 重连中");
    }
  }
  if (stats.attached && stats.width > 0) {
    text += QStringLiteral(" · %1×%2 · %3 fps")
                .arg(stats.width)
                .arg(stats.height)
                .arg(stats.displayFps, 0, 'f', 1);
  } else {
    text += QStringLiteral(" · 等待画面");
  }
  status_label_->setText(text);
  status_label_->adjustSize();
}

void VideoStage::UpdateLayout() {
  const QRect area = rect();
  const bool local_main = EffectiveLocalIsMain();

  VideoWidget* main_view = local_main ? local_view_ : remote_view_;
  VideoWidget* pip_view = local_main ? remote_view_ : local_view_;
  QLabel* main_placeholder = local_main ? local_placeholder_ : remote_placeholder_;
  QLabel* pip_placeholder = local_main ? remote_placeholder_ : local_placeholder_;

  main_view->setGeometry(area);
  main_placeholder->setGeometry(area);

  int pip_width = std::clamp(static_cast<int>(area.width() * 0.26), 200, 400);
  pip_width = std::min(pip_width, std::max(160, area.width() - 2 * kPipMargin));
  int pip_height = std::max(90, pip_width * 9 / 16);
  pip_height = std::min(pip_height, std::max(80, area.height() - 2 * kPipMargin));
  const QRect pip_rect(area.width() - pip_width - kPipMargin,
                       area.height() - pip_height - kPipMargin, pip_width,
                       pip_height);
  pip_view->setGeometry(pip_rect);
  pip_placeholder->setGeometry(pip_rect);
  pip_frame_->setGeometry(pip_rect);
  pip_tag_->adjustSize();
  pip_tag_->move(pip_rect.left() + 8, pip_rect.top() + 8);

  if (!main_view->isHidden()) main_view->raise();
  if (!pip_view->isHidden()) pip_view->raise();
  if (!pip_frame_->isHidden()) pip_frame_->raise();
  if (!pip_tag_->isHidden()) pip_tag_->raise();
  status_label_->raise();
  controls_->raise();

  status_label_->adjustSize();
  status_label_->move(kOverlayMargin,
                      area.height() - status_label_->height() - kOverlayMargin);
  controls_->adjustSize();
  controls_->move(area.width() - controls_->width() - kOverlayMargin,
                  kOverlayMargin);
}

void VideoStage::resizeEvent(QResizeEvent* event) {
  QWidget::resizeEvent(event);
  UpdateLayout();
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
    // 只在有新帧时重绘；紧凑控件不显示统计，setStats 不再触发 update。
    if (got) view->setFrame(image);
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
  if (local_dma_socket_.isEmpty()) {
    pump(local_source_, local_view_, &local_stats_, local_on_);
  } else if (local_on_ && local_dma_source_->isRunning()) {
    // DMA 源自己负责重连；断开期间保留最后一帧并显示“重连中”。
    QImage image;
    DmaBufSource::Stats sample;
    const bool got = local_dma_source_->TakeLatest(&image, &sample);
    if (got) local_view_->setFrame(image);
    local_view_->setStale(sample.stale, sample.stale_ms);
    local_stats_.attached = sample.width > 0;
    local_stats_.width = sample.width;
    local_stats_.height = sample.height;
    local_stats_.sourceFps = sample.source_fps;
    local_stats_.displayFps = sample.display_fps;
    local_stats_.skipped = sample.skipped;
    local_stats_.drops = sample.writer_drops;
    local_stats_.frames = sample.displayed_frames;
    local_stats_.stale = sample.stale;
    local_stats_.staleMs = sample.stale_ms;
    local_stats_.connected = sample.connected;
  } else {
    local_stats_ = ChannelStats{};
  }

  // 状态条 4Hz 刷新即可，不参与 60fps 节拍。
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  if (now - last_overlay_ms_ >= 250) {
    last_overlay_ms_ = now;
    UpdateOverlayText();
  }
}
