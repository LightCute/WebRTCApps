#include "media/shm_video_sink.h"

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunsafe-buffer-usage"
#pragma clang diagnostic ignored "-Wunsafe-buffer-usage"

#include <atomic>
#include <cstring>
#include <vector>

#include <cstdlib>
#include <cstring>

#include "api/video/i420_buffer.h"
#include "api/video/nv12_buffer.h"
#include "media/rockchip/remote_dma_relay.h"
#include "rtc_base/logging.h"
#include "rtc_base/time_utils.h"

namespace webrtc_media {

ShmVideoSink::ShmVideoSink(ShmVideoChannel* channel, std::string label)
    : channel_(channel), label_(std::move(label)) {}

void ShmVideoSink::OnFrame(const webrtc::VideoFrame& frame) {
  if (channel_ == nullptr || stopped_.load()) {
    return;
  }
  const int64_t now = webrtc::TimeMillis();
  ++rate_frames_;
  if (rate_start_ms_ == 0) {
    rate_start_ms_ = now;
  } else if (now - rate_start_ms_ >= 1000) {
    RTC_LOG(LS_INFO) << "ShmVideoSink[" << label_ << "] fps="
                     << rate_frames_ * 1000.0 / (now - rate_start_ms_);
    rate_frames_ = 0;
    rate_start_ms_ = now;
  }
  const auto buffer = frame.video_frame_buffer();
  if (buffer->type() == webrtc::VideoFrameBuffer::Type::kNV12) {
    // v4：NV12 直接写紧凑 Y + UV，不再解交织。
    const webrtc::NV12BufferInterface* nv12 = buffer->GetNV12();
    if (nv12 == nullptr) return;
    const int width = nv12->width();
    const int height = nv12->height();
    const int half_h = (height + 1) / 2;
    const uint32_t frame_len =
        static_cast<uint32_t>(width * height + width * half_h);
    if (frame_len > channel_->slot_data_bytes()) {
      RTC_LOG(LS_WARNING) << "ShmVideoSink: NV12 frame too large " << width
                          << "x" << height << " (" << frame_len << " bytes)";
      return;
    }
    std::vector<uint8_t> data(frame_len);
    uint8_t* dst = data.data();
    const uint8_t* src = nv12->DataY();
    for (int row = 0; row < height; ++row) {
      std::memcpy(dst, src, width);
      dst += width;
      src += nv12->StrideY();
    }
    src = nv12->DataUV();
    for (int row = 0; row < half_h; ++row) {
      std::memcpy(dst, src, width);
      dst += width;
      src += nv12->StrideUV();
    }
    ShmFrameHeader head{};
    const int64_t ntp = frame.ntp_time_ms();
    head.ntp_time_ms = (ntp < 0) ? 0 : static_cast<uint64_t>(ntp);
    head.frame_len = frame_len;
    head.width = static_cast<uint16_t>(width);
    head.height = static_cast<uint16_t>(height);
    head.format = static_cast<uint8_t>(ShmPixelFormat::kNV12);
    head.rotation = static_cast<uint8_t>(frame.rotation());
    head.flags = (ntp < 0) ? kShmFlagNtpUnset : 0;
    // P3b：先把同一帧发布到 daemon DMA 池，再 SubmitFrame 触发首帧回调。
    // 顺序反了的话，首帧 video_render 事件里 relay socket 还没创建，
    // UI 会先挂 SHM 且之后收不到 DMA 端点事件。
    const char* relay_env = std::getenv("WEBRTC_REMOTE_DMABUF");
    if (relay_env != nullptr && std::strcmp(relay_env, "1") == 0) {
      RemoteDmaRelay* relay = RemoteDmaRelay::Instance();
      if (relay != nullptr) {
        relay->Publish(nv12->DataY(), nv12->StrideY(), nv12->DataUV(),
                       nv12->StrideUV(), width, height);
      }
    }
    channel_->SubmitFrame(head, std::move(data));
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
