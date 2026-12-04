#include "media/video_codec.h"

#include <atomic>
#include <cstdlib>
#include <string>

#include "api/audio_codecs/builtin_audio_decoder_factory.h"
#include "api/audio_codecs/builtin_audio_encoder_factory.h"
#include "api/enable_media.h"
#include "api/video/video_frame.h"
#include "api/video_codecs/video_decoder_factory_template.h"
#include "api/video_codecs/video_decoder_factory_template_libvpx_vp8_adapter.h"
#include "api/video_codecs/video_decoder_factory_template_open_h264_adapter.h"
#include "api/video_codecs/video_encoder_factory_template.h"
#include "api/video_codecs/video_encoder_factory_template_libvpx_vp8_adapter.h"
#include "api/video_codecs/video_encoder_factory_template_open_h264_adapter.h"
#include "media/rockchip/video_codec_rockchip.h"
#if !defined(__aarch64__)
#include "media/h265/ffmpeg_h265_adapters.h"
#include "media/nvidia/nvidia_adapters.h"
#endif
#include "rtc_base/logging.h"
#include "rtc_base/time_utils.h"

namespace webrtc_media {

namespace {

// 远端视频帧计数 sink（只计数 + 打日志，不渲染）。
class RemoteVideoFrameCounter
    : public webrtc::VideoSinkInterface<webrtc::VideoFrame> {
 public:
  void OnFrame(const webrtc::VideoFrame& frame) override {
    // 该 sink 跨远端轨复用，旧轨/新轨的解码线程可能短暂并发回调。
    const int64_t now = webrtc::TimeMillis();
    ++rate_frames_;
    if (rate_start_ms_ == 0) {
      rate_start_ms_ = now;
    } else if (now - rate_start_ms_ >= 1000) {
      RTC_LOG(LS_INFO) << "RemoteVideoCounter fps="
                       << rate_frames_ * 1000.0 / (now - rate_start_ms_)
                       << " " << frame.width() << "x" << frame.height()
                       << " ntp_ms=" << frame.ntp_time_ms();
      rate_frames_ = 0;
      rate_start_ms_ = now;
    }
  }

 private:
  uint64_t rate_frames_ = 0;
  int64_t rate_start_ms_ = 0;
};

}  // namespace

std::unique_ptr<webrtc::VideoSinkInterface<webrtc::VideoFrame>>
CreateRemoteVideoFrameCounter() {
  return std::make_unique<RemoteVideoFrameCounter>();
}

void ConfigureVideoCodecs(webrtc::PeerConnectionFactoryDependencies& deps) {
  deps.audio_encoder_factory = webrtc::CreateBuiltinAudioEncoderFactory();
  deps.audio_decoder_factory = webrtc::CreateBuiltinAudioDecoderFactory();
  // 可回退的编码器选择：auto（默认）| h264_mpp | h264_sw | vp8。
  // 环境变量只在建 PeerConnectionFactory 时读取，切换需重启 daemon。
  const char* mode_env = std::getenv("WEBRTC_VIDEO_CODEC");
  const std::string mode = mode_env ? mode_env : "auto";
  auto make_sw_encoder = [&]() {
    if (mode == "vp8") {
      return std::unique_ptr<webrtc::VideoEncoderFactory>(
          new webrtc::VideoEncoderFactoryTemplate<
              webrtc::LibvpxVp8EncoderTemplateAdapter>());
    }
#if !defined(__aarch64__)
    // NVIDIA NVENC 优先；auto 时 H265 → H264 → 软编。
    if (mode == "h265_nvenc") {
      return std::unique_ptr<webrtc::VideoEncoderFactory>(
          new webrtc::VideoEncoderFactoryTemplate<
              webrtc_media::FfmpegNvencH265EncoderTemplateAdapter,
              webrtc_media::FfmpegH265EncoderTemplateAdapter,
              webrtc::OpenH264EncoderTemplateAdapter,
              webrtc::LibvpxVp8EncoderTemplateAdapter>());
    }
    if (mode == "h264_nvenc") {
      return std::unique_ptr<webrtc::VideoEncoderFactory>(
          new webrtc::VideoEncoderFactoryTemplate<
              webrtc_media::FfmpegNvencH264EncoderTemplateAdapter,
              webrtc::OpenH264EncoderTemplateAdapter,
              webrtc::LibvpxVp8EncoderTemplateAdapter>());
    }
    if (mode == "auto" &&
        webrtc_media::FfmpegNvencEncoder::IsAvailable("hevc_nvenc")) {
      return std::unique_ptr<webrtc::VideoEncoderFactory>(
          new webrtc::VideoEncoderFactoryTemplate<
              webrtc_media::FfmpegNvencH265EncoderTemplateAdapter,
              webrtc_media::FfmpegNvencH264EncoderTemplateAdapter,
              webrtc_media::FfmpegH265EncoderTemplateAdapter,
              webrtc::OpenH264EncoderTemplateAdapter,
              webrtc::LibvpxVp8EncoderTemplateAdapter>());
    }
    if (mode == "auto" &&
        webrtc_media::FfmpegNvencEncoder::IsAvailable("h264_nvenc")) {
      return std::unique_ptr<webrtc::VideoEncoderFactory>(
          new webrtc::VideoEncoderFactoryTemplate<
              webrtc_media::FfmpegNvencH264EncoderTemplateAdapter,
              webrtc_media::FfmpegH265EncoderTemplateAdapter,
              webrtc::OpenH264EncoderTemplateAdapter,
              webrtc::LibvpxVp8EncoderTemplateAdapter>());
    }
    // 默认 auto / h265：H265 优先，H264/VP8 兜底；FFmpeg 不可用时自动省略 H265。
    if (mode != "h264_sw" && !mode.empty() &&
        webrtc_media::FfmpegH265Encoder::IsAvailable()) {
      return std::unique_ptr<webrtc::VideoEncoderFactory>(
          new webrtc::VideoEncoderFactoryTemplate<
              webrtc_media::FfmpegH265EncoderTemplateAdapter,
              webrtc::OpenH264EncoderTemplateAdapter,
              webrtc::LibvpxVp8EncoderTemplateAdapter>());
    }
#endif
    return std::unique_ptr<webrtc::VideoEncoderFactory>(
        new webrtc::VideoEncoderFactoryTemplate<
            webrtc::OpenH264EncoderTemplateAdapter,
            webrtc::LibvpxVp8EncoderTemplateAdapter>());
  };
  auto make_sw_decoder = [&]() {
    if (mode == "vp8") {
      return std::unique_ptr<webrtc::VideoDecoderFactory>(
          new webrtc::VideoDecoderFactoryTemplate<
              webrtc::LibvpxVp8DecoderTemplateAdapter>());
    }
#if !defined(__aarch64__)
    if (mode == "h265_nvenc") {
      return std::unique_ptr<webrtc::VideoDecoderFactory>(
          new webrtc::VideoDecoderFactoryTemplate<
              webrtc_media::FfmpegNvdecH265DecoderTemplateAdapter,
              webrtc_media::FfmpegH265DecoderTemplateAdapter,
              webrtc::OpenH264DecoderTemplateAdapter,
              webrtc::LibvpxVp8DecoderTemplateAdapter>());
    }
    if (mode == "h264_nvenc") {
      return std::unique_ptr<webrtc::VideoDecoderFactory>(
          new webrtc::VideoDecoderFactoryTemplate<
              webrtc_media::FfmpegNvdecH264DecoderTemplateAdapter,
              webrtc::OpenH264DecoderTemplateAdapter,
              webrtc::LibvpxVp8DecoderTemplateAdapter>());
    }
    if (mode == "auto" &&
        webrtc_media::FfmpegNvdecDecoder::IsAvailable("hevc_cuvid")) {
      return std::unique_ptr<webrtc::VideoDecoderFactory>(
          new webrtc::VideoDecoderFactoryTemplate<
              webrtc_media::FfmpegNvdecH265DecoderTemplateAdapter,
              webrtc_media::FfmpegNvdecH264DecoderTemplateAdapter,
              webrtc_media::FfmpegH265DecoderTemplateAdapter,
              webrtc::OpenH264DecoderTemplateAdapter,
              webrtc::LibvpxVp8DecoderTemplateAdapter>());
    }
    if (mode == "auto" &&
        webrtc_media::FfmpegNvdecDecoder::IsAvailable("h264_cuvid")) {
      return std::unique_ptr<webrtc::VideoDecoderFactory>(
          new webrtc::VideoDecoderFactoryTemplate<
              webrtc_media::FfmpegNvdecH264DecoderTemplateAdapter,
              webrtc_media::FfmpegH265DecoderTemplateAdapter,
              webrtc::OpenH264DecoderTemplateAdapter,
              webrtc::LibvpxVp8DecoderTemplateAdapter>());
    }
    if (mode != "h264_sw" && !mode.empty() &&
        webrtc_media::FfmpegH265Decoder::IsAvailable()) {
      return std::unique_ptr<webrtc::VideoDecoderFactory>(
          new webrtc::VideoDecoderFactoryTemplate<
              webrtc_media::FfmpegH265DecoderTemplateAdapter,
              webrtc::OpenH264DecoderTemplateAdapter,
              webrtc::LibvpxVp8DecoderTemplateAdapter>());
    }
#endif
    return std::unique_ptr<webrtc::VideoDecoderFactory>(
        new webrtc::VideoDecoderFactoryTemplate<
            webrtc::OpenH264DecoderTemplateAdapter,
            webrtc::LibvpxVp8DecoderTemplateAdapter>());
  };

  if (mode == "vp8" || mode == "h264_sw") {
    deps.video_encoder_factory = make_sw_encoder();
    deps.video_decoder_factory = make_sw_decoder();
    RTC_LOG(LS_INFO) << "Video codec mode=" << mode << " (software)";
  } else {
    // Rockchip 平台优先用 MPP 硬件工厂（arm64）；x64 返回 nullptr。
    deps.video_encoder_factory = CreateRockchipEncoderFactory();
    deps.video_decoder_factory = CreateRockchipDecoderFactory();
    if (!deps.video_encoder_factory) {
      deps.video_encoder_factory = make_sw_encoder();
    }
    if (!deps.video_decoder_factory) {
      deps.video_decoder_factory = make_sw_decoder();
    }
    RTC_LOG(LS_INFO) << "Video codec mode=" << mode;
  }
  webrtc::EnableMedia(deps);
}

}  // namespace webrtc_media
