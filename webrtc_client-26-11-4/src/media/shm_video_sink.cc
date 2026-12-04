#include "media/shm_video_sink.h"

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunsafe-buffer-usage"
#pragma clang diagnostic ignored "-Wunsafe-buffer-usage"

#include <atomic>
#include <cstring>
#include <vector>
#include <chrono>

#include <cstdlib>
#include <cstring>

#include "api/video/i420_buffer.h"
#include "api/video/nv12_buffer.h"
#include "media/rockchip/remote_dma_relay.h"
#include "rtc_base/logging.h"
#include "rtc_base/time_utils.h"
#include "system_wrappers/include/ntp_time.h"

namespace webrtc_media {
namespace {
uint64_t MonotonicMs() {
  return static_cast<uint64_t>(std::chrono::duration_cast<
      std::chrono::milliseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count());
}

struct FrameTiming {
  int64_t capture_ntp_ms = 0;
  uint64_t recv_first_ms = 0;
  uint64_t recv_last_ms = 0;
  uint64_t decode_start_ms = 0;
  uint64_t decode_finish_ms = 0;
};

// 优先用 RTP Absolute Capture Time（不依赖 RTCP SR），回退到 ntp_time_ms。
FrameTiming ExtractFrameTiming(const webrtc::VideoFrame& frame) {
  FrameTiming t;
  t.capture_ntp_ms = frame.ntp_time_ms();
  const auto& infos = frame.packet_infos();
  if (!infos.empty()) {
    t.recv_first_ms = static_cast<uint64_t>(infos.front().receive_time().ms());
    t.recv_last_ms = static_cast<uint64_t>(infos.back().receive_time().ms());
    for (const auto& pi : infos) {
      if (!pi.absolute_capture_time().has_value()) continue;
      t.capture_ntp_ms =
          webrtc::NtpTime(
              pi.absolute_capture_time()->absolute_capture_timestamp).ToMs();
      if (pi.local_capture_clock_offset().has_value()) {
        t.capture_ntp_ms += pi.local_capture_clock_offset()->ms();
      }
      break;
    }
  }
  if (frame.processing_time().has_value()) {
    t.decode_start_ms =
        static_cast<uint64_t>(frame.processing_time()->start.ms());
    t.decode_finish_ms =
        static_cast<uint64_t>(frame.processing_time()->finish.ms());
  }
  return t;
}
}  // namespace

ShmVideoSink::ShmVideoSink(ShmVideoChannel* channel, std::string label)
    : channel_(channel), label_(std::move(label)) {}

void ShmVideoSink::OnFrame(const webrtc::VideoFrame& frame) {
  if (channel_ == nullptr || stopped_.load()) {
    return;
  }
  const FrameTiming timing = ExtractFrameTiming(frame);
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
    const int64_t ntp = timing.capture_ntp_ms;
    head.ntp_time_ms = (ntp < 0) ? 0 : static_cast<uint64_t>(ntp);
    head.frame_len = frame_len;
    head.width = static_cast<uint16_t>(width);
    head.height = static_cast<uint16_t>(height);
    head.format = static_cast<uint8_t>(ShmPixelFormat::kNV12);
    head.rotation = static_cast<uint8_t>(frame.rotation());
    head.flags = (ntp < 0) ? kShmFlagNtpUnset : 0;
    head.write_time_ms = MonotonicMs();
    head.frame_id = static_cast<uint64_t>(frame.rtp_timestamp());
    head.decode_done_ms = timing.decode_finish_ms > 0
                              ? timing.decode_finish_ms
                              : head.write_time_ms;
    head.recv_first_ms = timing.recv_first_ms;
    head.recv_last_ms = timing.recv_last_ms;
    head.decode_start_ms = timing.decode_start_ms;
    head.decode_finish_ms = timing.decode_finish_ms;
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
  // 合成源等场景 ntp 为 -1，不能直接塞进 uint64。
  const int64_t ntp = timing.capture_ntp_ms;
  head.ntp_time_ms = (ntp < 0) ? 0 : static_cast<uint64_t>(ntp);
  head.frame_len = frame_len;
  head.width = static_cast<uint16_t>(width);
  head.height = static_cast<uint16_t>(height);
  head.format = static_cast<uint8_t>(ShmPixelFormat::kI420);
  head.rotation = static_cast<uint8_t>(frame.rotation());
  head.flags = (ntp < 0) ? kShmFlagNtpUnset : 0;
  head.write_time_ms = MonotonicMs();
  head.frame_id = static_cast<uint64_t>(frame.rtp_timestamp());
  head.decode_done_ms = timing.decode_finish_ms > 0
                            ? timing.decode_finish_ms
                            : head.write_time_ms;
  head.recv_first_ms = timing.recv_first_ms;
  head.recv_last_ms = timing.recv_last_ms;
  head.decode_start_ms = timing.decode_start_ms;
  head.decode_finish_ms = timing.decode_finish_ms;
  channel_->SubmitFrame(head, std::move(data));
}

}  // namespace webrtc_media

#pragma GCC diagnostic pop
