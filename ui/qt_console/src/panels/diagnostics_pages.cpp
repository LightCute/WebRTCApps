#include "diagnostics_pages.h"

#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QPushButton>
#include <QTableWidget>
#include <QTabWidget>
#include <QTextEdit>
#include <QVBoxLayout>

#include <QAbstractButton>
#include <QDateTime>

#include "device_label.h"
#include "sparkline.h"
#include "stats_controller.h"

namespace {

QLabel* Caption(const QString& text) {
  auto* label = new QLabel(text);
  label->setStyleSheet("QLabel { color:#8B98A5; font-size:12px; }");
  return label;
}

QLabel* Value(const QString& object_name) {
  auto* label = new QLabel(QStringLiteral("–"));
  label->setObjectName(object_name);
  label->setTextInteractionFlags(Qt::TextSelectableByMouse);
  label->setStyleSheet("QLabel { color:#E6EDF3; font-size:13px; }");
  return label;
}

QWidget* MakeTile(const QString& caption, QLabel** value_out,
                  const QString& object_name) {
  auto* frame = new QFrame;
  frame->setObjectName(object_name + QStringLiteral("Frame"));
  frame->setStyleSheet(
      QStringLiteral("QFrame#%1 { background:#12171D;"
                     " border:1px solid #232C37; border-radius:4px; }")
          .arg(frame->objectName()));
  frame->setMinimumHeight(56);
  auto* layout = new QVBoxLayout(frame);
  layout->setContentsMargins(8, 6, 8, 6);
  layout->setSpacing(0);
  auto* value = new QLabel(QStringLiteral("–"));
  value->setObjectName(object_name);
  value->setMinimumHeight(24);
  value->setStyleSheet(
      "QLabel { color:#E6EDF3; font-family:monospace; font-size:19px; }");
  auto* label = new QLabel(caption);
  label->setStyleSheet("QLabel { color:#8B98A5; font-size:11px; }");
  layout->addWidget(value);
  layout->addWidget(label);
  *value_out = value;
  return frame;
}

QWidget* MakeSparkRow(const QString& caption, Sparkline** out,
                      QWidget* parent) {
  auto* row = new QWidget(parent);
  auto* layout = new QHBoxLayout(row);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(8);
  auto* label = new QLabel(caption, row);
  label->setFixedWidth(40);
  label->setStyleSheet("QLabel { color:#8B98A5; font-size:11px; }");
  auto* spark = new Sparkline(row);
  layout->addWidget(label);
  layout->addWidget(spark, 1);
  *out = spark;
  return row;
}

QString FormatBitrate(int bps) {
  if (bps <= 0) return QStringLiteral("–");
  if (bps >= 1000000) {
    return QStringLiteral("%1 Mbps").arg(bps / 1000000.0, 0, 'f', 1);
  }
  return QStringLiteral("%1 kbps").arg(bps / 1000);
}

QString ShortBitrate(int bps) {
  if (bps <= 0) return QStringLiteral("–");
  if (bps >= 1000000) {
    return QStringLiteral("%1M").arg(bps / 1000000.0, 0, 'f', 1);
  }
  return QStringLiteral("%1k").arg(bps / 1000);
}

QString FormatConnectionStats(const QJsonObject& stats) {
  if (stats.isEmpty()) return QStringLiteral("未采集");
  const QJsonObject pair = stats.value("candidate_pair").toObject();
  const QJsonObject local = pair.value("local_candidate").toObject();
  const QJsonObject remote = pair.value("remote_candidate").toObject();
  const QJsonObject transport = stats.value("transport").toObject();
  const QJsonObject dc = stats.value("data_channel").toObject();

  QStringList lines;
  lines << QStringLiteral("候选对：%1 %2 %3:%4  →  %5 %6 %7:%8")
               .arg(local.value("candidate_type").toString(),
                    local.value("protocol").toString(),
                    local.value("ip").toString())
               .arg(local.value("port").toInt())
               .arg(remote.value("candidate_type").toString(),
                    remote.value("protocol").toString(),
                    remote.value("ip").toString())
               .arg(remote.value("port").toInt());
  lines << QStringLiteral("RTT %1 ms · 出向可用 %2 · 入向可用 %3")
               .arg(pair.value("current_round_trip_time").toDouble(), 0, 'f',
                    1)
               .arg(FormatBitrate(
                   pair.value("available_outgoing_bitrate").toInt()))
               .arg(FormatBitrate(
                   pair.value("available_incoming_bitrate").toInt()));
  lines << QStringLiteral(
               "传输：dtls=%1 · ice=%2 · role=%3 · 收 %4 包 / 发 %5 包")
               .arg(transport.value("dtls_state").toString(),
                    transport.value("ice_state").toString(),
                    transport.value("ice_role").toString())
               .arg(transport.value("packets_received").toInt())
               .arg(transport.value("packets_sent").toInt());
  lines << QStringLiteral(
               "DataChannel：%1 · 收 %2 消息/%3 B · 发 %4 消息/%5 B")
               .arg(dc.value("state").toString())
               .arg(dc.value("messages_received").toInt())
               .arg(dc.value("bytes_received").toInt())
               .arg(dc.value("messages_sent").toInt())
               .arg(dc.value("bytes_sent").toInt());
  lines << QStringLiteral("RTP 通道：本地入 %1 · 本地出 %2 · 远端入 %3")
               .arg(stats.value("inbound_rtp").toArray().size())
               .arg(stats.value("outbound_rtp").toArray().size())
               .arg(stats.value("remote_inbound_rtp").toArray().size());
  return lines.join(QLatin1Char('\n'));
}

QString FormatAge(int ms) {
  if (ms < 0) return QStringLiteral("–");
  if (ms < 1000) return QStringLiteral("刚刚");
  return QStringLiteral("%1 s 前").arg(ms / 1000.0, 0, 'f', 1);
}

QString FormatBytes(qint64 bytes) {
  if (bytes >= 1024LL * 1024) {
    return QStringLiteral("%1 MB").arg(bytes / 1048576.0, 0, 'f', 1);
  }
  if (bytes >= 1024) {
    return QStringLiteral("%1 KB").arg(bytes / 1024.0, 0, 'f', 1);
  }
  return QStringLiteral("%1 B").arg(bytes);
}

QString FormatSnapshotAt(qint64 at_ms) {
  if (at_ms <= 0) return QStringLiteral("未采集");
  return QStringLiteral("采集于 %1")
      .arg(QDateTime::fromMSecsSinceEpoch(at_ms).toString("HH:mm:ss"));
}

QString FormatVideoInbound(const SnapshotVideoInbound& in) {
  if (!in.present) return QStringLiteral("无视频 RTP（未通话或本机未收视频）");
  return QStringLiteral("%1 · %2×%3@%4\n"
                        "解码 %5 帧 / 丢弃 %6 · 收 %7 包 / %8 · 丢 %9 · jitter %10 ms")
      .arg(in.codec)
      .arg(in.width)
      .arg(in.height)
      .arg(in.fps)
      .arg(in.framesDecoded)
      .arg(in.framesDropped)
      .arg(in.packetsReceived)
      .arg(FormatBytes(in.bytesReceived))
      .arg(in.packetsLost)
      .arg(in.jitterMs, 0, 'f', 1);
}

QString FormatVideoOutbound(const SnapshotVideoOutbound& out) {
  if (!out.present) return QStringLiteral("本机未发送视频");
  return QStringLiteral("%1 · 目标 %2 · 发 %3 包 / %4 · 编码 %5 帧 @%6 fps · 限制 %7")
      .arg(out.codec)
      .arg(ShortBitrate(static_cast<int>(out.targetBitrateBps)))
      .arg(out.packetsSent)
      .arg(FormatBytes(out.bytesSent))
      .arg(out.framesEncoded)
      .arg(out.fps)
      .arg(out.qualityLimitation.isEmpty() ? QStringLiteral("none")
                                           : out.qualityLimitation);
}

QString FormatRemoteInbound(const SnapshotRemoteInbound& remote) {
  if (!remote.present) return QStringLiteral("无远端反馈");
  return QStringLiteral("RTT %1 ms · 丢包率 %2 · jitter %3 ms")
      .arg(remote.rttMs, 0, 'f', 1)
      .arg(remote.fractionLost, 0, 'f', 3)
      .arg(remote.jitterMs, 0, 'f', 1);
}

QString FormatAudioInbound(const SnapshotAudioInbound& in) {
  if (!in.present) return QStringLiteral("无音频 RTP（未通话或本机未收音频）");
  return QStringLiteral("%1 · 收 %2 包 / %3 · 丢 %4 · jitter %5 ms · level %6")
      .arg(in.codec)
      .arg(in.packetsReceived)
      .arg(FormatBytes(in.bytesReceived))
      .arg(in.packetsLost)
      .arg(in.jitterMs, 0, 'f', 1)
      .arg(in.audioLevel, 0, 'f', 2);
}

QString FormatAudioOutbound(const SnapshotAudioOutbound& out) {
  if (!out.present) return QStringLiteral("本机未发送音频");
  return QStringLiteral("%1 · 目标 %2 · 发 %3 包 / %4")
      .arg(out.codec)
      .arg(ShortBitrate(static_cast<int>(out.targetBitrateBps)))
      .arg(out.packetsSent)
      .arg(FormatBytes(out.bytesSent));
}

QString AvailabilityLabel(const AudioDeviceInfo& device) {
  if (device.availability == "yes") return QStringLiteral("是");
  if (device.availability == "no") return QStringLiteral("否");
  return QStringLiteral("未知");
}

QString JsonText(const QJsonObject& object) {
  if (object.isEmpty()) return QString();
  return QString::fromUtf8(
      QJsonDocument(object).toJson(QJsonDocument::Indented));
}

QComboBox* MakeIntervalCombo(QWidget* parent, const QString& object_name) {
  auto* combo = new QComboBox(parent);
  combo->setObjectName(object_name);
  combo->addItem(QStringLiteral("0.5s"), 500);
  combo->addItem(QStringLiteral("1s"), 1000);
  combo->addItem(QStringLiteral("2s"), 2000);
  combo->addItem(QStringLiteral("5s"), 5000);
  combo->setCurrentIndex(1);
  return combo;
}

QGroupBox* Section(const QString& title, QVBoxLayout** body, QWidget* parent) {
  auto* box = new QGroupBox(title, parent);
  auto* layout = new QVBoxLayout(box);
  layout->setContentsMargins(10, 10, 10, 10);
  layout->setSpacing(6);
  *body = layout;
  return box;
}

}  // namespace

