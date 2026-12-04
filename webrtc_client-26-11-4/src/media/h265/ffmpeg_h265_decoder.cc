// FFmpeg C API requires raw plane pointers.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunsafe-buffer-usage"

#include "media/h265/ffmpeg_h265_decoder.h"

#include <algorithm>
#include <cstring>
#include <optional>

#include "api/video/i420_buffer.h"
#include "api/video/video_frame.h"
#include "media/h265/ffmpeg_api.h"
#include "modules/video_coding/include/video_error_codes.h"
#include "rtc_base/logging.h"
#include "rtc_base/time_utils.h"

namespace webrtc_media {

FfmpegH265Decoder::FfmpegH265Decoder() = default;

FfmpegH265Decoder::~FfmpegH265Decoder() { Close(); }

bool FfmpegH265Decoder::IsAvailable() {
  FfmpegApi* api = FfmpegApi::Get();
  return api != nullptr && api->find_decoder_by_name("hevc") != nullptr;
}

bool FfmpegH265Decoder::Configure(const Settings& settings) {
  Close();
  FfmpegApi* api = FfmpegApi::Get();
  if (api == nullptr) return false;
  const AVCodec* codec = api->find_decoder_by_name("hevc");
  if (codec == nullptr) return false;
  ctx_ = api->alloc_context3(codec);
  if (ctx_ == nullptr) return false;
  // 4K 软解优先吞吐：自动线程数 + 帧/切片级并行；低延迟标志会限制
  // 帧级并行，2592x1944 下只有个位数 fps，因此不启用。
  ctx_->thread_count = 0;
  ctx_->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
  ctx_->flags2 |= AV_CODEC_FLAG2_FAST;
  if (api->open2(ctx_, codec, nullptr) < 0) {
    RTC_LOG(LS_ERROR) << "FfmpegH265Decoder: avcodec_open2 failed";
    api->free_context(&ctx_);
    return false;
  }
  frame_ = api->frame_alloc();
  packet_ = api->packet_alloc();
  if (frame_ == nullptr || packet_ == nullptr) {
    Close();
    return false;
  }
  RTC_LOG(LS_INFO) << "FfmpegH265Decoder: FFmpeg hevc, threads="
                   << ctx_->thread_count;
  return true;
}

int32_t FfmpegH265Decoder::Decode(const webrtc::EncodedImage& input_image,
                                  int64_t render_time_ms) {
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
    RTC_LOG(LS_WARNING) << "FfmpegH265Decoder: send_packet failed " << ret;
    return WEBRTC_VIDEO_CODEC_ERROR;
  }
  while (true) {
    const int got = api->receive_frame(ctx_, frame_);
    if (got == AVERROR(EAGAIN) || got == AVERROR_EOF) break;
    if (got < 0) {
      RTC_LOG(LS_WARNING) << "FfmpegH265Decoder: receive_frame failed " << got;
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

bool FfmpegH265Decoder::EmitFrame(const webrtc::EncodedImage& input_image,
                                  int64_t render_time_ms) {
  const int width = frame_->width;
  const int height = frame_->height;
  if (width <= 0 || height <= 0) return false;
  webrtc::scoped_refptr<webrtc::I420Buffer> buffer =
      webrtc::I420Buffer::Create(width, height);
  if (frame_->format == AV_PIX_FMT_YUV420P) {
    for (int plane = 0; plane < 3; ++plane) {
      const int plane_height = plane == 0 ? height : (height + 1) / 2;
      const int plane_width = plane == 0 ? width : (width + 1) / 2;
      const uint8_t* src = frame_->data[plane];
      uint8_t* dst = plane == 0 ? buffer->MutableDataY()
                                : plane == 1 ? buffer->MutableDataU()
                                             : buffer->MutableDataV();
      const int dst_stride = plane == 0 ? buffer->StrideY()
                                        : plane == 1 ? buffer->StrideU()
                                                     : buffer->StrideV();
      for (int row = 0; row < plane_height; ++row) {
        std::memcpy(dst + static_cast<size_t>(row) * dst_stride,
                    src + static_cast<size_t>(row) * frame_->linesize[plane],
                    plane_width);
      }
    }
  } else if (frame_->format == AV_PIX_FMT_NV12) {
    for (int row = 0; row < height; ++row) {
      std::memcpy(buffer->MutableDataY() +
                      static_cast<size_t>(row) * buffer->StrideY(),
                  frame_->data[0] + static_cast<size_t>(row) *
                                        frame_->linesize[0],
                  width);
    }
    const int uv_height = (height + 1) / 2;
    const int uv_width = (width + 1) / 2;
    for (int row = 0; row < uv_height; ++row) {
      const uint8_t* src = frame_->data[1] +
                           static_cast<size_t>(row) * frame_->linesize[1];
      uint8_t* u = buffer->MutableDataU() +
                   static_cast<size_t>(row) * buffer->StrideU();
      uint8_t* v = buffer->MutableDataV() +
                   static_cast<size_t>(row) * buffer->StrideV();
      for (int col = 0; col < uv_width; ++col) {
        u[col] = src[2 * col];
        v[col] = src[2 * col + 1];
      }
    }
  } else {
    RTC_LOG(LS_WARNING) << "FfmpegH265Decoder: unsupported pixel format "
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
    // render_time_ms 不是 decode time；让 generic_decoder 自行计算。
    callback_->Decoded(decoded, std::nullopt, std::nullopt);
  }
  return true;
}

int32_t FfmpegH265Decoder::RegisterDecodeCompleteCallback(
    webrtc::DecodedImageCallback* callback) {
  callback_ = callback;
  return WEBRTC_VIDEO_CODEC_OK;
}

int32_t FfmpegH265Decoder::Release() {
  Close();
  return WEBRTC_VIDEO_CODEC_OK;
}

webrtc::VideoDecoder::DecoderInfo FfmpegH265Decoder::GetDecoderInfo() const {
  DecoderInfo info;
  info.implementation_name = "FFmpeg HEVC (software)";
  info.is_hardware_accelerated = false;
  return info;
}

void FfmpegH265Decoder::Close() {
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
