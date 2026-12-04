// FFmpeg C API requires raw plane pointers.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunsafe-buffer-usage"

#include "media/nvidia/nvenc_encoder.h"

#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstring>

#include "api/video/encoded_image.h"
#include "api/video/i420_buffer.h"
#include "api/video_codecs/video_codec.h"
#include "media/h265/ffmpeg_api.h"
#include "modules/video_coding/include/video_codec_interface.h"
#include "modules/video_coding/include/video_error_codes.h"
#include "rtc_base/logging.h"
#include "rtc_base/time_utils.h"

namespace webrtc_media {
namespace {
constexpr int kDefaultBitrateBps = 1000000;

int BitrateFromCodec(const webrtc::VideoCodec& codec) {
  if (codec.startBitrate > 0) return codec.startBitrate * 1000;
  if (codec.maxBitrate > 0) return codec.maxBitrate * 1000;
  return kDefaultBitrateBps;
}
}  // namespace

FfmpegNvencEncoder::FfmpegNvencEncoder(const char* codec_name, bool is_h265)
    : is_h265_(is_h265), codec_name_(codec_name) {}

FfmpegNvencEncoder::~FfmpegNvencEncoder() { Close(); }

bool FfmpegNvencEncoder::IsAvailable(const char* codec_name) {
  if (access("/dev/nvidiactl", F_OK) != 0) return false;
  FfmpegApi* api = FfmpegApi::Get();
  return api != nullptr && api->find_encoder_by_name(codec_name) != nullptr;
}

int FfmpegNvencEncoder::InitEncode(const webrtc::VideoCodec* codec_settings,
                                   const Settings&) {
  if (codec_settings == nullptr) return WEBRTC_VIDEO_CODEC_ERR_PARAMETER;
  width_ = static_cast<int>(codec_settings->width);
  height_ = static_cast<int>(codec_settings->height);
  fps_ = codec_settings->maxFramerate > 0
             ? static_cast<int>(codec_settings->maxFramerate)
             : 30;
  bitrate_bps_ = BitrateFromCodec(*codec_settings);
  Close();
  if (!Open(width_, height_, fps_, bitrate_bps_)) {
    return WEBRTC_VIDEO_CODEC_ERROR;
  }
  RTC_LOG(LS_INFO) << "FfmpegNvencEncoder: " << codec_name_ << " " << width_
                   << "x" << height_ << "@" << fps_
                   << " bitrate=" << bitrate_bps_;
  return WEBRTC_VIDEO_CODEC_OK;
}

bool FfmpegNvencEncoder::Open(int width, int height, int fps,
                              int bitrate_bps) {
  Close();
  FfmpegApi* api = FfmpegApi::Get();
  if (api == nullptr || !IsAvailable(codec_name_)) return false;
  const AVCodec* codec = api->find_encoder_by_name(codec_name_);
  if (codec == nullptr) return false;
  ctx_ = api->alloc_context3(codec);
  if (ctx_ == nullptr) return false;
  ctx_->width = width;
  ctx_->height = height;
  ctx_->time_base = AVRational{1, fps};
  ctx_->framerate = AVRational{fps, 1};
  ctx_->gop_size = std::max(1, fps * 2);
  ctx_->max_b_frames = 0;
  ctx_->pix_fmt = AV_PIX_FMT_YUV420P;
  ctx_->bit_rate = bitrate_bps;
  ctx_->rc_max_rate = bitrate_bps;
  ctx_->rc_buffer_size = std::max(1, bitrate_bps / 2);
  ctx_->profile = is_h265_ ? AV_PROFILE_HEVC_MAIN : AV_PROFILE_H264_HIGH;
  ctx_->flags |= AV_CODEC_FLAG_LOW_DELAY;
  ctx_->thread_count = 0;
  // NVENC ultra-low-latency 并且禁用 B 帧；参数对不支持的 FFmpeg 版本会返回
  // 错误，但不会影响后续 open。
  api->opt_set(ctx_->priv_data, "preset", "p4", 0);
  api->opt_set(ctx_->priv_data, "tune", "ull", 0);
  api->opt_set(ctx_->priv_data, "rc", "cbr", 0);
  api->opt_set(ctx_->priv_data, "delay", "0", 0);
  api->opt_set(ctx_->priv_data, "zerolatency", "1", 0);
  api->opt_set(ctx_->priv_data, "bf", "0", 0);
  if (api->open2(ctx_, codec, nullptr) < 0) {
    RTC_LOG(LS_ERROR) << "FfmpegNvencEncoder: avcodec_open2 failed for "
                      << codec_name_;
    api->free_context(&ctx_);
    return false;
  }
  av_frame_ = api->frame_alloc();
  packet_ = api->packet_alloc();
  if (av_frame_ == nullptr || packet_ == nullptr) {
    Close();
    return false;
  }
  av_frame_->format = AV_PIX_FMT_YUV420P;
  av_frame_->width = width;
  av_frame_->height = height;
  if (api->frame_get_buffer(av_frame_, 0) < 0) {
    Close();
    return false;
  }
  last_open_ms_ = webrtc::TimeMillis();
  last_reopen_ms_ = last_open_ms_;
  reinit_pending_ = false;
  return true;
}

void FfmpegNvencEncoder::Close() {
  FfmpegApi* api = FfmpegApi::Get();
  if (api == nullptr) {
    ctx_ = nullptr;
    av_frame_ = nullptr;
    packet_ = nullptr;
    return;
  }
  if (av_frame_ != nullptr) api->frame_free(&av_frame_);
  if (packet_ != nullptr) api->packet_free(&packet_);
  if (ctx_ != nullptr) api->free_context(&ctx_);
}

int32_t FfmpegNvencEncoder::RegisterEncodeCompleteCallback(
    webrtc::EncodedImageCallback* callback) {
  callback_ = callback;
  return WEBRTC_VIDEO_CODEC_OK;
}

int32_t FfmpegNvencEncoder::Release() {
  Close();
  return WEBRTC_VIDEO_CODEC_OK;
}

int32_t FfmpegNvencEncoder::Encode(
    const webrtc::VideoFrame& frame,
    const std::vector<webrtc::VideoFrameType>* frame_types) {
  const int frame_width = static_cast<int>(frame.width());
  const int frame_height = static_cast<int>(frame.height());
  bool force_key = false;
  if (frame_types != nullptr) {
    force_key = std::find(frame_types->begin(), frame_types->end(),
                          webrtc::VideoFrameType::kVideoFrameKey) !=
                frame_types->end();
  }
  if (ctx_ == nullptr || frame_width != width_ || frame_height != height_) {
    width_ = frame_width;
    height_ = frame_height;
    if (!Open(width_, height_, fps_, bitrate_bps_)) {
      return WEBRTC_VIDEO_CODEC_ERROR;
    }
    force_key = true;
  } else if (reinit_pending_ &&
             webrtc::TimeMillis() - last_reopen_ms_ >= 1000) {
    if (!Open(width_, height_, fps_, bitrate_bps_)) {
      return WEBRTC_VIDEO_CODEC_ERROR;
    }
    force_key = true;
  }
  return EncodeFrame(frame, force_key);
}

int32_t FfmpegNvencEncoder::EncodeFrame(const webrtc::VideoFrame& frame,
                                        bool force_key) {
  FfmpegApi* api = FfmpegApi::Get();
  if (api == nullptr || ctx_ == nullptr) {
    return WEBRTC_VIDEO_CODEC_ERROR;
  }
  webrtc::scoped_refptr<webrtc::I420BufferInterface> i420 =
      frame.video_frame_buffer()->ToI420();
  if (i420 == nullptr) return WEBRTC_VIDEO_CODEC_ERROR;
  if (api->frame_make_writable(av_frame_) < 0) {
    return WEBRTC_VIDEO_CODEC_ERROR;
  }
  for (int plane = 0; plane < 3; ++plane) {
    const uint8_t* src = plane == 0 ? i420->DataY()
                          : plane == 1 ? i420->DataU()
                                       : i420->DataV();
    const int src_stride = plane == 0 ? i420->StrideY()
                           : plane == 1 ? i420->StrideU()
                                        : i420->StrideV();
    const int plane_height = plane == 0 ? height_ : (height_ + 1) / 2;
    const int plane_width = plane == 0 ? width_ : (width_ + 1) / 2;
    for (int row = 0; row < plane_height; ++row) {
      std::memcpy(av_frame_->data[plane] +
                      static_cast<size_t>(row) * av_frame_->linesize[plane],
                  src + static_cast<size_t>(row) * src_stride, plane_width);
    }
  }
  av_frame_->pts = pts_++;
  av_frame_->pict_type =
      force_key ? AV_PICTURE_TYPE_I : AV_PICTURE_TYPE_NONE;
  const int64_t start_ms = webrtc::TimeMillis();
  int ret = api->send_frame(ctx_, av_frame_);
  if (ret < 0 && ret != AVERROR(EAGAIN)) {
    RTC_LOG(LS_ERROR) << "FfmpegNvencEncoder: send_frame failed " << ret;
    return WEBRTC_VIDEO_CODEC_ERROR;
  }
  while (true) {
    ret = api->receive_packet(ctx_, packet_);
    if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) break;
    if (ret < 0) {
      RTC_LOG(LS_ERROR) << "FfmpegNvencEncoder: receive_packet failed " << ret;
      return WEBRTC_VIDEO_CODEC_ERROR;
    }
    webrtc::EncodedImage image;
    image.SetEncodedData(webrtc::EncodedImageBuffer::Create(
        packet_->data, static_cast<size_t>(packet_->size)));
    image.SetRtpTimestamp(frame.rtp_timestamp());
    image.capture_time_ms_ = frame.render_time_ms();
    const bool key = (packet_->flags & AV_PKT_FLAG_KEY) != 0 || force_key;
    image.SetFrameType(key ? webrtc::VideoFrameType::kVideoFrameKey
                           : webrtc::VideoFrameType::kVideoFrameDelta);
    image.SetEncodeTime(start_ms, webrtc::TimeMillis());
    if (callback_ != nullptr) {
      webrtc::CodecSpecificInfo info;
      info.codecType = is_h265_ ? webrtc::kVideoCodecH265
                                : webrtc::kVideoCodecH264;
      info.end_of_picture = true;
      callback_->OnEncodedImage(image, &info);
    }
    api->packet_unref(packet_);
  }
  return WEBRTC_VIDEO_CODEC_OK;
}

