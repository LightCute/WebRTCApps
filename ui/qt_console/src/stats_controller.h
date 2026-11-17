#ifndef QT_CONSOLE_STATS_CONTROLLER_H_
#define QT_CONSOLE_STATS_CONTROLLER_H_

#include <QJsonObject>
#include <QObject>
#include <QVariantMap>

#include <functional>

// 周期统计的 UI 侧状态：开关、间隔、最后样本时间、重连恢复。
class StatsController : public QObject {
  Q_OBJECT

 public:
  using Sender = std::function<bool(const QString&, const QVariantMap&)>;

  explicit StatsController(QObject* parent = nullptr);

  void setSender(Sender sender);

  void setVideoContinuous(bool on, int intervalMs);
  void setAudioContinuous(bool on, int intervalMs);
  bool videoContinuous() const { return video_on_; }
  bool audioContinuous() const { return audio_on_; }
  int videoIntervalMs() const { return video_interval_ms_; }
  int audioIntervalMs() const { return audio_interval_ms_; }

  bool videoFresh() const;
  bool audioFresh() const;
  int videoAgeMs() const;
  int audioAgeMs() const;

  void OnEvent(const QJsonObject& event);
  void OnConnected();
  void OnDisconnected();

 signals:
  void changed();

 private:
  bool Fresh(qint64 last_ms, int interval_ms) const;
  int AgeMs(qint64 last_ms) const;
  void Send(const QString& cmd, bool on, int interval_ms);

  Sender sender_;
  bool video_on_ = false;
  bool audio_on_ = false;
  int video_interval_ms_ = 1000;
  int audio_interval_ms_ = 1000;
  qint64 video_last_ms_ = 0;
  qint64 audio_last_ms_ = 0;
};

#endif  // QT_CONSOLE_STATS_CONTROLLER_H_
