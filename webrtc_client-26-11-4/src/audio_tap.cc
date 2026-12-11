#include "audio_tap.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

#include "ipc/unix_socket_server.h"
#include "rtc_base/logging.h"

RemoteAudioTap::RemoteAudioTap(const std::string& socket_path) {
  if (!socket_path.empty()) {
    server_ = std::make_unique<UnixSocketServer>(socket_path, 4);
  }
}

RemoteAudioTap::~RemoteAudioTap() { Stop(); }

void RemoteAudioTap::Start() {
  if (running_) return;
  if (server_) server_->Start();
  running_ = true;
  writer_ = std::thread(&RemoteAudioTap::WriterLoop, this);
  RTC_LOG(LS_INFO) << "remote audio tap started";
}

void RemoteAudioTap::Stop() {
  if (!running_.exchange(false)) return;
  if (writer_.joinable()) writer_.join();
  if (server_) server_->Stop();
}

void RemoteAudioTap::OnData(const void* audio_data, int bits_per_sample,
                            int sample_rate, size_t number_of_channels,
                            size_t number_of_frames) {
  if (!running_ || bits_per_sample != 16 || audio_data == nullptr ||
      sample_rate <= 0 || number_of_channels == 0 || number_of_frames == 0) {
    return;
  }
  Consume(audio_data, number_of_frames, sample_rate, number_of_channels);
}

void RemoteAudioTap::Consume(const void* audio_data, size_t number_of_frames,
                             int sample_rate, size_t number_of_channels) {
  const auto* in = static_cast<const int16_t*>(audio_data);
  const bool integer_ratio = (sample_rate % kOutRate) == 0;
  const int factor = integer_ratio ? sample_rate / kOutRate : 1;
  const double step = static_cast<double>(sample_rate) / kOutRate;
  std::lock_guard<std::mutex> lock(mutex_);
  for (size_t i = 0; i < number_of_frames; ++i) {
    double mono = 0.0;
    for (size_t c = 0; c < number_of_channels; ++c) {
      mono += in[i * number_of_channels + c];
    }
    mono /= static_cast<double>(number_of_channels);
    if (integer_ratio) {
      // 48k->16k 等整数比：分组平均，带简单低通，避免直接抽取混叠。
      pending_sum_ += mono;
      if (++pending_n_ >= factor) {
        const double avg = pending_sum_ / factor;
        const double clamped = std::max(-32768.0, std::min(32767.0, avg));
        buffer_.push_back(static_cast<int16_t>(std::lround(clamped)));
        pending_sum_ = 0.0;
        pending_n_ = 0;
      }
      continue;
    }
    // 非整数比：线性插值到 16k（out 位置落在 [in_index_-1, in_index_]）。
    while (next_out_pos_ <= static_cast<double>(in_index_)) {
      const double frac = next_out_pos_ - static_cast<double>(in_index_ - 1);
      const double v = last_sample_ + (mono - last_sample_) * frac;
      const double clamped = std::max(-32768.0, std::min(32767.0, v));
      buffer_.push_back(static_cast<int16_t>(std::lround(clamped)));
      next_out_pos_ += step;
    }
    last_sample_ = mono;
    ++in_index_;
  }
  if (buffer_.size() > kMaxBuffered) {
    buffer_.erase(buffer_.begin(), buffer_.end() - kMaxBuffered);
  }
}

void RemoteAudioTap::WriterLoop() {
  std::vector<int16_t> chunk;
  while (running_) {
    chunk.clear();
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (!buffer_.empty()) chunk.swap(buffer_);
    }
    if (!chunk.empty() && server_ && server_->ClientCount() > 0) {
      server_->BroadcastRaw(chunk.data(), chunk.size() * sizeof(int16_t));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
}
