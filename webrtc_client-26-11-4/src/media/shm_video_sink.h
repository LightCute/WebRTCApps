#ifndef APPS_WEBRTC_CLIENT_MEDIA_SHM_VIDEO_SINK_H_
#define APPS_WEBRTC_CLIENT_MEDIA_SHM_VIDEO_SINK_H_

#include <atomic>
#include <cstdint>
#include <string>

#include "api/video/video_frame.h"
#include "api/video/video_sink_interface.h"
#include "media/shm_video_writer.h"

namespace webrtc_media {

// WebRTC 远端视频 sink：把帧转成紧凑 I420 后交给 ShmVideoChannel 的最新帧邮箱。
// OnFrame 在 WebRTC 视频回调线程，不能阻塞。
class ShmVideoSink : public webrtc::VideoSinkInterface<webrtc::VideoFrame> {
 public:
  explicit ShmVideoSink(ShmVideoChannel* channel, std::string label = "shm");
  ~ShmVideoSink() override = default;

  void OnFrame(const webrtc::VideoFrame& frame) override;

  // 停用：之后到达的帧直接丢弃。sink 对象本身可能会在 track 上再存活一会儿
  // （等 PC 销毁），避免与视频线程的 OnFrame 发生 use-after-free。
  void Stop() { stopped_.store(true); }
  bool stopped() const { return stopped_.load(); }

 private:
  ShmVideoChannel* channel_;
  std::string label_;
  std::atomic<bool> stopped_{false};
  uint64_t rate_frames_ = 0;
  int64_t rate_start_ms_ = 0;
};

}  // namespace webrtc_media

#endif  // APPS_WEBRTC_CLIENT_MEDIA_SHM_VIDEO_SINK_H_