DiagPage::DiagPage(QWidget* parent) : QWidget(parent) {}

void DiagPage::Emit(const QString& cmd, const QVariantMap& params) {
  emit commandRequested(cmd, params);
}

// ===== 连接与 ICE =====

ConnectionPage::ConnectionPage(QWidget* parent) : DiagPage(parent) {
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(12, 12, 12, 12);
  layout->setSpacing(10);

  auto* grid = new QGridLayout();
  grid->setHorizontalSpacing(10);

  auto* session = new QGroupBox(QStringLiteral("会话"), this);
  auto* session_form = new QFormLayout(session);
  signed_in_ = Value(QStringLiteral("diagSignedIn"));
  my_id_ = Value(QStringLiteral("diagMyId"));
  name_ = Value(QStringLiteral("diagName"));
  peer_id_ = Value(QStringLiteral("diagPeerId"));
  call_state_ = Value(QStringLiteral("diagCallState"));
  dc_state_ = Value(QStringLiteral("diagDcState"));
  session_form->addRow(Caption(QStringLiteral("登录")), signed_in_);
  session_form->addRow(Caption(QStringLiteral("id")), my_id_);
  session_form->addRow(Caption(QStringLiteral("名字")), name_);
  session_form->addRow(Caption(QStringLiteral("对端")), peer_id_);
  session_form->addRow(Caption(QStringLiteral("通话")), call_state_);
  session_form->addRow(Caption(QStringLiteral("数据通道")), dc_state_);
  grid->addWidget(session, 0, 0);

  auto* ice = new QGroupBox(QStringLiteral("ICE"), this);
  auto* ice_form = new QFormLayout(ice);
  ice_mode_ = Value(QStringLiteral("diagIceMode"));
  ice_stun_ = Value(QStringLiteral("diagIceStun"));
  ice_turn_ = Value(QStringLiteral("diagIceTurn"));
  ice_user_ = Value(QStringLiteral("diagIceUser"));
  ice_form->addRow(Caption(QStringLiteral("模式")), ice_mode_);
  ice_form->addRow(Caption(QStringLiteral("STUN")), ice_stun_);
  ice_form->addRow(Caption(QStringLiteral("TURN")), ice_turn_);
  ice_form->addRow(Caption(QStringLiteral("TURN 用户")), ice_user_);
  grid->addWidget(ice, 0, 1);
  grid->setColumnStretch(0, 1);
  grid->setColumnStretch(1, 1);
  layout->addLayout(grid);

  auto* refresh = new QPushButton(QStringLiteral("刷新"), this);
  refresh->setObjectName(QStringLiteral("diagRefreshConn"));
  layout->addWidget(refresh, 0, Qt::AlignLeft);
  layout->addStretch(1);
  connect(refresh, &QPushButton::clicked, this, [this] {
    Emit(QStringLiteral("peer_connection_status"));
    Emit(QStringLiteral("get_ice_config"));
  });
}

