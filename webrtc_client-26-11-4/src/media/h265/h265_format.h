#ifndef APPS_WEBRTC_CLIENT_MEDIA_H265_H265_FORMAT_H_
#define APPS_WEBRTC_CLIENT_MEDIA_H265_H265_FORMAT_H_

#include <string>
#include <vector>

#include "api/video_codecs/sdp_video_format.h"

namespace webrtc_media {

// 两端（PC FFmpeg / 板卡 MPP）必须宣告完全相同的 H265 level 集合：
// WebRTC 协商 H265 时 answer level 取 min(本地, 对端 offer)，解码器工厂
// 又按 name+parameters 精确匹配；任一 level 缺失都会在 reoffer 后退回
// NullVideoDecoder（PC 黑屏）。186（6.2）放最前，覆盖 2592x1944。
inline std::vector<webrtc::SdpVideoFormat> H265SdpFormats() {
  const char* levels[] = {"186", "93", "120", "123", "150",
                          "153", "156", "180", "183"};
  std::vector<webrtc::SdpVideoFormat> formats;
  formats.reserve(sizeof(levels) / sizeof(levels[0]));
  for (const char* level : levels) {
    formats.emplace_back(
        std::string("H265"),
        webrtc::CodecParameterMap{{"level-id", level}, {"tx-mode", "SRST"}});
  }
  return formats;
}

// 首选格式（186）：SDP 里第一个 H265。
inline webrtc::SdpVideoFormat H265SdpFormat() {
  return H265SdpFormats().front();
}

}  // namespace webrtc_media

#endif  // APPS_WEBRTC_CLIENT_MEDIA_H265_H265_FORMAT_H_
