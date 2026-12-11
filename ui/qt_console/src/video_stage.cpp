#include "video_stage.h"

#include <QDateTime>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QOpenGLContext>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QResizeEvent>
#include <QSurfaceFormat>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <chrono>
#include <QDebug>

#include "shm_video_source.h"
#include "dma_buf_source.h"
#include "video_canvas.h"
#include "video_view.h"

/** 视频字幕：白字黑边，最多 2 行，居中。 */
class SubtitleLabel : public QWidget {
 public:
  explicit SubtitleLabel(QWidget* parent) : QWidget(parent) {
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setAttribute(Qt::WA_NoSystemBackground);
    setVisible(false);
  }

  void SetCaption(const QString& text, bool asr) {
    text_ = text;
    asr_ = asr;
    update();
  }
  void Clear() {
    text_.clear();
    update();
  }
  QString Text() const { return text_; }

  int PreferredHeight(int width) const {
    return LinesFor(width).size() * LineHeight() + Padding() * 2;
  }

 protected:
  void paintEvent(QPaintEvent*) override {
    if (text_.isEmpty()) return;
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    QFont f = Font();
    p.setFont(f);
    QFontMetrics fm(f);
    const int lh = fm.lineSpacing();
    const auto lines = LinesFor(width());
    int y = Padding();
    for (const QString& line : lines) {
      QPainterPath path;
      const qreal x = (width() - fm.horizontalAdvance(line)) / 2.0;
      path.addText(x, y + fm.ascent(), f, line);
      QPen stroke(QColor(0, 0, 0, asr_ ? 220 : 255));
      stroke.setWidthF(asr_ ? 3.5 : 4.5);
      stroke.setJoinStyle(Qt::RoundJoin);
      stroke.setCapStyle(Qt::RoundCap);
      p.setPen(stroke);
      p.setBrush(Qt::NoBrush);
      p.drawPath(path);
      p.setPen(Qt::NoPen);
      p.setBrush(QColor(255, 255, 255, asr_ ? 218 : 255));
      p.drawPath(path);
      y += lh;
    }
  }

 private:
  QFont Font() const {
    QFont f = font();
    f.setPixelSize(asr_ ? 22 : 28);
    f.setBold(!asr_);
    return f;
  }
  int Padding() const { return asr_ ? 6 : 8; }
  int LineHeight() const { return QFontMetrics(Font()).lineSpacing(); }

  QStringList LinesFor(int width) const {
    QFont f = Font();
    QFontMetrics fm(f);
    const int max_w = std::max(40, width - Padding() * 2);
    QStringList out;
    QString cur;
    bool truncated = false;
    for (const QChar ch : text_) {
      if (ch == '\n') {
        out << cur;
        cur.clear();
        if (out.size() >= 2) { truncated = true; break; }
        continue;
      }
      const QString cand = cur + ch;
      if (fm.horizontalAdvance(cand) > max_w && !cur.isEmpty()) {
        out << cur;
        cur = QString(ch);
        if (out.size() >= 2) { truncated = true; break; }
      } else {
        cur = cand;
      }
    }
    if (!truncated && !cur.isEmpty()) out << cur;
    if (out.size() > 2) out = out.mid(0, 2);
    if (truncated && !out.isEmpty()) {
      out.last() = fm.elidedText(out.last() + QStringLiteral("…"),
                                 Qt::ElideRight, max_w);
    }
    return out;
  }

  QString text_;
  bool asr_ = false;
};

namespace {

constexpr int kPipMargin = 16;
constexpr int kOverlayMargin = 12;

bool DiagEnabled() {
  static const bool enabled = qEnvironmentVariableIsSet("WEBRTC_UI_VIDEO_DIAG");
  return enabled;
}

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
  remote_dma_source_ = new DmaBufSource(this);

