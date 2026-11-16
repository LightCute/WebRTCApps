#ifndef APPS_UI_QT_SHM_VIEWER_RATE_METER_H_
#define APPS_UI_QT_SHM_VIEWER_RATE_METER_H_

#include <cstdint>
#include <deque>
#include <utility>

// 1 秒滑动窗口速率计：记录 (时间, 累计计数)，rate = Δcount / Δt。
// 间隔超过窗口（源暂停）时清空样本，恢复后重新建立基线，避免用很久以前的
// 样本算出虚假的低/高 fps。
class RateMeter {
 public:
  void Add(int64_t now_ms, uint64_t count) {
    if (!samples_.empty() && now_ms - samples_.back().first > kWindowMs) {
      samples_.clear();  // 停顿超过窗口：旧样本不再代表当前速率
    }
    samples_.push_back({now_ms, count});
    while (samples_.size() > 2 &&
           now_ms - samples_[1].first > kWindowMs) {
      samples_.pop_front();
    }
  }

  void Reset() { samples_.clear(); }

  double Rate(int64_t now_ms, int window_ms = kWindowMs) const {
    if (samples_.size() < 2) return 0.0;
    if (now_ms - samples_.back().first > window_ms) return 0.0;
    size_t i = 0;
    while (i + 1 < samples_.size() &&
           samples_[i + 1].first <= now_ms - window_ms) {
      ++i;
    }
    const auto& a = samples_[i];
    const auto& b = samples_.back();
    const int64_t dt = b.first - a.first;
    if (dt <= 0) return 0.0;
    return static_cast<double>(b.second - a.second) * 1000.0 / dt;
  }

 private:
  static constexpr int kWindowMs = 1000;
  std::deque<std::pair<int64_t, uint64_t>> samples_;
};

#endif  // APPS_UI_QT_SHM_VIEWER_RATE_METER_H_
