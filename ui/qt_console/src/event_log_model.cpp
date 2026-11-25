#include "event_log_model.h"

#include <QColor>
#include <QJsonDocument>
#include <QSet>
#include <QTime>

namespace {

constexpr int kMaxEntries = 5000;
constexpr int kMaxJsonChars = 16 * 1024;
constexpr int kMaxSummaryChars = 240;

QString ScalarText(const QJsonValue& value) {
  if (value.isBool()) {
    return value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
  }
  if (value.isDouble()) {
    return QString::number(value.toDouble(), 'g', 12);
  }
  return value.toString();
}

// 结果类型：成功绿、失败红、普通默认色。失败同时用于“错误”过滤器。
QString ResultKindOf(const QString& name, const QJsonObject& event) {
  if (name == "ipc.error" || name == "engine.error" ||
      name == "signal_client.error" || name == "local.error" ||
      name == "command.parse_error") {
    return QStringLiteral("failure");
  }
  if (name == "command.result") {
    return event.value("ok").toBool(true) ? QStringLiteral("success")
                                          : QStringLiteral("failure");
  }
  if (event.contains(QLatin1String("result"))) {
    const QString result = event.value("result").toString();
    if (result == "success") return QStringLiteral("success");
    if (result == "failed") return QStringLiteral("failure");
  }
  if (name == "signal_client.signed_in") return QStringLiteral("success");
  if (name == "peer_connection.state") {
    const QString state = event.value("state").toString();
    if (state == "connected") return QStringLiteral("success");
    if (state == "failed") return QStringLiteral("failure");
  }
  if (name == "data_channel.state" &&
      event.value("state").toString() == "open") {
    return QStringLiteral("success");
  }
  return QStringLiteral("normal");
}

QString SummaryOf(const QJsonObject& event) {
  const QString name = event.value("event").toString();
  // 消息类事件直接把正文放进摘要，操作员一眼能看到收/发内容。
  if (name == "data_channel_msg") {
    return event.value("text").toString();
  }
  if (name == "signal_client.message") {
    return QStringLiteral("from #%1: %2")
        .arg(event.value("from").toInt())
        .arg(event.value("text").toString());
  }

  static const char* const kOrder[] = {
      "from",   "code",   "msg",     "state",  "result", "id",
      "name",   "channel", "enabled", "width",  "height", "fps",
      "bitrate_kbps", "device_id", "text"};
  QSet<QString> used;
  QStringList parts;
  auto append = [&parts, &used](const QString& key, const QJsonValue& value) {
    if (used.contains(key)) return;
    if (!(value.isBool() || value.isDouble() || value.isString())) return;
    parts << QStringLiteral("%1=%2").arg(key, ScalarText(value));
    used.insert(key);
  };
  for (const char* key : kOrder) {
    if (!event.contains(QLatin1String(key))) continue;
    append(QLatin1String(key), event.value(QLatin1String(key)));
  }
  for (auto it = event.begin(); it != event.end(); ++it) {
    if (it.key() == "event") continue;
    append(it.key(), it.value());
  }
  QString summary = parts.join(QLatin1Char(' '));
  if (summary.size() > kMaxSummaryChars) {
    summary = summary.left(kMaxSummaryChars) + QStringLiteral("…");
  }
  return summary;
}

}  // namespace

EventLogModel::EventLogModel(QObject* parent) : QAbstractListModel(parent) {}

int EventLogModel::rowCount(const QModelIndex& parent) const {
  if (parent.isValid()) return 0;
  return visible_.size();
}

QVariant EventLogModel::data(const QModelIndex& index, int role) const {
  if (!index.isValid() || index.row() < 0 ||
      index.row() >= visible_.size()) {
    return {};
  }
  const Entry& entry = entries_.at(visible_.at(index.row()));
  switch (role) {
    case TimeRole:
      return entry.time;
    case EventRole:
      return entry.event;
    case SummaryRole:
      return entry.summary;
    case JsonRole:
      return entry.json;
    case Qt::ToolTipRole:
      return entry.json;
    case Qt::ForegroundRole: {
      if (entry.kind == "success") return QColor(QStringLiteral("#3FB950"));
      if (entry.kind == "failure") return QColor(QStringLiteral("#F85149"));
      return QColor(QStringLiteral("#C9D1D9"));
    }
    case Qt::DisplayRole:
      return entry.time + "  " + entry.event +
             (entry.summary.isEmpty() ? QString() : "  " + entry.summary);
    default:
      return {};
  }
}

bool EventLogModel::Matches(const Entry& entry) const {
  if (filter_.isEmpty() || filter_ == "all") return true;
  if (filter_ == "error") return entry.error;
  return entry.group == filter_;
}

void EventLogModel::append(const QJsonObject& event) {
  Entry entry;
  entry.time = QTime::currentTime().toString("HH:mm:ss");
  entry.event = event.value("event").toString();
  entry.summary = SummaryOf(event);
  entry.json = QString::fromUtf8(
      QJsonDocument(event).toJson(QJsonDocument::Compact));
  if (entry.json.size() > kMaxJsonChars) {
    entry.json = entry.json.left(kMaxJsonChars) + "...(truncated)";
  }
  entry.kind = ResultKindOf(entry.event, event);
  entry.error = entry.kind == "failure";
  if (entry.error) {
    entry.group = "error";
  } else if (entry.event == "peer_connection.state" ||
             entry.event == "signal_client.incoming_call" ||
             entry.event == "signal_client.call_ended" ||
             entry.event == "ice_switched" ||
             entry.event == "reconnected") {
    entry.group = "connection";
  } else if (entry.event.startsWith("video") ||
             entry.event.startsWith("audio") ||
             entry.event.startsWith("speaker") ||
             entry.event.startsWith("remote_video.") ||
             entry.event.startsWith("remote_audio.") ||
             entry.event.startsWith("keyframe")) {
    entry.group = "media";
  } else if (entry.event.startsWith("data_channel.") ||
             entry.event.startsWith("remote_") ||
             entry.event.startsWith("robot_") ||
             entry.event.startsWith("dc.")) {
    entry.group = "dc";
  } else if (entry.event.startsWith("signal_client.")) {
    entry.group = "signal";
  } else {
    entry.group = "other";
  }

  if (entries_.size() >= kMaxEntries) {
    const bool first_visible = Matches(entries_.front());
    if (first_visible) {
      beginRemoveRows(QModelIndex(), 0, 0);
      entries_.removeFirst();
      visible_.removeFirst();
      for (int& idx : visible_) --idx;
      endRemoveRows();
    } else {
      entries_.removeFirst();
      for (int& idx : visible_) --idx;
    }
  }

  const int row = entries_.size();
  entries_.append(entry);
  if (Matches(entry)) {
    beginInsertRows(QModelIndex(), visible_.size(), visible_.size());
    visible_.append(row);
    endInsertRows();
  }
}

void EventLogModel::setFilter(const QString& group) {
  if (filter_ == group) return;
  filter_ = group;
  beginResetModel();
  visible_.clear();
  for (int i = 0; i < entries_.size(); ++i) {
    if (Matches(entries_.at(i))) visible_.append(i);
  }
  endResetModel();
}

void EventLogModel::setPaused(bool paused) {
  paused_ = paused;
}

void EventLogModel::clear() {
  beginResetModel();
  entries_.clear();
  visible_.clear();
  endResetModel();
}