  // 渲染后端选择：默认 GPU（QOpenGLWidget），失败或强制时退回软件光栅。
  bool want_gl = qEnvironmentVariable("WEBRTC_UI_RENDER", "gl") != "sw";
  if (want_gl) {
    QSurfaceFormat fmt;
    fmt.setRenderableType(QSurfaceFormat::OpenGL);
    fmt.setVersion(3, 0);
    fmt.setProfile(QSurfaceFormat::CompatibilityProfile);
    QOpenGLContext probe;
    probe.setFormat(fmt);
    want_gl = probe.create();
    if (!want_gl) qWarning() << "VideoStage: OpenGL unavailable, software";
  }
  gl_mode_ = want_gl;
  canvas_ = CreateVideoCanvas(this, want_gl);
  canvas_widget_ = canvas_->asWidget();
  canvas_widget_->setObjectName(QStringLiteral("videoCanvas"));
  canvas_widget_->setMinimumSize(0, 0);
  canvas_->SetWaitingText(QStringLiteral("等待画面"));
  pip_enabled_ = !qEnvironmentVariableIsSet("WEBRTC_UI_DISABLE_PIP");
  canvas_->SetPipEnabled(pip_enabled_);
  // 源统一输出原始帧；GL 画布零拷贝上传，软件画布内部转换。
  remote_source_->SetRawOutput(true);
  local_source_->SetRawOutput(true);
  local_dma_source_->SetRawOutput(true);
  remote_dma_source_->SetRawOutput(true);
  qInfo() << "VideoStage render backend" << (gl_mode_ ? "gl" : "software")
          << "canvas pip" << pip_enabled_ << "build 2026-11-23-canvas";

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

  // ---- 字幕：显示（顶部 text / 底部 asr）+ 输入条 ----
  caption_top_ = new SubtitleLabel(this);
  caption_bottom_ = new SubtitleLabel(this);
  caption_button_ = new QPushButton(QStringLiteral("字幕"), controls_);
  caption_button_->setObjectName(QStringLiteral("captionButton"));
  caption_button_->setFlat(true);
  caption_button_->setStyleSheet(
      "QPushButton { color:#C9D1D9; border:1px solid #3A4656;"
      " border-radius:4px; padding:1px 8px; }"
      "QPushButton:hover { background:#1D252F; }");
  controls_layout->addWidget(caption_button_);

  caption_bar_ = new QWidget(this);
  caption_bar_->setObjectName(QStringLiteral("captionBar"));
  caption_bar_->setStyleSheet(
      "QWidget#captionBar { background:rgba(11,14,18,220);"
      " border:1px solid #3A4656; border-radius:8px; }");
  auto* bar_layout = new QHBoxLayout(caption_bar_);
  bar_layout->setContentsMargins(8, 4, 8, 4);
  bar_layout->setSpacing(6);
  caption_edit_ = new QLineEdit(caption_bar_);
  caption_edit_->setObjectName(QStringLiteral("captionEdit"));
  caption_edit_->setPlaceholderText(QStringLiteral("输入字幕（≤200字），回车发送"));
  caption_edit_->setStyleSheet(
      "QLineEdit { color:#E6EDF3; background:#0D1117;"
      " border:1px solid #3A4656; border-radius:4px; padding:2px 6px; }");
  auto* caption_send_ = new QPushButton(QStringLiteral("发送"), caption_bar_);
  caption_send_->setFlat(true);
  caption_send_->setStyleSheet(
      "QPushButton { color:#C9D1D9; border:1px solid #3A4656;"
      " border-radius:4px; padding:1px 10px; }"
      "QPushButton:hover { background:#1D252F; }");
  bar_layout->addWidget(caption_edit_, 1);
  bar_layout->addWidget(caption_send_);
  caption_bar_->hide();

  connect(caption_button_, &QPushButton::clicked, this, [this] {
    caption_bar_->setVisible(!caption_bar_->isVisible());
    if (caption_bar_->isVisible()) {
      caption_edit_->setFocus();
      caption_edit_->selectAll();
    }
    UpdateLayout();
  });
  auto send_caption = [this] {
    const QString text = caption_edit_->text().trimmed();
    if (text.isEmpty()) return;
    emit captionSubmitted(text.left(200));
    caption_edit_->clear();
    caption_bar_->hide();
    UpdateLayout();
  };
  connect(caption_send_, &QPushButton::clicked, this, send_caption);
  connect(caption_edit_, &QLineEdit::returnPressed, this, send_caption);