void ConnectionPage::applyState(const AppStateData& state) {
  signed_in_->setText(state.signedIn ? QStringLiteral("是")
                                     : QStringLiteral("否"));
  my_id_->setText(QString::number(state.myId));
  name_->setText(state.name.isEmpty() ? QStringLiteral("–") : state.name);
  peer_id_->setText(QString::number(state.peerId));
  call_state_->setText(state.inCall ? QStringLiteral("通话中")
                                    : QStringLiteral("空闲"));
  dc_state_->setText(state.dcOpen ? QStringLiteral("open")
                                  : QStringLiteral("–"));
  ice_mode_->setText(state.iceMode.isEmpty() ? QStringLiteral("–")
                                             : state.iceMode);
  ice_stun_->setText(state.iceStun.isEmpty() ? QStringLiteral("–")
                                             : state.iceStun);
  ice_turn_->setText(state.iceTurn.isEmpty() ? QStringLiteral("–")
                                             : state.iceTurn);
  ice_user_->setText(state.iceTurnUser.isEmpty() ? QStringLiteral("–")
                                                 : state.iceTurnUser);
}

// ===== 连接统计 =====

ConnStatsPage::ConnStatsPage(QWidget* parent) : DiagPage(parent) {
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(12, 12, 12, 12);
  layout->setSpacing(10);
  QVBoxLayout* body = nullptr;
  auto* box = Section(QStringLiteral("候选对 / 传输 / RTP"), &body, this);
  info_ = new QLabel(this);
  info_->setObjectName(QStringLiteral("diagStatsInfo"));
  info_->setWordWrap(true);
  info_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  info_->setStyleSheet("QLabel { color:#C9D1D9; }");
  body->addWidget(info_);
  auto* collect = new QPushButton(QStringLiteral("采集一次"), this);
  collect->setObjectName(QStringLiteral("diagCollectStats"));
  body->addWidget(collect, 0, Qt::AlignLeft);
  layout->addWidget(box);
  layout->addStretch(1);
  connect(collect, &QPushButton::clicked, this,
          [this] { Emit(QStringLiteral("get_stats")); });
}

void ConnStatsPage::applyState(const AppStateData& state) {
  info_->setText(FormatConnectionStats(state.connStats));
}

// ===== 视频 =====

