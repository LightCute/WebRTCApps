#ifndef APPS_WEBRTC_CLIENT_MEDIA_ROCKCHIP_RGA_CONVERTER_H_
#define APPS_WEBRTC_CLIENT_MEDIA_ROCKCHIP_RGA_CONVERTER_H_

#include <cstdint>

namespace webrtc_media {

// NV16 (YUV422SP) -> NV12 (YUV420SP), optionally scaled.
//
// src/dst point at the Y plane. The UV plane is assumed to start at
// src + src_stride*src_h and dst + dst_y_stride*dst_h. Returns true on success;
// uses RGA when available and falls back to a CPU conversion on failure.
bool ConvertNv16ToNv12(const uint8_t* src,
                       int src_w,
                       int src_h,
                       int src_stride,
                       uint8_t* dst,
                       int dst_w,
                       int dst_h,
                       int dst_y_stride,
                       int dst_uv_stride);

}  // namespace webrtc_media

#endif  // APPS_WEBRTC_CLIENT_MEDIA_ROCKCHIP_RGA_CONVERTER_H_
