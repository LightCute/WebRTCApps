#include "diagnostics_pages.h"

#include <QComboBox>
#include <QDateTime>
#include <QFormLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

#include "device_label.h"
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
  label->setWordWrap(true);
  label->setStyleSheet("QLabel { color:#E6EDF3; font-size:13px; }");
  return label;
}

QGroupBox* Section(const QString& title, QVBoxLayout** body, QWidget* parent) {
  auto* box = new QGroupBox(title, parent);
  auto* layout = new QVBoxLayout(box);
  layout->setContentsMargins(10, 10, 10, 10);
  layout->setSpacing(6);
  *body = layout;
  return box;
}

QTableWidget* MakeTable(const QStringList& headers, const QString& object_name,
                        QWidget* parent) {
  auto* table = new QTableWidget(parent);
  table->setObjectName(object_name);
  table->setColumnCount(headers.size());
  table->setHorizontalHeaderLabels(headers);
  table->horizontalHeader()->setStretchLastSection(true);
  table->verticalHeader()->setVisible(false);
  table->setEditTriggers(QAbstractItemView::NoEditTriggers);
  table->setSelectionMode(QAbstractItemView::SingleSelection);
  table->setMinimumHeight(110);
  return table;
}

void SetCell(QTableWidget* table, int row, int column, const QString& text) {
  auto* item = table->item(row, column);
  if (item == nullptr) {
    item = new QTableWidgetItem();
    table->setItem(row, column, item);
  }
  item->setText(text);
}

void FillRows(QTableWidget* table,
              const QVector<QStringList>& rows) {
  table->setRowCount(rows.size());
  for (int row = 0; row < rows.size(); ++row) {
    for (int column = 0; column < rows[row].size(); ++column) {
      SetCell(table, row, column, rows[row].at(column));
    }
  }
}

QComboBox* MakeIntervalCombo(QWidget* parent, const QString& object_name) {
  auto* combo = new QComboBox(parent);
  combo->setObjectName(object_name);
  combo->addItem(QStringLiteral("0.5s"), 500);
  combo->addItem(QStringLiteral("1s"), 1000);
  combo->addItem(QStringLiteral("2s"), 2000);
  combo->addItem(QStringLiteral("5s"), 5000);
  combo->addItem(QStringLiteral("10s"), 10000);
  combo->setCurrentIndex(1);
  return combo;
}

QString YesNo(bool value) {
  return value ? QStringLiteral("是") : QStringLiteral("否");
}

