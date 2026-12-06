// FFmpeg C API requires raw plane pointers.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunsafe-buffer-usage"

#include "media/nvidia/nvdec_decoder.h"

#include <unistd.h>

#include <cstring>
#include <optional>

#include "api/video/i420_buffer.h"
#include "api/video/nv12_buffer.h"
#include "api/video/video_frame.h"
#include "media/h265/ffmpeg_api.h"
#include "media/h265/ffmpeg_h265_decoder.h"
#include "modules/video_coding/include/video_error_codes.h"
#include "rtc_base/logging.h"
#include "rtc_base/time_utils.h"

namespace webrtc_media {

FfmpegNvdecDecoder::FfmpegNvdecDecoder(const char* codec_name, bool is_h265)
    : is_h265_(is_h265), codec_name_(codec_name) {}

FfmpegNvdecDecoder::~FfmpegNvdecDecoder() { Close(); }

bool FfmpegNvdecDecoder::IsAvailable(const char* codec_name) {
  if (access("/dev/nvidiactl", F_OK) != 0) return false;
  FfmpegApi* api = FfmpegApi::Get();
  return api != nullptr && api->find_decoder_by_name(codec_name) != nullptr;
}

bool FfmpegNvdecDecoder::Configure(const Settings&) {
  Close();
  FfmpegApi* api = FfmpegApi::Get();
  if (api == nullptr || !IsAvailable(codec_name_)) return false;
  const AVCodec* codec = api->find_decoder_by_name(codec_name_);
  if (codec == nullptr) return false;
  ctx_ = api->alloc_context3(codec);
  if (ctx_ == nullptr) return false;
  ctx_->thread_count = 0;
  ctx_->flags2 |= AV_CODEC_FLAG2_FAST;
  if (api->open2(ctx_, codec, nullptr) < 0) {
    RTC_LOG(LS_ERROR) << "FfmpegNvdecDecoder: avcodec_open2 failed for "
                      << codec_name_ << ", falling back to software";
    api->free_context(&ctx_);
    ctx_ = nullptr;
    // NVDEC 对 960x540/640x360 等非 16 对齐高度会 open2 失败；
    // H265 回退到 FFmpeg 软件解码，保证 PC 预览不黑屏。
    if (is_h265_) {
      fallback_ = std::make_unique<FfmpegH265Decoder>();
      if (fallback_->Configure(Settings{})) {
        if (callback_ != nullptr) {
          fallback_->RegisterDecodeCompleteCallback(callback_);
        }
        RTC_LOG(LS_INFO) << "FfmpegNvdecDecoder: software HEVC fallback active";
        return true;
      }
    }
    return false;
  }
  frame_ = api->frame_alloc();
  packet_ = api->packet_alloc();
  if (frame_ == nullptr || packet_ == nullptr) {
    Close();
    return false;
  }
  RTC_LOG(LS_INFO) << "FfmpegNvdecDecoder: " << codec_name_;
  return true;
}

int32_t FfmpegNvdecDecoder::Decode(const webrtc::EncodedImage& input_image,
                                   int64_t render_time_ms) {
  if (fallback_) return fallback_->Decode(input_image, render_time_ms);
  FfmpegApi* api = FfmpegApi::Get();
  if (api == nullptr || ctx_ == nullptr || packet_ == nullptr) {
    return WEBRTC_VIDEO_CODEC_UNINITIALIZED;
  }
  api->packet_unref(packet_);
  const int size = static_cast<int>(input_image.size());
  if (api->new_packet(packet_, size) < 0) return WEBRTC_VIDEO_CODEC_ERROR;
  std::memcpy(packet_->data, input_image.data(), size);
  const int ret = api->send_packet(ctx_, packet_);
  if (ret < 0 && ret != AVERROR(EAGAIN)) {
    RTC_LOG(LS_WARNING) << "FfmpegNvdecDecoder: send_packet failed " << ret;
    return WEBRTC_VIDEO_CODEC_ERROR;
  }
  while (true) {
    const int got = api->receive_frame(ctx_, frame_);
    if (got == AVERROR(EAGAIN) || got == AVERROR_EOF) break;
    if (got < 0) {
      RTC_LOG(LS_WARNING) << "FfmpegNvdecDecoder: receive_frame failed " << got;
      return WEBRTC_VIDEO_CODEC_ERROR;
    }
    if (!EmitFrame(input_image, render_time_ms)) {
      api->frame_unref(frame_);
      return WEBRTC_VIDEO_CODEC_ERROR;
    }
    api->frame_unref(frame_);
  }
  return WEBRTC_VIDEO_CODEC_OK;
}

bool FfmpegNvdecDecoder::EmitFrame(const webrtc::EncodedImage& input_image,
                                   int64_t render_time_ms) {
  const int width = frame_->width;
  const int height = frame_->height;
  if (width <= 0 || height <= 0) return false;
  webrtc::scoped_refptr<webrtc::VideoFrameBuffer> buffer;
  if (frame_->format == AV_PIX_FMT_NV12) {
    auto nv12 = webrtc::NV12Buffer::Create(width, height);
    for (int row = 0; row < height; ++row) {
      std::memcpy(nv12->MutableDataY() +
                      static_cast<size_t>(row) * nv12->StrideY(),
                  frame_->data[0] +
                      static_cast<size_t>(row) * frame_->linesize[0],
                  width);
    }
    const int uv_height = (height + 1) / 2;
    for (int row = 0; row < uv_height; ++row) {
      std::memcpy(nv12->MutableDataUV() +
                      static_cast<size_t>(row) * nv12->StrideUV(),
                  frame_->data[1] +
                      static_cast<size_t>(row) * frame_->linesize[1],
                  width);
    }
    buffer = nv12;
  } else if (frame_->format == AV_PIX_FMT_YUV420P) {
    auto i420 = webrtc::I420Buffer::Create(width, height);
    for (int plane = 0; plane < 3; ++plane) {
      const int plane_height = plane == 0 ? height : (height + 1) / 2;
      const int plane_width = plane == 0 ? width : (width + 1) / 2;
      const uint8_t* src = frame_->data[plane];
      uint8_t* dst = plane == 0 ? i420->MutableDataY()
                                : plane == 1 ? i420->MutableDataU()
                                             : i420->MutableDataV();
      const int dst_stride = plane == 0 ? i420->StrideY()
                                        : plane == 1 ? i420->StrideU()
                                                     : i420->StrideV();
      for (int row = 0; row < plane_height; ++row) {
        std::memcpy(dst + static_cast<size_t>(row) * dst_stride,
                    src + static_cast<size_t>(row) * frame_->linesize[plane],
                    plane_width);
      }
    }
    buffer = i420;
  } else {
    RTC_LOG(LS_WARNING) << "FfmpegNvdecDecoder: unsupported pixel format "
                        << frame_->format;
    return false;
  }
  webrtc::VideoFrame decoded =
      webrtc::VideoFrame::Builder()
          .set_video_frame_buffer(buffer)
          .set_rtp_timestamp(input_image.RtpTimestamp())
          .set_ntp_time_ms(input_image.NtpTimeMs())
          .set_timestamp_us(webrtc::TimeMicros())
          .build();
  if (callback_ != nullptr) {
    // render_time_ms 不是 decode time；让 generic_decoder 用 decode_start
    // 自行计算，否则 total_decode_time 会被写成异常大值。
    callback_->Decoded(decoded, std::nullopt, std::nullopt);
  }
  return true;
}

int32_t FfmpegNvdecDecoder::RegisterDecodeCompleteCallback(
    webrtc::DecodedImageCallback* callback) {
  callback_ = callback;
  if (fallback_) fallback_->RegisterDecodeCompleteCallback(callback);
  return WEBRTC_VIDEO_CODEC_OK;
}

int32_t FfmpegNvdecDecoder::Release() {
  Close();
  if (fallback_) {
    fallback_->Release();
    fallback_.reset();
  }
  return WEBRTC_VIDEO_CODEC_OK;
}

webrtc::VideoDecoder::DecoderInfo FfmpegNvdecDecoder::GetDecoderInfo() const {
  if (fallback_) return fallback_->GetDecoderInfo();
  DecoderInfo info;
  info.implementation_name =
      is_h265_ ? "FFmpeg NVDEC HEVC" : "FFmpeg NVDEC H264";
  info.is_hardware_accelerated = true;
  return info;
}

void FfmpegNvdecDecoder::Close() {
  FfmpegApi* api = FfmpegApi::Get();
  if (api == nullptr) {
    frame_ = nullptr;
    packet_ = nullptr;
    ctx_ = nullptr;
    return;
  }
  if (frame_ != nullptr) api->frame_free(&frame_);
  if (packet_ != nullptr) api->packet_free(&packet_);
  if (ctx_ != nullptr) api->free_context(&ctx_);
}

}  // namespace webrtc_media

#pragma clang diagnostic pop