  UpdateVisibility();
  UpdateLayout();
}

VideoStage::~VideoStage() {
  if (local_dma_source_) {
    local_dma_source_->Stop();
  }
  if (remote_dma_source_) {
    remote_dma_source_->Stop();
  }
  if (local_source_ && local_source_->isRunning()) local_source_->Stop();
  if (remote_source_ && remote_source_->isRunning()) remote_source_->Stop();
}

void VideoStage::setRemoteChannel(const QString& shmName, bool ready,
                                  const QString& dmaSocket,
                                  const QString& mode) {
  remote_shm_name_ = shmName;
  QString chosen_socket = dmaSocket;
  if (qEnvironmentVariable("WEBRTC_UI_VIDEO_MODE", "auto") == "shm") {
    chosen_socket.clear();
  }
  remote_dma_socket_ = chosen_socket;
  remote_shm_ = remote_dma_socket_.isEmpty() ? shmName : remote_dma_socket_;
  remote_ready_ = ready;
  (void)mode;
  qInfo() << "VideoStage remote mode" << (remote_dma_socket_.isEmpty() ? "shm"
                                                                      : "dmabuf")
          << "shm" << remote_shm_name_ << "dma" << remote_dma_socket_
          << "view" << (mode.isEmpty() ? QStringLiteral("?") : mode);
  ApplySources();
  UpdateVisibility();
}

void VideoStage::clearRemote() {
  remote_shm_name_.clear();
  remote_dma_socket_.clear();
  setRemoteChannel(QString(), false);
}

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

void VideoStage::ShowTextCaption(const QString& text) {
  if (!caption_top_) return;
  caption_top_text_ = text.left(200);
  caption_top_->SetCaption(caption_top_text_, false);
  caption_top_->setVisible(!caption_top_text_.isEmpty());
  const int gen = ++caption_top_gen_;
  QTimer::singleShot(30000, this, [this, gen] {
    if (gen != caption_top_gen_) return;
    caption_top_text_.clear();
    caption_top_->Clear();
    caption_top_->hide();
    UpdateLayout();
  });
  UpdateLayout();
}

void VideoStage::ShowAsrCaption(const QString& text) {
  if (!caption_bottom_) return;
  caption_bottom_text_ = text.left(200);
  caption_bottom_->SetCaption(
      caption_bottom_text_.isEmpty()
          ? QString()
          : QStringLiteral("识别：") + caption_bottom_text_,
      true);
  caption_bottom_->setVisible(!caption_bottom_text_.isEmpty());
  const int gen = ++caption_bottom_gen_;
  QTimer::singleShot(30000, this, [this, gen] {
    if (gen != caption_bottom_gen_) return;
    caption_bottom_text_.clear();
    caption_bottom_->Clear();
    caption_bottom_->hide();
    UpdateLayout();
  });
  UpdateLayout();
}

