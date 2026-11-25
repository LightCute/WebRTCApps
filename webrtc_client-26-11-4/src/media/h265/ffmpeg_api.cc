#include "media/h265/ffmpeg_api.h"

#include <dlfcn.h>

#include "rtc_base/logging.h"

#ifndef RTLD_DEEPBIND
#define RTLD_DEEPBIND 0
#endif

namespace webrtc_media {

namespace {

void* OpenAvcodec() {
  const char* names[] = {"libavcodec.so.62", "libavcodec.so.61",
                         "libavcodec.so.60", "libavcodec.so"};
  for (const char* name : names) {
    void* handle =
        dlopen(name, RTLD_NOW | RTLD_LOCAL | RTLD_DEEPBIND);
    if (handle != nullptr) {
      RTC_LOG(LS_INFO) << "ffmpeg_api: loaded " << name;
      return handle;
    }
  }
  RTC_LOG(LS_WARNING) << "ffmpeg_api: libavcodec not found: " << dlerror();
  return nullptr;
}

template <typename T>
bool LoadSymbol(void* handle, const char* name, T* out) {
  *out = reinterpret_cast<T>(dlsym(handle, name));
  if (*out == nullptr) {
    RTC_LOG(LS_WARNING) << "ffmpeg_api: missing symbol " << name;
    return false;
  }
  return true;
}

}  // namespace

FfmpegApi* FfmpegApi::Get() {
  static FfmpegApi api = [] {
    FfmpegApi result;
    result.handle = OpenAvcodec();
    if (result.handle == nullptr) return result;
    void* h = result.handle;
    bool ok = true;
    ok &= LoadSymbol(h, "avcodec_find_encoder_by_name",
                     &result.find_encoder_by_name);
    ok &= LoadSymbol(h, "avcodec_find_decoder_by_name",
                     &result.find_decoder_by_name);
    ok &= LoadSymbol(h, "avcodec_alloc_context3", &result.alloc_context3);
    ok &= LoadSymbol(h, "avcodec_free_context", &result.free_context);
    ok &= LoadSymbol(h, "avcodec_open2", &result.open2);
    ok &= LoadSymbol(h, "avcodec_send_frame", &result.send_frame);
    ok &= LoadSymbol(h, "avcodec_receive_packet", &result.receive_packet);
    ok &= LoadSymbol(h, "avcodec_send_packet", &result.send_packet);
    ok &= LoadSymbol(h, "avcodec_receive_frame", &result.receive_frame);
    ok &= LoadSymbol(h, "av_frame_alloc", &result.frame_alloc);
    ok &= LoadSymbol(h, "av_frame_free", &result.frame_free);
    ok &= LoadSymbol(h, "av_frame_unref", &result.frame_unref);
    ok &= LoadSymbol(h, "av_frame_get_buffer", &result.frame_get_buffer);
    ok &= LoadSymbol(h, "av_frame_make_writable",
                     &result.frame_make_writable);
    ok &= LoadSymbol(h, "av_packet_alloc", &result.packet_alloc);
    ok &= LoadSymbol(h, "av_packet_free", &result.packet_free);
    ok &= LoadSymbol(h, "av_packet_unref", &result.packet_unref);
    ok &= LoadSymbol(h, "av_new_packet", &result.new_packet);
    ok &= LoadSymbol(h, "av_opt_set", &result.opt_set);
    if (!ok) {
      dlclose(result.handle);
      result.handle = nullptr;
    }
    return result;
  }();
  return api.handle != nullptr ? &api : nullptr;
}

}  // namespace webrtc_media