VideoDiagPage::VideoDiagPage(StatsController* controller, QWidget* parent)
    : DiagPage(parent), controller_(controller) {
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(12, 12, 12, 12);
  layout->setSpacing(10);

  // 顶部固定动作区：快照 + 周期开关/间隔 + 状态。
  auto* actions = new QHBoxLayout();
  collect_ = new QPushButton(QStringLiteral("采集一次"), this);
  collect_->setObjectName(QStringLiteral("diagVideoCollect"));
  stats_toggle_ = new QCheckBox(QStringLiteral("周期统计"), this);
  stats_toggle_->setObjectName(QStringLiteral("diagVideoStatsToggle"));
  interval_ = MakeIntervalCombo(this, QStringLiteral("diagVideoStatsInterval"));
  status_ = new QLabel(QStringLiteral("周期统计：未开启"), this);
  status_->setObjectName(QStringLiteral("diagVideoStatsStatus"));
  status_->setStyleSheet("QLabel { color:#8B98A5; }");
  actions->addWidget(collect_);
  actions->addWidget(stats_toggle_);
  actions->addWidget(interval_);
  actions->addWidget(status_, 1);
  layout->addLayout(actions);

  QVBoxLayout* params_body = nullptr;
  auto* params_box = Section(QStringLiteral("参数"), &params_body, this);
  auto* params_form = new QFormLayout();
  device_ = Value(QStringLiteral("diagVideoDevice"));
  capture_ = Value(QStringLiteral("diagVideoCapture"));
  encode_ = Value(QStringLiteral("diagVideoEncode"));
  params_form->addRow(Caption(QStringLiteral("设备")), device_);
  params_form->addRow(Caption(QStringLiteral("采集")), capture_);
  params_form->addRow(Caption(QStringLiteral("编码")), encode_);
  params_body->addLayout(params_form);
  layout->addWidget(params_box);

  QVBoxLayout* render_body = nullptr;
  auto* render_box = Section(QStringLiteral("渲染通道"), &render_body, this);
  render_info_ = new QLabel(QStringLiteral("未接入"), this);
  render_info_->setObjectName(QStringLiteral("diagRenderInfo"));
  render_info_->setWordWrap(true);
  render_info_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  render_info_->setStyleSheet("QLabel { color:#C9D1D9; }");
  render_refresh_ = new QPushButton(QStringLiteral("刷新通道"), this);
  render_refresh_->setObjectName(QStringLiteral("diagRenderRefresh"));
  render_body->addWidget(render_info_);
  render_body->addWidget(render_refresh_, 0, Qt::AlignLeft);
  layout->addWidget(render_box);

  QVBoxLayout* snap_body = nullptr;
  auto* snap_box = Section(QStringLiteral("性能快照（get_stats）"), &snap_body,
                           this);
  snapshot_at_ = new QLabel(QStringLiteral("未采集"), this);
  snapshot_at_->setObjectName(QStringLiteral("diagSnapshotAt"));
  snapshot_at_->setStyleSheet("QLabel { color:#8B98A5; font-size:12px; }");
  snap_body->addWidget(snapshot_at_);
  auto add_snapshot = [this, snap_body](const QString& caption, QLabel** out,
                                        const QString& object_name) {
    auto* label = Caption(caption);
    label->setStyleSheet("QLabel { color:#8B98A5; font-size:12px;"
                         " margin-top:4px; }");
    auto* value = new QLabel(QStringLiteral("–"), this);
    value->setObjectName(object_name);
    value->setWordWrap(true);
    value->setTextInteractionFlags(Qt::TextSelectableByMouse);
    value->setStyleSheet("QLabel { color:#C9D1D9; }");
    snap_body->addWidget(label);
    snap_body->addWidget(value);
    *out = value;
  };
  add_snapshot(QStringLiteral("本机接收（inbound）"), &snapshot_in_,
               QStringLiteral("diagSnapshotIn"));
  add_snapshot(QStringLiteral("本机发送（outbound）"), &snapshot_out_,
               QStringLiteral("diagSnapshotOut"));
  add_snapshot(QStringLiteral("远端反馈（RTCP）"), &snapshot_remote_,
               QStringLiteral("diagSnapshotRemote"));
  layout->insertWidget(1, snap_box);

  QVBoxLayout* metrics_body = nullptr;
  auto* metrics_box =
      Section(QStringLiteral("实时指标（周期统计）"), &metrics_body, this);
  auto* metrics = new QGridLayout();
  metrics->setSpacing(6);
  const struct {
    const char* caption;
    const char* object_name;
    QLabel** target;
  } tiles[] = {
      {"fps", "diagVideoFps", &fps_},
      {"码率", "diagVideoBitrate", &bitrate_},
      {"丢包", "diagVideoLoss", &loss_},
      {"RTT", "diagVideoRtt", &rtt_},
      {"jitter", "diagVideoJitter", &jitter_},
      {"质量限制", "diagVideoLimitation", &limitation_},
      {"编码帧", "diagVideoFrames", &frames_},
      {"关键帧", "diagVideoKeyframes", &keyframes_},
      {"PLI", "diagVideoPli", &pli_},
      {"NACK", "diagVideoNack", &nack_},
      {"可用出向", "diagVideoAvail", &avail_},
  };
  int index = 0;
  for (const auto& tile : tiles) {
    metrics->addWidget(
        MakeTile(QString::fromUtf8(tile.caption), tile.target,
                 QString::fromLatin1(tile.object_name)),
        index / 4, index % 4);
    ++index;
  }
  metrics_body->addLayout(metrics);
  layout->addWidget(metrics_box);

  QVBoxLayout* trend_body = nullptr;
  auto* trend_box = Section(QStringLiteral("60s 趋势"), &trend_body, this);
  trend_body->addWidget(MakeSparkRow(QStringLiteral("fps"), &fps_spark_, this));
  trend_body->addWidget(
      MakeSparkRow(QStringLiteral("码率"), &bitrate_spark_, this));
  trend_body->addWidget(
      MakeSparkRow(QStringLiteral("丢包"), &loss_spark_, this));
  layout->addWidget(trend_box);

  auto* quick = new QHBoxLayout();
  keyframe_ = new QPushButton(QStringLiteral("强制关键帧"), this);
  keyframe_->setObjectName(QStringLiteral("diagKeyframe"));
  keyframe_info_ = new QLabel(QStringLiteral("关键帧：未请求"), this);
  keyframe_info_->setObjectName(QStringLiteral("diagKeyframeInfo"));
  keyframe_info_->setStyleSheet("QLabel { color:#8B98A5; font-size:12px; }");
  auto* refresh = new QPushButton(QStringLiteral("刷新参数"), this);
  refresh->setObjectName(QStringLiteral("diagRefreshVideo"));
  quick->addWidget(keyframe_);
  quick->addWidget(keyframe_info_);
  quick->addWidget(refresh);
  quick->addStretch(1);
  layout->addLayout(quick);
  layout->addStretch(1);

  connect(collect_, &QPushButton::clicked, this,
          [this] { Emit(QStringLiteral("get_stats")); });
  connect(render_refresh_, &QPushButton::clicked, this, [this] {
    Emit(QStringLiteral("get_video_render"),
         {{"channel", QStringLiteral("remote")}});
    Emit(QStringLiteral("get_video_render"),
         {{"channel", QStringLiteral("local")}});
  });
  connect(keyframe_, &QPushButton::clicked, this,
          [this] { Emit(QStringLiteral("request_keyframe")); });
  connect(refresh, &QPushButton::clicked, this, [this] {
    Emit(QStringLiteral("get_video_status"));
    Emit(QStringLiteral("get_video_devices"));
  });
  connect(stats_toggle_, &QCheckBox::toggled, this, [this](bool on) {
    if (controller_ == nullptr) return;
    controller_->setVideoContinuous(on, interval_->currentData().toInt());
  });
  connect(interval_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
          [this](int) {
            if (controller_ == nullptr || !controller_->videoContinuous()) {
              return;
            }
            controller_->setVideoContinuous(true,
                                            interval_->currentData().toInt());
          });
  if (controller_ != nullptr) {
    connect(controller_, &StatsController::changed, this,
            &VideoDiagPage::UpdateStatsStatus);
  }
  UpdateStatsStatus();
}

