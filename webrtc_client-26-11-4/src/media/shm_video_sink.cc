#include "media/shm_video_sink.h"

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunsafe-buffer-usage"
#pragma clang diagnostic ignored "-Wunsafe-buffer-usage"

#include <cstring>
#include <vector>

#include "api/video/i420_buffer.h"
#include "rtc_base/logging.h"

namespace webrtc_media {

ShmVideoSink::ShmVideoSink(ShmVideoChannel* channel) : channel_(channel) {}

void ShmVideoSink::OnFrame(const webrtc::VideoFrame& frame) {
  if (channel_ == nullptr || stopped_.load()) {
    return;
  }
  webrtc::scoped_refptr<webrtc::I420BufferInterface> i420 =
      frame.video_frame_buffer()->ToI420();
  if (!i420) {
    return;
  }
  const int width = i420->width();
  const int height = i420->height();
  const int half_w = (width + 1) / 2;
  const int half_h = (height + 1) / 2;
  const uint32_t frame_len = static_cast<uint32_t>(
      width * height + 2 * half_w * half_h);
  if (frame_len > channel_->slot_data_bytes()) {
    RTC_LOG(LS_WARNING) << "ShmVideoSink: frame too large " << width << "x"
                        << height << " (" << frame_len << " bytes)";
    return;
  }

  std::vector<uint8_t> data(frame_len);
  uint8_t* dst = data.data();
  const uint8_t* src = i420->DataY();
  for (int row = 0; row < height; ++row) {
    std::memcpy(dst, src, width);
    dst += width;
    src += i420->StrideY();
  }
  src = i420->DataU();
  for (int row = 0; row < half_h; ++row) {
    std::memcpy(dst, src, half_w);
    dst += half_w;
    src += i420->StrideU();
  }
  src = i420->DataV();
  for (int row = 0; row < half_h; ++row) {
    std::memcpy(dst, src, half_w);
    dst += half_w;
    src += i420->StrideV();
  }

  ShmFrameHeader head{};
  // 合成源等场景 frame.ntp_time_ms() 为 -1，不能直接塞进 uint64。
  const int64_t ntp = frame.ntp_time_ms();
  head.ntp_time_ms = (ntp < 0) ? 0 : static_cast<uint64_t>(ntp);
  head.frame_len = frame_len;
  head.width = static_cast<uint16_t>(width);
  head.height = static_cast<uint16_t>(height);
  head.format = static_cast<uint8_t>(ShmPixelFormat::kI420);
  head.rotation = static_cast<uint8_t>(frame.rotation());
  head.flags = (ntp < 0) ? kShmFlagNtpUnset : 0;
  channel_->SubmitFrame(head, std::move(data));
}

}  // namespace webrtc_media

#pragma GCC diagnostic pop
