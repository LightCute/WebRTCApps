#include "stats_controller.h"

#include <QDateTime>

namespace {
qint64 NowMs() { return QDateTime::currentMSecsSinceEpoch(); }
}

StatsController::StatsController(QObject* parent) : QObject(parent) {}

void StatsController::setSender(Sender sender) {
  sender_ = std::move(sender);
}

void StatsController::Send(const QString& cmd, bool on, int interval_ms) {
  if (!sender_) return;
  sender_(cmd, {{"enabled", on}, {"interval_ms", interval_ms}});
}

void StatsController::setVideoContinuous(bool on, int interval_ms) {
  video_on_ = on;
  if (interval_ms > 0) video_interval_ms_ = interval_ms;
  Send(QStringLiteral("set_video_stats"), on, video_interval_ms_);
  if (!on) video_last_ms_ = 0;
  emit changed();
}

void StatsController::setAudioContinuous(bool on, int interval_ms) {
  audio_on_ = on;
  if (interval_ms > 0) audio_interval_ms_ = interval_ms;
  Send(QStringLiteral("set_audio_stats"), on, audio_interval_ms_);
  if (!on) audio_last_ms_ = 0;
  emit changed();
}

bool StatsController::Fresh(qint64 last_ms, int interval_ms) const {
  if (last_ms <= 0) return false;
  return NowMs() - last_ms < 3LL * interval_ms;
}

int StatsController::AgeMs(qint64 last_ms) const {
  if (last_ms <= 0) return -1;
  return static_cast<int>(NowMs() - last_ms);
}

bool StatsController::videoFresh() const {
  return video_on_ && Fresh(video_last_ms_, video_interval_ms_);
}

bool StatsController::audioFresh() const {
  return audio_on_ && Fresh(audio_last_ms_, audio_interval_ms_);
}

int StatsController::videoAgeMs() const { return AgeMs(video_last_ms_); }

int StatsController::audioAgeMs() const { return AgeMs(audio_last_ms_); }

void StatsController::OnEvent(const QJsonObject& event) {
  const QString name = event.value("event").toString();
  if (name == "video_stats") {
    video_last_ms_ = NowMs();
    emit changed();
  } else if (name == "audio_stats") {
    audio_last_ms_ = NowMs();
    emit changed();
  }
}

void StatsController::OnConnected() {
  // 重连恢复用户之前开启的周期统计。
  if (video_on_) Send(QStringLiteral("set_video_stats"), true, video_interval_ms_);
  if (audio_on_) Send(QStringLiteral("set_audio_stats"), true, audio_interval_ms_);
  emit changed();
}

void StatsController::OnDisconnected() {
  video_last_ms_ = 0;
  audio_last_ms_ = 0;
  emit changed();
}