void FfmpegNvencEncoder::SetRates(const RateControlParameters& parameters) {
  const int bps = static_cast<int>(parameters.target_bitrate.get_sum_bps());
  const int new_fps =
      parameters.framerate_fps > 0.0
          ? static_cast<int>(std::lround(parameters.framerate_fps))
          : fps_;
  if (bps > 0) {
    const int old = std::max(1, bitrate_bps_);
    const double ratio = static_cast<double>(bps) / old;
    bitrate_bps_ = bps;
    if (ratio < 0.7 || ratio > 1.3) reinit_pending_ = true;
  }
  if (new_fps > 0 && new_fps != fps_) {
    fps_ = std::clamp(new_fps, 1, 120);
    reinit_pending_ = true;
  }
}

webrtc::VideoEncoder::EncoderInfo FfmpegNvencEncoder::GetEncoderInfo() const {
  EncoderInfo info;
  info.implementation_name =
      is_h265_ ? "FFmpeg NVENC HEVC" : "FFmpeg NVENC H264";
  info.scaling_settings = ScalingSettings::kOff;
  info.requested_resolution_alignment = 2;
  info.has_trusted_rate_controller = true;
  info.is_hardware_accelerated = true;
  info.supports_simulcast = false;
  return info;
}

}  // namespace webrtc_media

#pragma clang diagnostic pop
