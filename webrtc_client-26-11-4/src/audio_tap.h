#ifndef APPS_WEBRTC_CLIENT_AUDIO_TAP_H_
#define APPS_WEBRTC_CLIENT_AUDIO_TAP_H_

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "api/media_stream_interface.h"

class UnixSocketServer;

// 远端音频 tap：把收到的远端 PCM 降为 16k mono s16le，
// 通过本地 unix socket（裸字节流）送给 ASR 进程。没有客户端时丢弃。
class RemoteAudioTap : public webrtc::AudioTrackSinkInterface {
 public:
  explicit RemoteAudioTap(const std::string& socket_path);
  ~RemoteAudioTap() override;

  void Start();
  void Stop();

  void OnData(const void* audio_data, int bits_per_sample, int sample_rate,
              size_t number_of_channels, size_t number_of_frames) override;

 private:
  static constexpr int kOutRate = 16000;
  static constexpr size_t kMaxBuffered = 16000;  // ~1s

  void WriterLoop();
  void AppendResampled(double sample);
  void Consume(const void* audio_data, size_t number_of_frames,
               int sample_rate, size_t number_of_channels);

  std::unique_ptr<UnixSocketServer> server_;
  std::thread writer_;
  std::mutex mutex_;
  std::vector<int16_t> buffer_;
  std::atomic<bool> running_{false};

  // 流式重采样状态：整除比例用分组平均（抗混叠），否则线性插值。
  double next_out_pos_ = 0.0;
  int64_t in_index_ = 0;
  double last_sample_ = 0.0;
  double pending_sum_ = 0.0;
  int pending_n_ = 0;
};

#endif  // APPS_WEBRTC_CLIENT_AUDIO_TAP_H_