void VideoDiagPage::UpdateStatsStatus() {
  if (controller_ == nullptr) {
    status_->setText(QStringLiteral("周期统计状态未知"));
    return;
  }
  const bool on = controller_->videoContinuous();
  {
    QSignalBlocker blocker(stats_toggle_);
    stats_toggle_->setChecked(on);
  }
  const int interval_index = interval_->findData(controller_->videoIntervalMs());
  if (interval_index >= 0) {
    QSignalBlocker blocker(interval_);
    interval_->setCurrentIndex(interval_index);
  }
  if (!on) {
    status_->setText(QStringLiteral("周期统计：未开启"));
    return;
  }
  if (controller_->videoFresh()) {
    status_->setText(QStringLiteral("收集中 · 最后样本 %1")
                         .arg(FormatAge(controller_->videoAgeMs())));
    return;
  }
  if (!in_call_) {
    status_->setText(QStringLiteral("等待通话中"));
    return;
  }
  if (!video_enabled_) {
    status_->setText(QStringLiteral("等待视频开启"));
    return;
  }
  status_->setText(controller_->videoAgeMs() < 0 ? QStringLiteral("等待首个样本")
                                                 : QStringLiteral("样本过期"));
}

void VideoDiagPage::applyState(const AppStateData& state) {
  in_call_ = state.inCall;
  video_enabled_ = state.videoEnabled;

  device_->setText(state.videoDeviceId.isEmpty() ? QStringLiteral("–")
                                                 : state.videoDeviceId);
  capture_->setText(
      state.captureWidth > 0
          ? QStringLiteral("%1×%2@%3 %4")
                .arg(state.captureWidth)
                .arg(state.captureHeight)
                .arg(state.captureFps)
                .arg(state.captureFormat)
          : QStringLiteral("–"));
  encode_->setText(
      state.encodeWidth > 0
          ? QStringLiteral("%1×%2@%3 · %4 kbps · %5")
                .arg(state.encodeWidth)
                .arg(state.encodeHeight)
                .arg(state.encodeFps)
                .arg(state.bitrateKbps)
                .arg(state.degradation)
          : QStringLiteral("–"));

  snapshot_at_->setText(FormatSnapshotAt(state.statsSnapshotAtMs));
  snapshot_in_->setText(FormatVideoInbound(state.videoInbound));
  snapshot_out_->setText(FormatVideoOutbound(state.videoOutbound));
  snapshot_remote_->setText(FormatRemoteInbound(state.videoRemote));

  auto render_line = [](const QString& label, const RenderInfo& info) {
    if (!info.present) return QStringLiteral("%1：未接入").arg(label);
    return QStringLiteral("%1：%2 · %3 · %4×%5 · %6 槽 · %7")
        .arg(label, info.name, info.format)
        .arg(info.width)
        .arg(info.height)
        .arg(info.slotCount)
        .arg(info.ready ? QStringLiteral("ready") : QStringLiteral("stopped"));
  };
  render_info_->setText(render_line(QStringLiteral("远端"), state.remoteRender) +
                        QLatin1Char('\n') +
                        render_line(QStringLiteral("本地"),
                                    state.localRender));
  keyframe_info_->setText(state.keyframeResult.isEmpty()
                              ? QStringLiteral("关键帧：未请求")
                              : QStringLiteral("关键帧：%1")
                                    .arg(state.keyframeResult));

  const VideoStatsData& stats = state.videoStats;
  const bool live = controller_ != nullptr
                        ? controller_->videoFresh()
                        : state.videoStatsSeq > 0;
  fps_->setText(live ? QString::number(stats.fps) : QStringLiteral("–"));
  bitrate_->setText(live ? ShortBitrate(stats.targetBitrateBps)
                         : QStringLiteral("–"));
  loss_->setText(live ? QString::number(stats.packetsLost)
                      : QStringLiteral("–"));
  rtt_->setText(live ? QStringLiteral("%1 ms").arg(stats.rttMs)
                     : QStringLiteral("–"));
  jitter_->setText(live ? QStringLiteral("%1 ms").arg(stats.jitterMs)
                        : QStringLiteral("–"));
  limitation_->setText(
      live ? (stats.qualityLimitation.isEmpty() ? QStringLiteral("none")
                                                : stats.qualityLimitation)
           : QStringLiteral("–"));
  frames_->setText(live ? QString::number(stats.framesEncoded)
                        : QStringLiteral("–"));
  keyframes_->setText(live ? QString::number(stats.keyFramesEncoded)
                           : QStringLiteral("–"));
  pli_->setText(live ? QString::number(stats.pliCount) : QStringLiteral("–"));
  nack_->setText(live ? QString::number(stats.nackCount) : QStringLiteral("–"));
  avail_->setText(live ? ShortBitrate(stats.availableOutgoingBps)
                       : QStringLiteral("–"));

  if (state.videoStatsSeq != last_seq_) {
    last_seq_ = state.videoStatsSeq;
    fps_spark_->push(stats.fps);
    bitrate_spark_->push(stats.targetBitrateBps / 1000.0);
    loss_spark_->push(stats.packetsLost);
  }
  UpdateStatsStatus();
}

// ===== 音频 =====

