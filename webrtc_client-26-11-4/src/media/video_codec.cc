#include "media/video_codec.h"

#include <atomic>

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
#include "rtc_base/logging.h"

namespace webrtc_media {

namespace {

// 远端视频帧计数 sink（只计数 + 打日志，不渲染）。
class RemoteVideoFrameCounter
    : public webrtc::VideoSinkInterface<webrtc::VideoFrame> {
 public:
  void OnFrame(const webrtc::VideoFrame& frame) override {
    // 该 sink 跨远端轨复用，旧轨/新轨的解码线程可能短暂并发回调。
    const int count = count_.fetch_add(1) + 1;
    if (count == 1 || count % 30 == 0) {
      RTC_LOG(LS_INFO) << "Remote video frame #" << count << " "
                       << frame.width() << "x" << frame.height()
                       << " ntp_ms=" << frame.ntp_time_ms();
    }
  }

 private:
  std::atomic<int> count_{0};
};

}  // namespace

std::unique_ptr<webrtc::VideoSinkInterface<webrtc::VideoFrame>>
CreateRemoteVideoFrameCounter() {
  return std::make_unique<RemoteVideoFrameCounter>();
}

void ConfigureVideoCodecs(webrtc::PeerConnectionFactoryDependencies& deps) {
  deps.audio_encoder_factory = webrtc::CreateBuiltinAudioEncoderFactory();
  deps.audio_decoder_factory = webrtc::CreateBuiltinAudioDecoderFactory();
  // Rockchip 平台优先用 MPP 硬件工厂（arm64）；x64 返回 nullptr。
  deps.video_encoder_factory = CreateRockchipEncoderFactory();
  deps.video_decoder_factory = CreateRockchipDecoderFactory();
  if (!deps.video_encoder_factory) {
    deps.video_encoder_factory =
        std::make_unique<webrtc::VideoEncoderFactoryTemplate<
            webrtc::OpenH264EncoderTemplateAdapter,
            webrtc::LibvpxVp8EncoderTemplateAdapter>>();
  }
  if (!deps.video_decoder_factory) {
    deps.video_decoder_factory =
        std::make_unique<webrtc::VideoDecoderFactoryTemplate<
            webrtc::OpenH264DecoderTemplateAdapter,
            webrtc::LibvpxVp8DecoderTemplateAdapter>>();
  }
  webrtc::EnableMedia(deps);
}

}  // namespace webrtc_media
