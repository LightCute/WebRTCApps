#ifndef QT_CONSOLE_EVENT_LOG_MODEL_H_
#define QT_CONSOLE_EVENT_LOG_MODEL_H_

#include <QAbstractListModel>
#include <QJsonObject>
#include <QString>
#include <QVector>

// 环形事件日志，支持按 信令/媒体/错误 过滤。
class EventLogModel : public QAbstractListModel {
  Q_OBJECT

 public:
  enum Roles {
    TimeRole = Qt::UserRole + 1,
    EventRole,
    SummaryRole,
    JsonRole,
  };

  explicit EventLogModel(QObject* parent = nullptr);

  int rowCount(const QModelIndex& parent = QModelIndex()) const override;
  QVariant data(const QModelIndex& index, int role) const override;

  void append(const QJsonObject& event);
  void setFilter(const QString& group);  // all / signal / media / error
  void setPaused(bool paused);
  bool paused() const { return paused_; }
  void clear();

 private:
  struct Entry {
    QString time;
    QString event;
    QString summary;
    QString json;
    QString group;
    QString kind = QStringLiteral("normal");  // normal / success / failure
    bool error = false;
  };

  bool Matches(const Entry& entry) const;

  QVector<Entry> entries_;
  QVector<int> visible_;
  QString filter_ = "all";
  bool paused_ = false;
};

#endif  // QT_CONSOLE_EVENT_LOG_MODEL_H_
