#ifndef APPS_WEBRTC_CLIENT_MEDIA_H265_FFMPEG_API_H_
#define APPS_WEBRTC_CLIENT_MEDIA_H265_FFMPEG_API_H_

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/opt.h>
}

namespace webrtc_media {

// 用 dlopen(RTLD_DEEPBIND) 加载宿主 libavcodec，避免与 WebRTC 自带的
// 静态 FFmpeg 符号冲突（WebRTC 内置 avcodec_find_encoder_by_name 不含 libx265）。
struct FfmpegApi {
  void* handle = nullptr;

  const AVCodec* (*find_encoder_by_name)(const char*) = nullptr;
  const AVCodec* (*find_decoder_by_name)(const char*) = nullptr;
  AVCodecContext* (*alloc_context3)(const AVCodec*) = nullptr;
  void (*free_context)(AVCodecContext**) = nullptr;
  int (*open2)(AVCodecContext*, const AVCodec*, AVDictionary**) = nullptr;

  int (*send_frame)(AVCodecContext*, const AVFrame*) = nullptr;
  int (*receive_packet)(AVCodecContext*, AVPacket*) = nullptr;
  int (*send_packet)(AVCodecContext*, const AVPacket*) = nullptr;
  int (*receive_frame)(AVCodecContext*, AVFrame*) = nullptr;

  AVFrame* (*frame_alloc)() = nullptr;
  void (*frame_free)(AVFrame**) = nullptr;
  void (*frame_unref)(AVFrame*) = nullptr;
  int (*frame_get_buffer)(AVFrame*, int) = nullptr;
  int (*frame_make_writable)(AVFrame*) = nullptr;

  AVPacket* (*packet_alloc)() = nullptr;
  void (*packet_free)(AVPacket**) = nullptr;
  void (*packet_unref)(AVPacket*) = nullptr;
  int (*new_packet)(AVPacket*, int) = nullptr;

  int (*opt_set)(void*, const char*, const char*, int) = nullptr;

  static FfmpegApi* Get();
};

}  // namespace webrtc_media

#endif  // APPS_WEBRTC_CLIENT_MEDIA_H265_FFMPEG_API_H_