QString DashText(const QString& text) {
  return text.isEmpty() ? QStringLiteral("–") : text;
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

QString FormatBitrate(int bps) {
  if (bps <= 0) return QStringLiteral("–");
  if (bps >= 1000000) {
    return QStringLiteral("%1 Mbps").arg(bps / 1000000.0, 0, 'f', 1);
  }
  return QStringLiteral("%1 kbps").arg(bps / 1000);
}

QString FormatShortBitrate(int bps) {
  if (bps <= 0) return QStringLiteral("–");
  if (bps >= 1000000) {
    return QStringLiteral("%1M").arg(bps / 1000000.0, 0, 'f', 1);
  }
  return QStringLiteral("%1k").arg(bps / 1000);
}

QString FormatParamsAt(qint64 at_ms) {
  if (at_ms <= 0) return QStringLiteral("更新于 –");
  return QStringLiteral("更新于 %1")
      .arg(QDateTime::fromMSecsSinceEpoch(at_ms).toString("HH:mm:ss"));
}

QString FormatSnapshotAt(qint64 at_ms) {
  if (at_ms <= 0) return QStringLiteral("未采集");
  return QStringLiteral("采集于 %1")
      .arg(QDateTime::fromMSecsSinceEpoch(at_ms).toString("HH:mm:ss"));
}

QString FormatAge(int ms) {
  if (ms < 0) return QStringLiteral("–");
  if (ms < 1000) return QStringLiteral("刚刚");
  return QStringLiteral("%1s 前").arg(ms / 1000.0, 0, 'f', 1);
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

QString FormatVideoInbound(const SnapshotVideoInbound& in) {
  if (!in.present) return QStringLiteral("无视频 RTP（未通话或本机未收视频）");
  return QStringLiteral("%1 · %2×%3@%4 · 收 %5 包 / %6 · 丢 %7 · jitter %8 ms\n"
                        "解码 %9 帧 / 丢弃 %10")
      .arg(in.codec)
      .arg(in.width)
      .arg(in.height)
      .arg(in.fps)
      .arg(in.packetsReceived)
      .arg(FormatBytes(in.bytesReceived))
      .arg(in.packetsLost)
      .arg(in.jitterMs, 0, 'f', 1)
      .arg(in.framesDecoded)
      .arg(in.framesDropped);
}

QString FormatVideoOutbound(const SnapshotVideoOutbound& out) {
  if (!out.present) return QStringLiteral("本机未发送视频");
  return QStringLiteral("%1 · 目标 %2 · 发 %3 包 / %4 · 编码 %5 帧 @%6 fps\n"
                        "质量限制 %7")
      .arg(out.codec)
      .arg(FormatShortBitrate(static_cast<int>(out.targetBitrateBps)))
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
      .arg(FormatShortBitrate(static_cast<int>(out.targetBitrateBps)))
      .arg(out.packetsSent)
      .arg(FormatBytes(out.bytesSent));
}

}  // namespace

DiagPage::DiagPage(QWidget* parent) : QWidget(parent) {}

void DiagPage::Emit(const QString& cmd, const QVariantMap& params) {
  emit commandRequested(cmd, params);
}

// ===== 连接 =====

ConnDiagPage::ConnDiagPage(QWidget* parent) : DiagPage(parent) {
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(12, 12, 12, 12);
  layout->setSpacing(10);

  params_at_ = new QLabel(QStringLiteral("更新于 –"), this);
  params_at_->setObjectName(QStringLiteral("diagConnParamsAt"));
  params_at_->setStyleSheet("QLabel { color:#8B98A5; }");
  layout->addWidget(params_at_);

  QVBoxLayout* body = nullptr;
  auto* status_box = Section(QStringLiteral("连接状态"), &body, this);
  auto* status_form = new QFormLayout();
  signed_in_ = Value(QStringLiteral("diagSignedIn"));
  my_id_ = Value(QStringLiteral("diagMyId"));
  name_ = Value(QStringLiteral("diagName"));
  peer_id_ = Value(QStringLiteral("diagPeerId"));
  connected_ = Value(QStringLiteral("diagConnected"));
  dc_open_ = Value(QStringLiteral("diagDcOpen"));
  pc_state_ = Value(QStringLiteral("diagPcState"));
  dc_state_ = Value(QStringLiteral("diagDcState"));
  status_form->addRow(Caption(QStringLiteral("登录")), signed_in_);
  status_form->addRow(Caption(QStringLiteral("id")), my_id_);
  status_form->addRow(Caption(QStringLiteral("名字")), name_);
  status_form->addRow(Caption(QStringLiteral("对端")), peer_id_);
  status_form->addRow(Caption(QStringLiteral("PC 已连接")), connected_);
  status_form->addRow(Caption(QStringLiteral("DC open")), dc_open_);
  status_form->addRow(Caption(QStringLiteral("PC 状态")), pc_state_);
  status_form->addRow(Caption(QStringLiteral("DC 状态")), dc_state_);
  body->addLayout(status_form);
  layout->addWidget(status_box);

  auto* ice_box = Section(QStringLiteral("ICE 配置"), &body, this);
  auto* ice_form = new QFormLayout();
  ice_mode_ = Value(QStringLiteral("diagIceMode"));
  ice_stun_ = Value(QStringLiteral("diagIceStun"));
  ice_turn_ = Value(QStringLiteral("diagIceTurn"));
  ice_user_ = Value(QStringLiteral("diagIceUser"));
  ice_pass_ = Value(QStringLiteral("diagIcePass"));
  ice_form->addRow(Caption(QStringLiteral("模式")), ice_mode_);
  ice_form->addRow(Caption(QStringLiteral("STUN")), ice_stun_);
  ice_form->addRow(Caption(QStringLiteral("TURN")), ice_turn_);
  ice_form->addRow(Caption(QStringLiteral("TURN 用户")), ice_user_);
  ice_form->addRow(Caption(QStringLiteral("TURN 密码")), ice_pass_);
  body->addLayout(ice_form);
  layout->addWidget(ice_box);

  auto* snapshot_box =
      Section(QStringLiteral("传输与候选对（get_stats 快照）"), &body, this);
  transport_ = Value(QStringLiteral("diagTransport"));
  pair_ = Value(QStringLiteral("diagPair"));
  body->addWidget(transport_);
  body->addWidget(pair_);
  body->addWidget(Caption(QStringLiteral("本地候选")));
  local_candidates_ = MakeTable(
      {QStringLiteral("ip"), QStringLiteral("port"), QStringLiteral("协议"),
       QStringLiteral("类型"), QStringLiteral("选中")},
      QStringLiteral("diagLocalCandidates"), this);
  body->addWidget(local_candidates_);
  body->addWidget(Caption(QStringLiteral("远端候选")));
  remote_candidates_ = MakeTable(
      {QStringLiteral("ip"), QStringLiteral("port"), QStringLiteral("协议"),
       QStringLiteral("类型"), QStringLiteral("选中")},
      QStringLiteral("diagRemoteCandidates"), this);
  body->addWidget(remote_candidates_);
  layout->addWidget(snapshot_box);

  auto* rtp_box = Section(QStringLiteral("RTP 切片"), &body, this);
  body->addWidget(Caption(QStringLiteral("本机接收")));
  inbound_rtp_ = MakeTable(
      {QStringLiteral("kind"), QStringLiteral("codec"),
       QStringLiteral("ssrc"), QStringLiteral("收包"),
       QStringLiteral("字节"), QStringLiteral("丢包"),
       QStringLiteral("jitter"), QStringLiteral("fps"),
       QStringLiteral("尺寸"), QStringLiteral("解码"),
       QStringLiteral("丢弃"), QStringLiteral("level")},
      QStringLiteral("diagInboundRtp"), this);
  body->addWidget(inbound_rtp_);
  body->addWidget(Caption(QStringLiteral("本机发送")));
  outbound_rtp_ = MakeTable(
      {QStringLiteral("kind"), QStringLiteral("codec"),
       QStringLiteral("ssrc"), QStringLiteral("发包"),
       QStringLiteral("字节"), QStringLiteral("目标码率"),
       QStringLiteral("编码帧"), QStringLiteral("fps"),
       QStringLiteral("尺寸"), QStringLiteral("质量限制")},
      QStringLiteral("diagOutboundRtp"), this);
  body->addWidget(outbound_rtp_);
  body->addWidget(Caption(QStringLiteral("远端反馈")));
  remote_rtp_ = MakeTable(
      {QStringLiteral("kind"), QStringLiteral("ssrc"), QStringLiteral("RTT"),
       QStringLiteral("丢包率"), QStringLiteral("jitter")},
      QStringLiteral("diagRemoteRtp"), this);
  body->addWidget(remote_rtp_);
  layout->addWidget(rtp_box);

  auto* sdp_box = Section(QStringLiteral("SDP 与候选"), &body, this);
  body->addWidget(Caption(QStringLiteral("本地 SDP")));
  local_sdp_ = new QPlainTextEdit(this);
  local_sdp_->setObjectName(QStringLiteral("diagLocalSdp"));
  local_sdp_->setReadOnly(true);
  local_sdp_->setMinimumHeight(90);
  body->addWidget(local_sdp_);
  body->addWidget(Caption(QStringLiteral("远端 SDP")));
  remote_sdp_ = new QPlainTextEdit(this);
  remote_sdp_->setObjectName(QStringLiteral("diagRemoteSdp"));
  remote_sdp_->setReadOnly(true);
  remote_sdp_->setMinimumHeight(90);
  body->addWidget(remote_sdp_);
  candidate_log_ = Value(QStringLiteral("diagCandidateLog"));
  candidate_log_->setStyleSheet(
      "QLabel { color:#8B98A5; font-family:monospace; font-size:11px; }");
  body->addWidget(candidate_log_);
  layout->addWidget(sdp_box);
  layout->addStretch(1);
}

void ConnDiagPage::applyState(const AppStateData& state) {
  params_at_->setText(FormatParamsAt(state.connectionParamsAtMs));
  signed_in_->setText(YesNo(state.signedIn));
  my_id_->setText(QString::number(state.myId));
  name_->setText(DashText(state.name));
  peer_id_->setText(state.peerId > 0 ? QStringLiteral("#%1").arg(state.peerId)
                                     : QStringLiteral("–"));
  connected_->setText(YesNo(state.pcState == "connected" ||
                            (state.inCall && state.dcOpen)));
  dc_open_->setText(YesNo(state.dcOpen));
  pc_state_->setText(DashText(state.pcState));
  dc_state_->setText(state.dcOpen ? QStringLiteral("open")
                                  : QStringLiteral("–"));
  ice_mode_->setText(DashText(state.iceMode));
  ice_stun_->setText(DashText(state.iceStun));
  ice_turn_->setText(DashText(state.iceTurn));
  ice_user_->setText(DashText(state.iceTurnUser));

  const QJsonObject stats = state.connStats;
  const QJsonObject transport = stats.value("transport").toObject();
  const QJsonObject pair = stats.value("candidate_pair").toObject();
  if (stats.isEmpty()) {
    transport_->setText(QStringLiteral("未采集（点击顶部“抓取性能快照”）"));
    pair_->setText(QStringLiteral("–"));
  } else {
    transport_->setText(
        QStringLiteral(
            "dtls=%1 · ice=%2 · role=%3 · 候选对 id=%4\n"
            "收 %5 包 / %6 · 发 %7 包 / %8")
            .arg(DashText(transport.value("dtls_state").toString()),
                 DashText(transport.value("ice_state").toString()),
                 DashText(transport.value("ice_role").toString()))
            .arg(transport.value("selected_candidate_pair_id").toInt())
            .arg(transport.value("packets_received").toInt())
            .arg(FormatBytes(transport.value("bytes_received").toVariant()
                                 .toLongLong()))
            .arg(transport.value("packets_sent").toInt())
            .arg(FormatBytes(transport.value("bytes_sent").toVariant()
                                 .toLongLong())));
    const QJsonObject local = pair.value("local_candidate").toObject();
    const QJsonObject remote = pair.value("remote_candidate").toObject();
    pair_->setText(
        QStringLiteral(
            "state=%1 · nominated=%2 · writable=%3\n"
            "RTT %4 ms · 出向可用 %5 · 入向可用 %6\n"
            "%7:%8 → %9:%10")
            .arg(DashText(pair.value("state").toString()))
            .arg(YesNo(pair.value("nominated").toBool()))
            .arg(YesNo(pair.value("writable").toBool()))
            .arg(pair.value("current_round_trip_time").toDouble(), 0, 'f', 1)
            .arg(FormatBitrate(
                pair.value("available_outgoing_bitrate").toInt()))
            .arg(FormatBitrate(
                pair.value("available_incoming_bitrate").toInt()))
            .arg(DashText(local.value("ip").toString()))
            .arg(local.value("port").toInt())
            .arg(DashText(remote.value("ip").toString()))
            .arg(remote.value("port").toInt()));
  }

  QVector<QStringList> local_rows;
  for (const auto& value : stats.value("local_candidates").toArray()) {
    const QJsonObject candidate = value.toObject();
    local_rows.append({candidate.value("ip").toString(),
                       QString::number(candidate.value("port").toInt()),
                       candidate.value("protocol").toString(),
                       candidate.value("candidate_type").toString(),
                       candidate.value("selected").toBool()
                           ? QStringLiteral("是")
                           : QString()});
  }
  FillRows(local_candidates_, local_rows);
  QVector<QStringList> remote_rows;
  for (const auto& value : stats.value("remote_candidates").toArray()) {
    const QJsonObject candidate = value.toObject();
    remote_rows.append({candidate.value("ip").toString(),
                        QString::number(candidate.value("port").toInt()),
                        candidate.value("protocol").toString(),
                        candidate.value("candidate_type").toString(),
                        candidate.value("selected").toBool()
                            ? QStringLiteral("是")
                            : QString()});
  }
  FillRows(remote_candidates_, remote_rows);

  QVector<QStringList> in_rows;
  for (const auto& value : stats.value("inbound_rtp").toArray()) {
    const QJsonObject rtp = value.toObject();
    in_rows.append(
        {rtp.value("kind").toString(), rtp.value("codec").toString(),
         QString::number(rtp.value("ssrc").toInt()),
         QString::number(rtp.value("packets_received").toInt()),
         FormatBytes(rtp.value("bytes_received").toVariant().toLongLong()),
         QString::number(rtp.value("packets_lost").toInt()),
         QString::number(rtp.value("jitter").toDouble(), 'f', 3),
         QString::number(rtp.value("frames_per_second").toDouble(), 'f', 1),
         QStringLiteral("%1×%2")
             .arg(rtp.value("frame_width").toInt())
             .arg(rtp.value("frame_height").toInt()),
         QString::number(rtp.value("frames_decoded").toInt()),
         QString::number(rtp.value("frames_dropped").toInt()),
         QString::number(rtp.value("audio_level").toDouble(), 'f', 3)});
  }
  FillRows(inbound_rtp_, in_rows);

  QVector<QStringList> out_rows;
  for (const auto& value : stats.value("outbound_rtp").toArray()) {
    const QJsonObject rtp = value.toObject();
    out_rows.append(
        {rtp.value("kind").toString(), rtp.value("codec").toString(),
         QString::number(rtp.value("ssrc").toInt()),
         QString::number(rtp.value("packets_sent").toInt()),
         FormatBytes(rtp.value("bytes_sent").toVariant().toLongLong()),
         FormatBitrate(rtp.value("target_bitrate").toInt()),
         QString::number(rtp.value("frames_encoded").toInt()),
         QString::number(rtp.value("frames_per_second").toDouble(), 'f', 1),
         QStringLiteral("%1×%2")
             .arg(rtp.value("frame_width").toInt())
             .arg(rtp.value("frame_height").toInt()),
         rtp.value("quality_limitation_reason").toString()});
  }
  FillRows(outbound_rtp_, out_rows);

  QVector<QStringList> remote_rtp_rows;
  for (const auto& value : stats.value("remote_inbound_rtp").toArray()) {
    const QJsonObject rtp = value.toObject();
    remote_rtp_rows.append(
        {rtp.value("kind").toString(),
         QString::number(rtp.value("ssrc").toInt()),
         QString::number(rtp.value("round_trip_time").toDouble(), 'f', 1),
         QString::number(rtp.value("fraction_lost").toDouble(), 'f', 3),
         QString::number(rtp.value("jitter").toDouble(), 'f', 3)});
  }
  FillRows(remote_rtp_, remote_rtp_rows);

  auto sdp_text = [](const SdpInfo& info) {
    if (info.sdp.isEmpty()) return QStringLiteral("–");
    return QStringLiteral("%1 · %2\n%3")
        .arg(info.type)
        .arg(QDateTime::fromMSecsSinceEpoch(info.atMs).toString("HH:mm:ss"))
        .arg(info.sdp);
  };
  local_sdp_->setPlainText(sdp_text(state.lastLocalSdp));
  remote_sdp_->setPlainText(sdp_text(state.lastRemoteSdp));
  QStringList candidates;
  for (const auto& candidate : state.recentLocalCandidates) {
    candidates << QStringLiteral("L mid=%1 #%2 %3")
                      .arg(candidate.mid)
                      .arg(candidate.index)
                      .arg(candidate.candidate);
  }
  for (const auto& candidate : state.recentRemoteCandidates) {
    candidates << QStringLiteral("R mid=%1 #%2 %3")
                      .arg(candidate.mid)
                      .arg(candidate.index)
                      .arg(candidate.candidate);
  }
  candidate_log_->setText(candidates.isEmpty()
                              ? QStringLiteral("最近候选：–")
                              : QStringLiteral("最近候选：\n%1")
                                    .arg(candidates.join(QLatin1Char('\n'))));
}

// ===== 视频 =====

VideoDiagPage::VideoDiagPage(StatsController* controller, QWidget* parent)
    : DiagPage(parent), controller_(controller) {
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(12, 12, 12, 12);
  layout->setSpacing(10);

  params_at_ = new QLabel(QStringLiteral("更新于 –"), this);
  params_at_->setObjectName(QStringLiteral("diagVideoParamsAt"));
  params_at_->setStyleSheet("QLabel { color:#8B98A5; }");
  layout->addWidget(params_at_);

  QVBoxLayout* body = nullptr;
  auto* params_box = Section(QStringLiteral("参数"), &body, this);
  auto* form = new QFormLayout();
  enabled_ = Value(QStringLiteral("diagVideoEnabled"));
  in_call_ = Value(QStringLiteral("diagVideoInCall"));
  device_ = Value(QStringLiteral("diagVideoDevice"));
  device_name_ = Value(QStringLiteral("diagVideoDeviceName"));
  synthetic_ = Value(QStringLiteral("diagVideoSynthetic"));
  capture_ = Value(QStringLiteral("diagVideoCapture"));
  capture_format_ = Value(QStringLiteral("diagVideoCaptureFormat"));
  encode_ = Value(QStringLiteral("diagVideoEncode"));
  bitrate_ = Value(QStringLiteral("diagVideoBitrate"));
  degradation_ = Value(QStringLiteral("diagVideoDegradation"));
  form->addRow(Caption(QStringLiteral("开关")), enabled_);
  form->addRow(Caption(QStringLiteral("通话中")), in_call_);
  form->addRow(Caption(QStringLiteral("设备 id")), device_);
  form->addRow(Caption(QStringLiteral("设备名称")), device_name_);
  form->addRow(Caption(QStringLiteral("合成设备")), synthetic_);
  form->addRow(Caption(QStringLiteral("采集档位")), capture_);
  form->addRow(Caption(QStringLiteral("采集格式")), capture_format_);
  form->addRow(Caption(QStringLiteral("编码")), encode_);
  form->addRow(Caption(QStringLiteral("码率")), bitrate_);
  form->addRow(Caption(QStringLiteral("降级策略")), degradation_);
  body->addLayout(form);
  layout->addWidget(params_box);

  auto* devices_box = Section(QStringLiteral("设备与能力"), &body, this);
  body->addWidget(Caption(QStringLiteral("设备清单")));
  devices_ = MakeTable(
      {QStringLiteral("id"), QStringLiteral("名称"), QStringLiteral("合成"),
       QStringLiteral("默认档位"), QStringLiteral("当前")},
      QStringLiteral("diagVideoDevices"), this);
  body->addWidget(devices_);
  body->addWidget(Caption(QStringLiteral("当前设备能力")));
  capabilities_ = MakeTable(
      {QStringLiteral("格式"), QStringLiteral("尺寸"),
       QStringLiteral("帧率"), QStringLiteral("selectable")},
      QStringLiteral("diagVideoCapabilities"), this);
  capabilities_->setMinimumHeight(160);
  body->addWidget(capabilities_);
  layout->addWidget(devices_box);

  auto* render_box = Section(QStringLiteral("渲染通道"), &body, this);
  render_remote_ = Value(QStringLiteral("diagRenderRemote"));
  render_local_ = Value(QStringLiteral("diagRenderLocal"));
  body->addWidget(Caption(QStringLiteral("remote")));
  body->addWidget(render_remote_);
  body->addWidget(Caption(QStringLiteral("local")));
  body->addWidget(render_local_);
  layout->addWidget(render_box);

  auto* stats_box = Section(QStringLiteral("周期统计"), &body, this);
  auto* stats_row = new QHBoxLayout();
  stats_toggle_ = new QPushButton(QStringLiteral("开始周期统计"), this);
  stats_toggle_->setObjectName(QStringLiteral("diagVideoStatsToggle"));
  interval_ = MakeIntervalCombo(this, QStringLiteral("diagVideoStatsInterval"));
  stats_status_ = new QLabel(QStringLiteral("未开启"), this);
  stats_status_->setObjectName(QStringLiteral("diagVideoStatsStatus"));
  stats_status_->setStyleSheet("QLabel { color:#8B98A5; }");
  stats_row->addWidget(stats_toggle_);
  stats_row->addWidget(Caption(QStringLiteral("间隔")));
  stats_row->addWidget(interval_);
  stats_row->addWidget(stats_status_, 1);
  body->addLayout(stats_row);
  stats_text_ = Value(QStringLiteral("diagVideoStatsText"));
  stats_text_->setStyleSheet(
      "QLabel { color:#C9D1D9; font-family:monospace; font-size:12px; }");
  body->addWidget(stats_text_);
  layout->addWidget(stats_box);

  auto* slice_box = Section(QStringLiteral("性能快照切片"), &body, this);
  slice_in_ = Value(QStringLiteral("diagVideoSliceIn"));
  slice_out_ = Value(QStringLiteral("diagVideoSliceOut"));
  slice_remote_ = Value(QStringLiteral("diagVideoSliceRemote"));
  body->addWidget(Caption(QStringLiteral("本机接收")));
  body->addWidget(slice_in_);
  body->addWidget(Caption(QStringLiteral("本机发送")));
  body->addWidget(slice_out_);
  body->addWidget(Caption(QStringLiteral("远端反馈")));
  body->addWidget(slice_remote_);
  layout->addWidget(slice_box);
  layout->addStretch(1);

  connect(stats_toggle_, &QPushButton::clicked, this, [this] {
    if (controller_ == nullptr) return;
    controller_->setVideoContinuous(!controller_->videoContinuous(),
                                    interval_->currentData().toInt());
  });
  connect(interval_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
          [this](int) {
            if (controller_ == nullptr || !controller_->videoContinuous()) {
              return;
            }
            controller_->setVideoContinuous(true, interval_->currentData().toInt());
          });
}

void VideoDiagPage::applyState(const AppStateData& state) {
  params_at_->setText(FormatParamsAt(state.videoParamsAtMs));
  enabled_->setText(YesNo(state.videoEnabled));
  in_call_->setText(YesNo(state.inCall));
  device_->setText(DashText(state.videoDeviceId));
  device_name_->setText(DashText(state.videoDeviceName));
  synthetic_->setText(YesNo(state.videoDeviceSynthetic));
  capture_->setText(QStringLiteral("%1×%2@%3")
                        .arg(state.captureWidth)
                        .arg(state.captureHeight)
                        .arg(state.captureFps));
  capture_format_->setText(DashText(state.captureFormat));
  encode_->setText(QStringLiteral("%1×%2@%3")
                       .arg(state.encodeWidth)
                       .arg(state.encodeHeight)
                       .arg(state.encodeFps));
  bitrate_->setText(state.bitrateKbps > 0
                        ? QStringLiteral("%1 kbps").arg(state.bitrateKbps)
                        : QStringLiteral("–"));
  degradation_->setText(DashText(state.degradation));

  QVector<QStringList> device_rows;
  for (const auto& device : state.videoDevices) {
    device_rows.append(
        {device.id, device.name,
         device.synthetic ? QStringLiteral("是") : QStringLiteral("否"),
         QStringLiteral("%1×%2@%3")
             .arg(device.defaultWidth)
             .arg(device.defaultHeight)
             .arg(device.defaultFps),
         device.id == state.videoDeviceId ? QStringLiteral("●") : QString()});
  }
  FillRows(devices_, device_rows);

  QVector<QStringList> capability_rows;
  for (const auto& entry : state.capabilities) {
    capability_rows.append(
        {entry.format, QStringLiteral("%1×%2").arg(entry.width).arg(entry.height),
         QString::number(entry.fps),
         entry.selectable ? QStringLiteral("是") : QStringLiteral("否")});
  }
  FillRows(capabilities_, capability_rows);

  auto render_text = [](const RenderInfo& info) {
    if (info.name.isEmpty()) return QStringLiteral("未接入");
    return QStringLiteral("%1 · %2 · %3×%4 · %5MB × %6 · %7")
        .arg(info.name, DashText(info.format))
        .arg(info.width)
        .arg(info.height)
        .arg(info.slotSize / 1048576.0, 0, 'f', 1)
        .arg(info.slotCount)
        .arg(info.ready ? QStringLiteral("ready") : QStringLiteral("停止"));
  };
  render_remote_->setText(render_text(state.remoteRender));
  render_local_->setText(render_text(state.localRender));

  slice_in_->setText(FormatVideoInbound(state.videoInbound));
  slice_out_->setText(FormatVideoOutbound(state.videoOutbound));
  slice_remote_->setText(FormatRemoteInbound(state.videoRemote));

  UpdateStatsStatus(state);

  const VideoStatsData& stats = state.videoStats;
  const bool fresh = controller_ != nullptr && controller_->videoFresh();
  if (!fresh) {
    stats_text_->setText(
        QStringLiteral("样本过期或未采集（%1）")
            .arg(FormatSnapshotAt(state.statsSnapshotAtMs)));
  } else {
    stats_text_->setText(
        QStringLiteral(
            "%1×%2@%3 · 目标 %4 · 已发 %5 / %6 包 · 丢 %7\n"
            "jitter %8 ms · RTT %9 ms · 可用出向 %10 · 限制 %11\n"
            "编码 %12 帧 · 关键帧 %13 · PLI %14 · NACK %15")
            .arg(stats.width)
            .arg(stats.height)
            .arg(stats.fps)
            .arg(FormatShortBitrate(stats.targetBitrateBps))
            .arg(stats.packetsSent)
            .arg(FormatBytes(stats.bytesSent))
            .arg(stats.packetsLost)
            .arg(stats.jitterMs)
            .arg(stats.rttMs)
            .arg(FormatShortBitrate(stats.availableOutgoingBps))
            .arg(stats.qualityLimitation.isEmpty()
                     ? QStringLiteral("none")
                     : stats.qualityLimitation)
            .arg(stats.framesEncoded)
            .arg(stats.keyFramesEncoded)
            .arg(stats.pliCount)
            .arg(stats.nackCount));
  }
}

void VideoDiagPage::UpdateStatsStatus(const AppStateData& state) {
  if (controller_ == nullptr) return;
  const bool on = controller_->videoContinuous();
  stats_toggle_->setText(on ? QStringLiteral("停止周期统计")
                            : QStringLiteral("开始周期统计"));
  if (!on) {
    stats_status_->setText(QStringLiteral("未开启"));
    return;
  }
  if (!state.inCall || !state.videoEnabled) {
    stats_status_->setText(QStringLiteral("等待通话且视频开启"));
    return;
  }
  const int age = controller_->videoAgeMs();
  if (age < 0) {
    stats_status_->setText(QStringLiteral("等待首个样本"));
  } else if (!controller_->videoFresh()) {
    stats_status_->setText(
        QStringLiteral("样本过期（%1）").arg(FormatAge(age)));
  } else {
    stats_status_->setText(QStringLiteral("收集中（%1）").arg(FormatAge(age)));
  }
}

// ===== 音频 =====

AudioDiagPage::AudioDiagPage(StatsController* controller, QWidget* parent)
    : DiagPage(parent), controller_(controller) {
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(12, 12, 12, 12);
  layout->setSpacing(10);

  params_at_ = new QLabel(QStringLiteral("更新于 –"), this);
  params_at_->setObjectName(QStringLiteral("diagAudioParamsAt"));
  params_at_->setStyleSheet("QLabel { color:#8B98A5; }");
  layout->addWidget(params_at_);

  QVBoxLayout* body = nullptr;
  auto* status_box = Section(QStringLiteral("状态"), &body, this);
  auto* form = new QFormLayout();
  enabled_ = Value(QStringLiteral("diagAudioEnabled"));
  in_call_ = Value(QStringLiteral("diagAudioInCall"));
  input_ = Value(QStringLiteral("diagAudioInput"));
  output_ = Value(QStringLiteral("diagAudioOutput"));
  adm_ = Value(QStringLiteral("diagAudioAdm"));
  aec_ = Value(QStringLiteral("diagAudioAec"));
  ns_ = Value(QStringLiteral("diagAudioNs"));
  agc_ = Value(QStringLiteral("diagAudioAgc"));
  speaker_ = Value(QStringLiteral("diagAudioSpeaker"));
  form->addRow(Caption(QStringLiteral("开关")), enabled_);
  form->addRow(Caption(QStringLiteral("通话中")), in_call_);
  form->addRow(Caption(QStringLiteral("录音设备")), input_);
  form->addRow(Caption(QStringLiteral("播放设备")), output_);
  form->addRow(Caption(QStringLiteral("ADM")), adm_);
  form->addRow(Caption(QStringLiteral("AEC")), aec_);
  form->addRow(Caption(QStringLiteral("NS")), ns_);
  form->addRow(Caption(QStringLiteral("AGC")), agc_);
  form->addRow(Caption(QStringLiteral("扬声器")), speaker_);
  body->addLayout(form);
  layout->addWidget(status_box);

  auto* config_box = Section(QStringLiteral("配置"), &body, this);
  auto* config_form = new QFormLayout();
  mic_muted_ = Value(QStringLiteral("diagAudioMicMuted"));
  volume_ = Value(QStringLiteral("diagAudioVolume"));
  sample_rates_ = Value(QStringLiteral("diagAudioSampleRates"));
  stereo_ = Value(QStringLiteral("diagAudioStereo"));
  config_form->addRow(Caption(QStringLiteral("麦克风静音")), mic_muted_);
  config_form->addRow(Caption(QStringLiteral("音量")), volume_);
  config_form->addRow(Caption(QStringLiteral("采样率")), sample_rates_);
  config_form->addRow(Caption(QStringLiteral("立体声")), stereo_);
  body->addLayout(config_form);
  source_ = Value(QStringLiteral("diagAudioSource"));
  body->addWidget(Caption(QStringLiteral("source / pending_source")));
  body->addWidget(source_);
  body->addWidget(Caption(QStringLiteral("APM 配置树（只读）")));
  apm_ = new QPlainTextEdit(this);
  apm_->setObjectName(QStringLiteral("diagAudioApm"));
  apm_->setReadOnly(true);
  apm_->setMinimumHeight(160);
  body->addWidget(apm_);
  layout->addWidget(config_box);

  auto* devices_box = Section(QStringLiteral("设备完整表"), &body, this);
  body->addWidget(Caption(QStringLiteral("录音设备")));
  in_devices_ = MakeTable(
      {QStringLiteral("id"), QStringLiteral("名称"),
       QStringLiteral("可用"), QStringLiteral("硬件采样率"),
       QStringLiteral("声道")},
      QStringLiteral("diagAudioInDevices"), this);
  body->addWidget(in_devices_);
  body->addWidget(Caption(QStringLiteral("播放设备")));
  out_devices_ = MakeTable(
      {QStringLiteral("id"), QStringLiteral("名称"),
       QStringLiteral("可用"), QStringLiteral("硬件采样率"),
       QStringLiteral("声道"), QStringLiteral("默认")},
      QStringLiteral("diagAudioOutDevices"), this);
  body->addWidget(out_devices_);
  layout->addWidget(devices_box);

  auto* stats_box = Section(QStringLiteral("周期统计"), &body, this);
  auto* stats_row = new QHBoxLayout();
  stats_toggle_ = new QPushButton(QStringLiteral("开始周期统计"), this);
  stats_toggle_->setObjectName(QStringLiteral("diagAudioStatsToggle"));
  interval_ = MakeIntervalCombo(this, QStringLiteral("diagAudioStatsInterval"));
  stats_status_ = new QLabel(QStringLiteral("未开启"), this);
  stats_status_->setObjectName(QStringLiteral("diagAudioStatsStatus"));
  stats_status_->setStyleSheet("QLabel { color:#8B98A5; }");
  stats_row->addWidget(stats_toggle_);
  stats_row->addWidget(Caption(QStringLiteral("间隔")));
  stats_row->addWidget(interval_);
  stats_row->addWidget(stats_status_, 1);
  body->addLayout(stats_row);
  stats_text_ = Value(QStringLiteral("diagAudioStatsText"));
  stats_text_->setStyleSheet(
      "QLabel { color:#C9D1D9; font-family:monospace; font-size:12px; }");
  body->addWidget(stats_text_);
  layout->addWidget(stats_box);

  auto* slice_box = Section(QStringLiteral("性能快照切片"), &body, this);
  slice_in_ = Value(QStringLiteral("diagAudioSliceIn"));
  slice_out_ = Value(QStringLiteral("diagAudioSliceOut"));
  slice_remote_ = Value(QStringLiteral("diagAudioSliceRemote"));
  body->addWidget(Caption(QStringLiteral("本机接收")));
  body->addWidget(slice_in_);
  body->addWidget(Caption(QStringLiteral("本机发送")));
  body->addWidget(slice_out_);
  body->addWidget(Caption(QStringLiteral("远端反馈")));
  body->addWidget(slice_remote_);
  layout->addWidget(slice_box);
  layout->addStretch(1);

  connect(stats_toggle_, &QPushButton::clicked, this, [this] {
    if (controller_ == nullptr) return;
    controller_->setAudioContinuous(!controller_->audioContinuous(),
                                    interval_->currentData().toInt());
  });
  connect(interval_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
          [this](int) {
            if (controller_ == nullptr || !controller_->audioContinuous()) {
              return;
            }
            controller_->setAudioContinuous(true, interval_->currentData().toInt());
          });
}

void AudioDiagPage::applyState(const AppStateData& state) {
  params_at_->setText(FormatParamsAt(state.audioParamsAtMs));
  enabled_->setText(YesNo(state.audioEnabled));
  in_call_->setText(YesNo(state.inCall));
  input_->setText(QStringLiteral("%1 · %2")
                      .arg(DashText(state.audioInName),
                           DashText(state.audioInId)));
  output_->setText(QStringLiteral("%1 · %2")
                       .arg(DashText(state.audioOutName),
                            state.audioOutId.isEmpty()
                                ? QStringLiteral("default")
                                : state.audioOutId));
  adm_->setText(state.hasDeviceModule ? QStringLiteral("可用")
                                      : QStringLiteral("不可用（dummy）"));
  aec_->setText(YesNo(state.aec));
  ns_->setText(YesNo(state.ns));
  agc_->setText(YesNo(state.agc));
  speaker_->setText(
      state.speakerEnabled
          ? (state.speakerMuted ? QStringLiteral("开 · 静音")
                                : QStringLiteral("开"))
          : QStringLiteral("关闭"));

  mic_muted_->setText(YesNo(state.micMuted));
  volume_->setText(
      QStringLiteral("%1 / 100%2")
          .arg(state.speakerVolume)
          .arg(state.speakerVolumeAvailable ? QString()
                                            : QStringLiteral("（不可调）")));
  sample_rates_->setText(
      QStringLiteral("录音 %1Hz · 播放 %2Hz")
          .arg(state.recordingSampleRate)
          .arg(state.playoutSampleRate));
  stereo_->setText(QStringLiteral("录音 %1 · 播放 %2")
                       .arg(YesNo(state.stereoRecording),
                            YesNo(state.stereoPlayout)));

  const QJsonObject config = state.audioConfigJson;
  const QJsonObject source = config.value("source").toObject();
  if (source.isEmpty() && config.value("pending_source").toArray().isEmpty()) {
    source_->setText(QStringLiteral("–"));
  } else {
    QStringList pending;
    for (const auto& item : config.value("pending_source").toArray()) {
      pending << item.toString();
    }
    source_->setText(
        QStringLiteral("stereo_swapping=%1 · jitter_max_packets=%2 · "
                       "jitter_fast_accelerate=%3 · jitter_min_delay_ms=%4 · "
                       "init_recording_on_send=%5\npending: %6")
            .arg(YesNo(source.value("stereo_swapping").toBool()))
            .arg(source.value("jitter_max_packets").toInt())
            .arg(YesNo(source.value("jitter_fast_accelerate").toBool()))
            .arg(source.value("jitter_min_delay_ms").toInt())
            .arg(YesNo(source.value("init_recording_on_send").toBool()))
            .arg(pending.isEmpty() ? QStringLiteral("–")
                                   : pending.join(QStringLiteral(", "))));
  }
  apm_->setPlainText(
      JsonText(config.value("processing").toObject()).isEmpty()
          ? QStringLiteral("–")
          : JsonText(config.value("processing").toObject()));

  QVector<QStringList> in_rows;
  for (const auto& device : state.audioInDevices) {
    in_rows.append(
        {device.id, device.name, AvailabilityLabel(device),
         QString::number(device.hardwareSampleRate),
         QString::number(device.hardwareChannels)});
  }
  FillRows(in_devices_, in_rows);
  QVector<QStringList> out_rows;
  for (const auto& device : state.audioOutDevices) {
    out_rows.append(
        {device.id, device.name, AvailabilityLabel(device),
         QString::number(device.hardwareSampleRate),
         QString::number(device.hardwareChannels),
         device.isDefault ? QStringLiteral("是") : QString()});
  }
  FillRows(out_devices_, out_rows);

  slice_in_->setText(FormatAudioInbound(state.audioInbound));
  slice_out_->setText(FormatAudioOutbound(state.audioOutbound));
  slice_remote_->setText(FormatRemoteInbound(state.audioRemote));

  UpdateStatsStatus(state);

  const AudioStatsData& stats = state.audioStats;
  const bool fresh = controller_ != nullptr && controller_->audioFresh();
  if (!fresh) {
    stats_text_->setText(
        QStringLiteral("样本过期或未采集（%1）")
            .arg(FormatSnapshotAt(state.statsSnapshotAtMs)));
  } else {
    stats_text_->setText(
        QStringLiteral(
            "收 %1 · %2 包 / %3 · 丢 %4 · jitter %5 ms · level %6\n"
            "发 %7 · %8 包 / %9 · 目标 %10\n"
            "RTT %11 ms · 远端丢包率 %12 · 回声概率 %13 · ERL %14 dB · "
            "延迟 %15 ms\n"
            "playout：underruns %16 · 延迟 %17 ms · playing %18 · %19")
            .arg(DashText(stats.recvCodec))
            .arg(stats.recvPackets)
            .arg(FormatBytes(stats.recvBytes))
            .arg(stats.recvLost)
            .arg(stats.recvJitterMs)
            .arg(stats.recvLevel, 0, 'f', 2)
            .arg(DashText(stats.sendCodec))
            .arg(stats.sendPackets)
            .arg(FormatBytes(stats.sendBytes))
            .arg(FormatShortBitrate(stats.sendTargetBitrate))
            .arg(stats.remoteRttMs)
            .arg(stats.remoteFractionLost, 0, 'f', 3)
            .arg(stats.residualEchoLikelihood, 0, 'f', 3)
            .arg(stats.echoReturnLossDb, 0, 'f', 1)
            .arg(stats.apmDelayMedianMs, 0, 'f', 1)
            .arg(stats.playoutUnderruns)
            .arg(stats.playoutDelayMs)
            .arg(YesNo(stats.playoutPlaying))
            .arg(DashText(stats.playoutDevice)));
  }
}

void AudioDiagPage::UpdateStatsStatus(const AppStateData& state) {
  if (controller_ == nullptr) return;
  const bool on = controller_->audioContinuous();
  stats_toggle_->setText(on ? QStringLiteral("停止周期统计")
                            : QStringLiteral("开始周期统计"));
  if (!on) {
    stats_status_->setText(QStringLiteral("未开启"));
    return;
  }
  if (!state.inCall) {
    stats_status_->setText(QStringLiteral("等待通话"));
    return;
  }
  const int age = controller_->audioAgeMs();
  if (age < 0) {
    stats_status_->setText(QStringLiteral("等待首个样本"));
  } else if (!controller_->audioFresh()) {
    stats_status_->setText(
        QStringLiteral("样本过期（%1）").arg(FormatAge(age)));
  } else {
    stats_status_->setText(QStringLiteral("收集中（%1）").arg(FormatAge(age)));
  }
}

// ===== 原始数据 =====

RawJsonPage::RawJsonPage(QWidget* parent) : DiagPage(parent) {
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(12, 12, 12, 12);
  layout->setSpacing(10);

  QVBoxLayout* body = nullptr;
  auto* commands_box = Section(QStringLiteral("后端接口清单"), &body, this);
  commands_count_ = new QLabel(QStringLiteral("共 0 条"), this);
  commands_count_->setObjectName(QStringLiteral("diagCommandsCount"));
  commands_count_->setStyleSheet("QLabel { color:#8B98A5; }");
  body->addWidget(commands_count_);
  commands_ = new QPlainTextEdit(this);
  commands_->setObjectName(QStringLiteral("diagCommandsText"));
  commands_->setReadOnly(true);
  commands_->setMinimumHeight(120);
  body->addWidget(commands_);
  layout->addWidget(commands_box);

  auto* snapshot_box = Section(QStringLiteral("状态快照"), &body, this);
  snapshot_ = new QPlainTextEdit(this);
  snapshot_->setObjectName(QStringLiteral("diagSnapshotText"));
  snapshot_->setReadOnly(true);
  body->addWidget(snapshot_);
  layout->addWidget(snapshot_box);
  layout->addStretch(1);
}

void RawJsonPage::applyState(const AppStateData& state) {
  commands_count_->setText(
      QStringLiteral("共 %1 条").arg(state.availableCommands.size()));
  commands_->setPlainText(state.availableCommands.join(QLatin1Char('\n')));
}

void RawJsonPage::setSnapshot(const QJsonObject& snapshot) {
  snapshot_->setPlainText(
      QString::fromUtf8(QJsonDocument(snapshot).toJson(QJsonDocument::Indented)));
}