AudioDiagPage::AudioDiagPage(StatsController* controller, QWidget* parent)
    : DiagPage(parent), controller_(controller) {
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(12, 12, 12, 12);
  layout->setSpacing(10);

  auto* actions = new QHBoxLayout();
  collect_ = new QPushButton(QStringLiteral("采集一次"), this);
  collect_->setObjectName(QStringLiteral("diagAudioCollect"));
  stats_toggle_ = new QCheckBox(QStringLiteral("周期统计"), this);
  stats_toggle_->setObjectName(QStringLiteral("diagAudioStatsToggle"));
  interval_ = MakeIntervalCombo(this, QStringLiteral("diagAudioStatsInterval"));
  status_ = new QLabel(QStringLiteral("周期统计：未开启"), this);
  status_->setObjectName(QStringLiteral("diagAudioStatsStatus"));
  status_->setStyleSheet("QLabel { color:#8B98A5; }");
  actions->addWidget(collect_);
  actions->addWidget(stats_toggle_);
  actions->addWidget(interval_);
  actions->addWidget(status_, 1);
  layout->addLayout(actions);

  QVBoxLayout* params_body = nullptr;
  auto* params_box = Section(QStringLiteral("参数"), &params_body, this);
  auto* params_form = new QFormLayout();
  input_ = Value(QStringLiteral("diagAudioInput"));
  output_ = Value(QStringLiteral("diagAudioOutput"));
  speaker_ = Value(QStringLiteral("diagAudioSpeaker"));
  volume_ = Value(QStringLiteral("diagAudioVolume"));
  apm_ = Value(QStringLiteral("diagAudioApm"));
  params_form->addRow(Caption(QStringLiteral("录音")), input_);
  params_form->addRow(Caption(QStringLiteral("播放")), output_);
  params_form->addRow(Caption(QStringLiteral("扬声器")), speaker_);
  params_form->addRow(Caption(QStringLiteral("音量")), volume_);
  params_form->addRow(Caption(QStringLiteral("AEC / NS / AGC")), apm_);
  params_body->addLayout(params_form);
  layout->addWidget(params_box);

  QVBoxLayout* snap_body = nullptr;
  auto* snap_box = Section(QStringLiteral("性能快照（get_stats）"), &snap_body,
                           this);
  snapshot_at_ = new QLabel(QStringLiteral("未采集"), this);
  snapshot_at_->setObjectName(QStringLiteral("diagAudioSnapshotAt"));
  snapshot_at_->setStyleSheet("QLabel { color:#8B98A5; font-size:12px; }");
  snap_body->addWidget(snapshot_at_);
  auto add_snapshot = [this, snap_body](const QString& caption, QLabel** out,
                                        const QString& object_name) {
    auto* label = Caption(caption);
    label->setStyleSheet("QLabel { color:#8B98A5; font-size:12px;"
                         " margin-top:4px; }");
    auto* value = new QLabel(QStringLiteral("–"), this);
    value->setObjectName(object_name);
    value->setWordWrap(true);
    value->setTextInteractionFlags(Qt::TextSelectableByMouse);
    value->setStyleSheet("QLabel { color:#C9D1D9; }");
    snap_body->addWidget(label);
    snap_body->addWidget(value);
    *out = value;
  };
  add_snapshot(QStringLiteral("本机接收（inbound）"), &snapshot_in_,
               QStringLiteral("diagAudioSnapshotIn"));
  add_snapshot(QStringLiteral("本机发送（outbound）"), &snapshot_out_,
               QStringLiteral("diagAudioSnapshotOut"));
  add_snapshot(QStringLiteral("远端反馈（RTCP）"), &snapshot_remote_,
               QStringLiteral("diagAudioSnapshotRemote"));
  layout->insertWidget(1, snap_box);

  QVBoxLayout* metrics_body = nullptr;
  auto* metrics_box =
      Section(QStringLiteral("实时指标（周期统计）"), &metrics_body, this);
  auto* metrics = new QGridLayout();
  metrics->setSpacing(6);
  const struct {
    const char* caption;
    const char* object_name;
    QLabel** target;
  } tiles[] = {
      {"level", "diagAudioLevel", &level_},
      {"收丢包", "diagAudioRecvLost", &recv_lost_},
      {"jitter", "diagAudioJitter", &jitter_},
      {"发送码率", "diagAudioSendBitrate", &send_bitrate_},
      {"远端 RTT", "diagAudioRemoteRtt", &remote_rtt_},
      {"远端丢包率", "diagAudioRemoteLoss", &remote_loss_},
      {"残余回声", "diagAudioEcho", &echo_},
      {"ERL", "diagAudioErl", &erl_},
      {"APM 延迟", "diagAudioApmDelay", &apm_delay_},
      {"playout", "diagAudioPlayout", &playout_},
      {"underrun", "diagAudioUnderruns", &underruns_},
      {"playout 延迟", "diagAudioPlayoutDelay", &playout_delay_},
      {"输出设备", "diagAudioPlayoutDevice", &playout_device_},
  };
  int index = 0;
  for (const auto& tile : tiles) {
    metrics->addWidget(
        MakeTile(QString::fromUtf8(tile.caption), tile.target,
                 QString::fromLatin1(tile.object_name)),
        index / 4, index % 4);
    ++index;
  }
  metrics_body->addLayout(metrics);
  layout->addWidget(metrics_box);

  QVBoxLayout* trend_body = nullptr;
  auto* trend_box = Section(QStringLiteral("60s 趋势"), &trend_body, this);
  trend_body->addWidget(
      MakeSparkRow(QStringLiteral("level"), &level_spark_, this));
  trend_body->addWidget(
      MakeSparkRow(QStringLiteral("jitter"), &jitter_spark_, this));
  layout->addWidget(trend_box);

  auto* refresh = new QPushButton(QStringLiteral("刷新参数与设备"), this);
  refresh->setObjectName(QStringLiteral("diagRefreshAudio"));
  layout->addWidget(refresh, 0, Qt::AlignLeft);
  layout->addStretch(1);

  connect(collect_, &QPushButton::clicked, this,
          [this] { Emit(QStringLiteral("get_stats")); });
  connect(refresh, &QPushButton::clicked, this, [this] {
    Emit(QStringLiteral("get_audio_status"));
    Emit(QStringLiteral("get_audio_config"));
    Emit(QStringLiteral("get_audio_devices"));
    Emit(QStringLiteral("get_audio_output_devices"));
  });
  connect(stats_toggle_, &QCheckBox::toggled, this, [this](bool on) {
    if (controller_ == nullptr) return;
    controller_->setAudioContinuous(on, interval_->currentData().toInt());
  });
  connect(interval_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
          [this](int) {
            if (controller_ == nullptr || !controller_->audioContinuous()) {
              return;
            }
            controller_->setAudioContinuous(true,
                                            interval_->currentData().toInt());
          });
  if (controller_ != nullptr) {
    connect(controller_, &StatsController::changed, this,
            &AudioDiagPage::UpdateStatsStatus);
  }
  UpdateStatsStatus();
}