void VideoStage::ClearCaptions() {
  ++caption_top_gen_;
  ++caption_bottom_gen_;
  caption_top_text_.clear();
  caption_bottom_text_.clear();
  if (caption_top_) {
    caption_top_->Clear();
    caption_top_->hide();
  }
  if (caption_bottom_) {
    caption_bottom_->Clear();
    caption_bottom_->hide();
  }
  if (caption_bar_) {
    caption_bar_->hide();
    caption_edit_->clear();
  }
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
  if (remote_dma_socket_.isEmpty()) {
    if (remote_dma_source_->isRunning()) remote_dma_source_->Stop();
    remote_dma_active_socket_.clear();
    configure(remote_source_, remote_on_, remote_shm_, &remote_active_shm_,
              &remote_stats_);
  } else {
    if (remote_source_->isRunning()) remote_source_->Stop();
    remote_active_shm_.clear();
    if (remote_dma_source_->isRunning() &&
        remote_dma_active_socket_ != remote_dma_socket_) {
      remote_dma_source_->Stop();
    }
    if (remote_on_) {
      if (!remote_dma_source_->isRunning()) {
        remote_dma_source_->Start(remote_dma_socket_);
        remote_dma_active_socket_ = remote_dma_socket_;
      }
    } else if (remote_dma_source_->isRunning()) {
      remote_dma_source_->Stop();
      remote_dma_active_socket_.clear();
    }
  }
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
                      remote_dma_source_->isRunning() ||
                      local_dma_source_->isRunning();
  // 有流时按 ~60fps 取帧；没有流时降到 5Hz，避免空转唤醒。
  const int interval = active ? 16 : 200;
  if (DiagEnabled() && tick_timer_->interval() != interval) {
    qInfo() << "VideoStage tick interval" << interval
            << "remoteShm" << remote_source_->isRunning()
            << "localShm" << local_source_->isRunning()
            << "remoteDma" << remote_dma_source_->isRunning()
            << "localDma" << local_dma_source_->isRunning();
  }
  tick_timer_->setInterval(interval);
}

