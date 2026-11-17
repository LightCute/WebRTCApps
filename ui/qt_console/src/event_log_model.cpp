#include "event_log_model.h"

#include <QJsonDocument>
#include <QTime>

namespace {

constexpr int kMaxEntries = 5000;
constexpr int kMaxJsonChars = 16 * 1024;

QString SummaryOf(const QJsonObject& event) {
  for (const char* key : {"code", "state", "result", "channel", "name"}) {
    const QString value = event.value(QLatin1String(key)).toString();
    if (!value.isEmpty()) return value;
  }
  if (event.contains("enabled")) {
    return event.value("enabled").toBool() ? QStringLiteral("on")
                                           : QStringLiteral("off");
  }
  return QString();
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
  const bool is_error =
      entry.event == "ipc.error" || entry.event == "engine.error" ||
      entry.event == "signal_client.error" ||
      (entry.event == "command.result" && !event.value("ok").toBool(true));
  entry.error = is_error;
  if (is_error) {
    entry.group = "error";
  } else if (entry.event.startsWith("signal_client.")) {
    entry.group = "signal";
  } else if (entry.event.startsWith("video") ||
             entry.event.startsWith("audio") ||
             entry.event.startsWith("speaker") ||
             entry.event.startsWith("remote_") ||
             entry.event.startsWith("keyframe")) {
    entry.group = "media";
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