void AudioDiagPage::UpdateStatsStatus() {
  if (controller_ == nullptr) {
    status_->setText(QStringLiteral("周期统计状态未知"));
    return;
  }
  const bool on = controller_->audioContinuous();
  {
    QSignalBlocker blocker(stats_toggle_);
    stats_toggle_->setChecked(on);
  }
  const int interval_index = interval_->findData(controller_->audioIntervalMs());
  if (interval_index >= 0) {
    QSignalBlocker blocker(interval_);
    interval_->setCurrentIndex(interval_index);
  }
  if (!on) {
    status_->setText(QStringLiteral("周期统计：未开启"));
    return;
  }
  if (controller_->audioFresh()) {
    status_->setText(QStringLiteral("收集中 · 最后样本 %1")
                         .arg(FormatAge(controller_->audioAgeMs())));
    return;
  }
  if (!in_call_) {
    status_->setText(QStringLiteral("等待通话中"));
    return;
  }
  status_->setText(controller_->audioAgeMs() < 0 ? QStringLiteral("等待首个样本")
                                                 : QStringLiteral("样本过期"));
}

void AudioDiagPage::applyState(const AppStateData& state) {
  in_call_ = state.inCall;

  input_->setText(state.audioInId.isEmpty() ? QStringLiteral("系统默认")
                                            : state.audioInId);
  output_->setText(state.audioOutId.isEmpty() ? QStringLiteral("系统默认")
                                              : state.audioOutId);
  speaker_->setText(!state.speakerEnabled
                        ? QStringLiteral("off")
                        : state.speakerMuted ? QStringLiteral("静音")
                                             : QStringLiteral("on"));
  volume_->setText(QString::number(state.speakerVolume));
  apm_->setText(QStringLiteral("%1 / %2 / %3")
                    .arg(state.aec ? 1 : 0)
                    .arg(state.ns ? 1 : 0)
                    .arg(state.agc ? 1 : 0));

  snapshot_at_->setText(FormatSnapshotAt(state.statsSnapshotAtMs));
  snapshot_in_->setText(FormatAudioInbound(state.audioInbound));
  snapshot_out_->setText(FormatAudioOutbound(state.audioOutbound));
  snapshot_remote_->setText(FormatRemoteInbound(state.audioRemote));

  const AudioStatsData& stats = state.audioStats;
  const bool live = controller_ != nullptr
                        ? controller_->audioFresh()
                        : state.audioStatsSeq > 0;
  auto value = [live](const QString& text) {
    return live ? text : QStringLiteral("–");
  };
  level_->setText(value(QString::number(stats.recvLevel, 'f', 2)));
  recv_lost_->setText(value(QString::number(stats.recvLost)));
  jitter_->setText(value(QStringLiteral("%1 ms").arg(stats.recvJitterMs)));
  send_bitrate_->setText(value(ShortBitrate(stats.sendTargetBitrate)));
  remote_rtt_->setText(value(QStringLiteral("%1 ms").arg(stats.remoteRttMs)));
  remote_loss_->setText(
      value(QString::number(stats.remoteFractionLost, 'f', 3)));
  echo_->setText(value(QString::number(stats.residualEchoLikelihood, 'f', 3)));
  erl_->setText(
      value(QStringLiteral("%1 dB").arg(stats.echoReturnLossDb, 0, 'f', 1)));
  apm_delay_->setText(
      value(QStringLiteral("%1 ms").arg(stats.apmDelayMedianMs, 0, 'f', 1)));
  playout_->setText(value(stats.playoutPlaying ? QStringLiteral("playing")
                                               : QStringLiteral("stopped")));
  underruns_->setText(value(QString::number(stats.playoutUnderruns)));
  playout_delay_->setText(
      value(QStringLiteral("%1 ms").arg(stats.playoutDelayMs)));
  playout_device_->setText(
      value(stats.playoutDevice.isEmpty() ? QStringLiteral("–")
                                          : stats.playoutDevice));

  if (state.audioStatsSeq != last_seq_) {
    last_seq_ = state.audioStatsSeq;
    level_spark_->push(stats.recvLevel);
    jitter_spark_->push(stats.recvJitterMs);
  }
  UpdateStatsStatus();
}

// ===== 设备 =====

DevicesPage::DevicesPage(QWidget* parent) : DiagPage(parent) {
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(12, 12, 12, 12);
  layout->setSpacing(10);

  auto make_table = [this, layout](const QString& title,
                                   const QStringList& headers,
                                   const QString& object_name) {
    QVBoxLayout* body = nullptr;
    auto* box = Section(title, &body, this);
    auto* table = new QTableWidget(0, headers.size(), box);
    table->setObjectName(object_name);
    table->setHorizontalHeaderLabels(headers);
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setAlternatingRowColors(true);
    body->addWidget(table);
    layout->addWidget(box, 1);
    return table;
  };
  video_table_ = make_table(
      QStringLiteral("视频设备"),
      {QStringLiteral("名称"), QStringLiteral("ID"), QStringLiteral("类型")},
      QStringLiteral("diagVideoTable"));
  capabilities_table_ = make_table(
      QStringLiteral("视频能力（当前设备）"),
      {QStringLiteral("格式"), QStringLiteral("分辨率"), QStringLiteral("帧率"),
       QStringLiteral("可选")},
      QStringLiteral("diagCapabilitiesTable"));
  audio_in_table_ = make_table(
      QStringLiteral("音频输入"),
      {QStringLiteral("名称"), QStringLiteral("ID"), QStringLiteral("可用")},
      QStringLiteral("diagAudioInTable"));
  audio_out_table_ = make_table(
      QStringLiteral("音频输出"),
      {QStringLiteral("名称"), QStringLiteral("ID"), QStringLiteral("可用"),
       QStringLiteral("默认")},
      QStringLiteral("diagAudioOutTable"));
}