void VideoStage::UpdateVisibility() {
  const bool local_main = EffectiveLocalIsMain();
  const bool remote_live = remote_on_ && !remote_shm_.isEmpty();
  const bool local_live = local_on_ && !local_shm_.isEmpty();

  QLabel* main_placeholder = local_main ? local_placeholder_ : remote_placeholder_;
  QLabel* pip_placeholder = local_main ? remote_placeholder_ : local_placeholder_;
  const bool main_live = local_main ? local_live : remote_live;
  const bool pip_live = local_main ? remote_live : local_live;
  const bool main_on = local_main ? local_on_ : remote_on_;
  const bool pip_on = local_main ? remote_on_ : local_on_;
  const bool main_has = local_main ? !local_shm_.isEmpty()
                                   : !remote_shm_.isEmpty();

  canvas_widget_->setVisible(main_live || pip_live);
  main_placeholder->setVisible(!main_live);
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
  const bool pip_shown = pip_live && pip_enabled_;
  pip_frame_->setVisible(pip_shown);
  pip_tag_->setVisible(pip_shown);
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
  } else {
    text += remote_dma_socket_.isEmpty() ? QStringLiteral(" · SHM")
                                         : QStringLiteral(" · DMA-BUF");
  }
  text += gl_mode_ ? QStringLiteral(" · OpenGL") : QStringLiteral(" · 软件");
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

  QLabel* main_placeholder = local_main ? local_placeholder_ : remote_placeholder_;
  QLabel* pip_placeholder = local_main ? remote_placeholder_ : local_placeholder_;

  canvas_widget_->setGeometry(area);
  main_placeholder->setGeometry(area);
  const QRect pip_rect = canvas_->PipRect();
  pip_placeholder->setGeometry(pip_rect);
  pip_frame_->setGeometry(pip_rect);
  pip_tag_->adjustSize();
  pip_tag_->move(pip_rect.left() + 8, pip_rect.top() + 8);

  // 字幕几何：顶部 text、底部 asr；输入条出现时底部字幕上移。
  int bar_h = 0;
  const bool bar_visible = caption_bar_ && caption_bar_->isVisible();
  if (caption_bar_) {
    const int bar_w = std::min(640, static_cast<int>(area.width() * 0.7));
    bar_h = caption_bar_->sizeHint().height();
    caption_bar_->setGeometry((area.width() - bar_w) / 2,
                              area.height() - bar_h - 16, bar_w, bar_h);
  }
  const int caption_w = static_cast<int>(area.width() * 0.86);
  if (caption_top_ && caption_top_->isVisible()) {
    caption_top_->setGeometry((area.width() - caption_w) / 2, 14, caption_w,
                              caption_top_->PreferredHeight(caption_w));
  }
  if (caption_bottom_ && caption_bottom_->isVisible()) {
    const int ch = caption_bottom_->PreferredHeight(caption_w);
    const int cy = area.height() - (bar_visible ? bar_h + 8 : 0) - ch - 20;
    caption_bottom_->setGeometry((area.width() - caption_w) / 2, cy,
                                 caption_w, ch);
  }

  if (!canvas_widget_->isHidden()) canvas_widget_->raise();
  if (!pip_frame_->isHidden()) pip_frame_->raise();
  if (!pip_tag_->isHidden()) pip_tag_->raise();
  if (caption_top_ && caption_top_->isVisible()) caption_top_->raise();
  if (caption_bottom_ && caption_bottom_->isVisible()) caption_bottom_->raise();
  if (bar_visible) caption_bar_->raise();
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
  const bool local_main = EffectiveLocalIsMain();
  if (!has_last_main_ || last_local_main_ != local_main) {
    has_last_main_ = true;
    last_local_main_ = local_main;
    qInfo() << "VideoStage main view" << (local_main ? "local" : "remote");
    UpdateVisibility();
  }

  bool remote_active = false;
  if (remote_on_) {
    if (!remote_dma_socket_.isEmpty() && remote_dma_source_->isRunning()) {
      remote_active = true;
      DmaBufSource::Stats sample;
      VideoFrameData frame;
      if (remote_dma_source_->TakeLatestFrame(&frame, &sample)) {
        canvas_->SetFrame(VideoCanvas::kRemote, frame);
      }
      canvas_->SetStale(VideoCanvas::kRemote, sample.stale, sample.stale_ms);
      remote_stats_.attached = sample.width > 0;
      remote_stats_.width = sample.width;
      remote_stats_.height = sample.height;
      remote_stats_.sourceFps = sample.source_fps;
      remote_stats_.displayFps = sample.display_fps;
      remote_stats_.skipped = sample.skipped;
      remote_stats_.drops = sample.writer_drops;
      remote_stats_.frames = sample.displayed_frames;
      remote_stats_.stale = sample.stale;
      remote_stats_.staleMs = sample.stale_ms;
      remote_stats_.connected = sample.connected;
    } else if (remote_dma_socket_.isEmpty() && !remote_shm_.isEmpty() &&
               remote_source_->isRunning()) {
      remote_active = true;
      ShmVideoSource::Stats sample;
      VideoFrameData frame;
      if (remote_source_->TakeLatestFrame(&frame, &sample)) {
        canvas_->SetFrame(VideoCanvas::kRemote, frame);
        const auto now_ms = std::chrono::duration_cast<
            std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        auto delta = [](qint64 later, qint64 earlier) {
          return static_cast<int>(std::max<qint64>(0, later - earlier));
        };
        if (frame.write_time_ms > 0) {
          remote_stats_.frameAgeMs =
              delta(now_ms, static_cast<qint64>(frame.write_time_ms));
          remote_stats_.uiWaitMs = remote_stats_.frameAgeMs;
        }
        remote_stats_.frameId = frame.frame_id;
        if (frame.recv_first_ms > 0) {
          remote_stats_.pipelineMs =
              delta(now_ms, static_cast<qint64>(frame.recv_first_ms));
        }
        if (frame.recv_last_ms > 0 && frame.decode_start_ms > 0) {
          remote_stats_.jitterMs =
              delta(static_cast<qint64>(frame.decode_start_ms),
                    static_cast<qint64>(frame.recv_last_ms));
        }
        if (frame.decode_start_ms > 0 && frame.decode_finish_ms > 0) {
          remote_stats_.decodeMs =
              delta(static_cast<qint64>(frame.decode_finish_ms),
                    static_cast<qint64>(frame.decode_start_ms));
        }
        if (frame.decode_finish_ms > 0 && frame.write_time_ms > 0) {
          remote_stats_.shmMs =
              delta(static_cast<qint64>(frame.write_time_ms),
                    static_cast<qint64>(frame.decode_finish_ms));
        }
        if (frame.ntp_time_ms > 0) {
          constexpr qint64 kNtpToUnixMs = 2208988800000LL;
          const qint64 unix_capture = frame.ntp_time_ms - kNtpToUnixMs;
          const qint64 unix_now = QDateTime::currentMSecsSinceEpoch();
          remote_stats_.e2eAgeMs =
              static_cast<int>(std::max<qint64>(0, unix_now - unix_capture));
          if (remote_stats_.pipelineMs > 0) {
            remote_stats_.captureToRecvMs =
                std::max(0, remote_stats_.e2eAgeMs -
                                remote_stats_.pipelineMs);
          }
        }
      }
      canvas_->SetStale(VideoCanvas::kRemote, sample.stale, sample.stale_ms);
      remote_stats_.attached = sample.width > 0;
      remote_stats_.width = sample.width;
      remote_stats_.height = sample.height;
      remote_stats_.sourceFps = sample.source_fps;
      remote_stats_.displayFps = sample.display_fps;
      remote_stats_.skipped = sample.skipped;
      remote_stats_.drops = sample.writer_drops;
      remote_stats_.frames = sample.displayed_frames;
      remote_stats_.stale = sample.stale;
      remote_stats_.staleMs = sample.stale_ms;
    } else {
      remote_stats_ = ChannelStats{};
    }
  } else {
    remote_stats_ = ChannelStats{};
  }

  bool local_active = false;
  if (local_on_) {
    if (!local_dma_socket_.isEmpty() && local_dma_source_->isRunning()) {
      local_active = true;
      DmaBufSource::Stats sample;
      VideoFrameData frame;
      if (local_dma_source_->TakeLatestFrame(&frame, &sample)) {
        canvas_->SetFrame(VideoCanvas::kLocal, frame);
      }
      canvas_->SetStale(VideoCanvas::kLocal, sample.stale, sample.stale_ms);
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
    } else if (local_dma_socket_.isEmpty() && !local_shm_.isEmpty() &&
               local_source_->isRunning()) {
      local_active = true;
      ShmVideoSource::Stats sample;
      VideoFrameData frame;
      if (local_source_->TakeLatestFrame(&frame, &sample)) {
        canvas_->SetFrame(VideoCanvas::kLocal, frame);
      }
      canvas_->SetStale(VideoCanvas::kLocal, sample.stale, sample.stale_ms);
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
    } else {
      local_stats_ = ChannelStats{};
    }
  } else {
    local_stats_ = ChannelStats{};
  }

  canvas_->SetActive(VideoCanvas::kRemote, remote_active);
  canvas_->SetActive(VideoCanvas::kLocal, local_active);
  canvas_->SetMainChannel(local_main ? VideoCanvas::kLocal
                                     : VideoCanvas::kRemote);
  canvas_->SetPipEnabled(pip_enabled_);
  canvas_widget_->setVisible(remote_active || local_active);

  // 状态条 4Hz 刷新即可，不参与 60fps 节拍。
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  if (DiagEnabled() && now - last_diag_ms_ >= 1000) {
    last_diag_ms_ = now;
    qInfo() << "VideoStage diag"
            << "tick" << tick_timer_->interval()
            << "remoteOn" << remote_on_
            << "remoteActive" << remote_active
            << "remoteDma" << !remote_dma_socket_.isEmpty()
            << "remoteShmName" << remote_shm_name_
            << "remoteShm" << remote_source_->isRunning()
            << "remoteSrcFps" << remote_stats_.sourceFps
            << "remoteDispFps" << remote_stats_.displayFps
            << "remoteFrameAgeMs" << remote_stats_.frameAgeMs
            << "remoteE2eAgeMs" << remote_stats_.e2eAgeMs
            << "remoteFrameId" << remote_stats_.frameId
            << "remoteSkipped" << remote_stats_.skipped
            << "remoteDrops" << remote_stats_.drops
            << "remoteFrames" << remote_stats_.frames
            << "localActive" << local_active
            << "localDma" << !local_dma_socket_.isEmpty();
  }
  if (now - last_overlay_ms_ >= 250) {
    last_overlay_ms_ = now;
    UpdateOverlayText();
  }
}