void DevicesPage::applyState(const AppStateData& state) {
  QString video_sig;
  for (const auto& dev : state.videoDevices) video_sig += dev.id + '|';
  if (video_sig != video_signature_) {
    video_signature_ = video_sig;
    video_table_->setRowCount(state.videoDevices.size());
    for (int row = 0; row < state.videoDevices.size(); ++row) {
      const auto& dev = state.videoDevices.at(row);
      video_table_->setItem(row, 0, new QTableWidgetItem(dev.name));
      auto* id_item = new QTableWidgetItem(dev.id);
      id_item->setToolTip(DeviceLabel(dev.name, dev.id));
      video_table_->setItem(row, 1, id_item);
      video_table_->setItem(row, 2,
                            new QTableWidgetItem(dev.synthetic
                                                     ? QStringLiteral("合成")
                                                     : QStringLiteral("真实")));
    }
  }

  QString caps_sig = state.capabilitiesDeviceId;
  for (const auto& entry : state.capabilities) {
    caps_sig += QStringLiteral("%1|%2x%3@%4|%5;")
                    .arg(entry.format)
                    .arg(entry.width)
                    .arg(entry.height)
                    .arg(entry.fps)
                    .arg(entry.selectable ? 1 : 0);
  }
  if (caps_sig != capabilities_signature_) {
    capabilities_signature_ = caps_sig;
    capabilities_table_->setRowCount(state.capabilities.size());
    for (int row = 0; row < state.capabilities.size(); ++row) {
      const auto& entry = state.capabilities.at(row);
      capabilities_table_->setItem(row, 0,
                                   new QTableWidgetItem(entry.format));
      capabilities_table_->setItem(
          row, 1,
          new QTableWidgetItem(QStringLiteral("%1×%2")
                                   .arg(entry.width)
                                   .arg(entry.height)));
      capabilities_table_->setItem(row, 2,
                                   new QTableWidgetItem(QString::number(entry.fps)));
      capabilities_table_->setItem(
          row, 3,
          new QTableWidgetItem(entry.selectable ? QStringLiteral("是")
                                                : QStringLiteral("否")));
    }
  }

  QString audio_sig;
  for (const auto& dev : state.audioInDevices) audio_sig += dev.id + ',';
  audio_sig += ';';
  for (const auto& dev : state.audioOutDevices) audio_sig += dev.id + ',';
  if (audio_sig != audio_signature_) {
    audio_signature_ = audio_sig;
    audio_in_table_->setRowCount(state.audioInDevices.size());
    for (int row = 0; row < state.audioInDevices.size(); ++row) {
      const auto& dev = state.audioInDevices.at(row);
      audio_in_table_->setItem(row, 0, new QTableWidgetItem(dev.name));
      audio_in_table_->setItem(row, 1, new QTableWidgetItem(dev.id));
      audio_in_table_->setItem(
          row, 2,
          new QTableWidgetItem(AvailabilityLabel(dev)));
    }
    audio_out_table_->setRowCount(state.audioOutDevices.size());
    for (int row = 0; row < state.audioOutDevices.size(); ++row) {
      const auto& dev = state.audioOutDevices.at(row);
      audio_out_table_->setItem(row, 0, new QTableWidgetItem(dev.name));
      audio_out_table_->setItem(row, 1, new QTableWidgetItem(dev.id));
      audio_out_table_->setItem(
          row, 2,
          new QTableWidgetItem(AvailabilityLabel(dev)));
      audio_out_table_->setItem(
          row, 3,
          new QTableWidgetItem(dev.isDefault ? QStringLiteral("是")
                                             : QString()));
    }
  }
}

// ===== 原始数据 =====

RawJsonPage::RawJsonPage(QWidget* parent) : DiagPage(parent) {
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(12, 12, 12, 12);
  layout->setSpacing(10);

  auto* tabs = new QTabWidget(this);
  conn_stats_ = new QTextEdit(tabs);
  conn_stats_->setObjectName(QStringLiteral("diagConnJson"));
  conn_stats_->setReadOnly(true);
  audio_config_ = new QTextEdit(tabs);
  audio_config_->setObjectName(QStringLiteral("diagAudioConfigJson"));
  audio_config_->setReadOnly(true);
  capabilities_ = new QTextEdit(tabs);
  capabilities_->setObjectName(QStringLiteral("diagCapabilitiesJson"));
  capabilities_->setReadOnly(true);
  snapshot_ = new QTextEdit(tabs);
  snapshot_->setObjectName(QStringLiteral("diagSnapshotJson"));
  snapshot_->setReadOnly(true);
  tabs->addTab(conn_stats_, QStringLiteral("连接统计"));
  tabs->addTab(audio_config_, QStringLiteral("音频配置"));
  tabs->addTab(capabilities_, QStringLiteral("视频能力"));
  tabs->addTab(snapshot_, QStringLiteral("状态快照"));
  layout->addWidget(tabs, 1);

  auto* copy = new QPushButton(QStringLiteral("复制当前 JSON"), this);
  copy->setObjectName(QStringLiteral("diagCopyJson"));
  layout->addWidget(copy, 0, Qt::AlignLeft);
  connect(copy, &QPushButton::clicked, this, [tabs] {
    auto* edit = qobject_cast<QTextEdit*>(tabs->currentWidget());
    if (edit != nullptr) {
      QGuiApplication::clipboard()->setText(edit->toPlainText());
    }
  });
}

void RawJsonPage::applyState(const AppStateData& state) {
  const QString conn = JsonText(state.connStats);
  if (conn != conn_text_) {
    conn_text_ = conn;
    conn_stats_->setPlainText(conn);
  }
  const QString audio = JsonText(state.audioConfigJson);
  if (audio != audio_text_) {
    audio_text_ = audio;
    audio_config_->setPlainText(audio);
  }
  const QString caps = JsonText(state.capabilitiesJson);
  if (caps != caps_text_) {
    caps_text_ = caps;
    capabilities_->setPlainText(caps);
  }
}

void RawJsonPage::setSnapshot(const QJsonObject& snapshot) {
  const QString text = JsonText(snapshot);
  if (text != snapshot_text_) {
    snapshot_text_ = text;
    snapshot_->setPlainText(text);
  }
}
