#include "media/rockchip/rga_converter.h"

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunsafe-buffer-usage"
#pragma clang diagnostic ignored "-Wunsafe-buffer-usage"

#include <dlfcn.h>

#include <algorithm>
#include <cstring>
#include <mutex>

#include "rtc_base/logging.h"

#include "media/rockchip/rga_headers/drmrga.h"

namespace webrtc_media {
namespace {

using RgaBlitFn = int (*)(rga_info_t*, rga_info_t*, rga_info_t*);

struct RgaApi {
  void* lib = nullptr;
  RgaBlitFn blit = nullptr;
};

RgaApi& GetRgaApi() {
  static RgaApi api;
  static std::once_flag once;
  std::call_once(once, [] {
    api.lib = dlopen("librga.so.2", RTLD_NOW | RTLD_LOCAL);
    if (!api.lib) {
      api.lib = dlopen("librga.so", RTLD_NOW | RTLD_LOCAL);
    }
    if (api.lib) {
      api.blit =
          reinterpret_cast<RgaBlitFn>(dlsym(api.lib, "c_RkRgaBlit"));
    }
    if (!api.blit) {
      RTC_LOG(LS_WARNING) << "librga/c_RkRgaBlit unavailable, using CPU "
                             "NV16->NV12";
    }
  });
  return api;
}

void CpuConvertNv16ToNv12(const uint8_t* src,
                          int src_w,
                          int src_h,
                          int src_stride,
                          uint8_t* dst,
                          int dst_w,
                          int dst_h,
                          int dst_y_stride,
                          int dst_uv_stride) {
  const uint8_t* src_uv = src + static_cast<size_t>(src_stride) * src_h;
  uint8_t* dst_uv = dst + static_cast<size_t>(dst_y_stride) * dst_h;

  if (src_w == dst_w && src_h == dst_h && src_stride == dst_y_stride &&
      dst_uv_stride == dst_y_stride) {
    for (int y = 0; y < dst_h; ++y) {
      std::memcpy(dst + static_cast<size_t>(y) * dst_y_stride,
                  src + static_cast<size_t>(y) * src_stride, dst_w);
    }
    for (int y = 0; y < dst_h / 2; ++y) {
      std::memcpy(dst_uv + static_cast<size_t>(y) * dst_uv_stride,
                  src_uv + static_cast<size_t>(2 * y) * src_stride,
                  std::min(src_stride, dst_uv_stride));
    }
    return;
  }

  // Nearest-neighbour fallback; only used when RGA is unavailable and the
  // helper was started at a different size for some reason.
  for (int dy = 0; dy < dst_h; ++dy) {
    const int sy = static_cast<int>(static_cast<int64_t>(dy) * src_h / dst_h);
    const uint8_t* srow = src + static_cast<size_t>(sy) * src_stride;
    uint8_t* drow = dst + static_cast<size_t>(dy) * dst_y_stride;
    for (int dx = 0; dx < dst_w; ++dx) {
      const int sx =
          static_cast<int>(static_cast<int64_t>(dx) * src_w / dst_w);
      drow[dx] = srow[sx];
    }
  }
  for (int dy = 0; dy < dst_h / 2; ++dy) {
    int sy = static_cast<int>(static_cast<int64_t>(2 * dy) * src_h / dst_h);
    sy &= ~1;
    const uint8_t* srow = src_uv + static_cast<size_t>(sy) * src_stride;
    uint8_t* drow = dst_uv + static_cast<size_t>(dy) * dst_uv_stride;
    for (int dx2 = 0; dx2 < dst_w / 2; ++dx2) {
      const int sx2 =
          static_cast<int>(static_cast<int64_t>(dx2) * src_w / dst_w);
      drow[2 * dx2] = srow[2 * sx2];
      drow[2 * dx2 + 1] = srow[2 * sx2 + 1];
    }
  }
}

}  // namespace

bool ConvertNv16ToNv12(const uint8_t* src,
                       int src_w,
                       int src_h,
                       int src_stride,
                       uint8_t* dst,
                       int dst_w,
                       int dst_h,
                       int dst_y_stride,
                       int dst_uv_stride) {
  if (!src || !dst || src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0 ||
      dst_uv_stride < dst_w) {
    return false;
  }

  RgaApi& api = GetRgaApi();
  if (api.blit && dst_uv_stride == dst_y_stride) {
    rga_info_t src_info{};
    src_info.fd = -1;
    src_info.virAddr = const_cast<uint8_t*>(src);
    src_info.format = RK_FORMAT_YCbCr_422_SP;
    src_info.rect.width = src_w;
    src_info.rect.height = src_h;
    src_info.rect.wstride = src_stride;
    src_info.rect.hstride = src_h;
    src_info.rect.format = RK_FORMAT_YCbCr_422_SP;
    src_info.mmuFlag = 1;
    src_info.sync_mode = 1;

    rga_info_t dst_info{};
    dst_info.fd = -1;
    dst_info.virAddr = dst;
    dst_info.format = RK_FORMAT_YCbCr_420_SP;
    dst_info.rect.width = dst_w;
    dst_info.rect.height = dst_h;
    dst_info.rect.wstride = dst_y_stride;
    dst_info.rect.hstride = dst_h;
    dst_info.rect.format = RK_FORMAT_YCbCr_420_SP;
    dst_info.mmuFlag = 1;
    dst_info.sync_mode = 1;

    if (api.blit(&src_info, &dst_info, nullptr) == 0) {
      return true;
    }
    RTC_LOG(LS_WARNING) << "RGA NV16->NV12 failed " << src_w << "x" << src_h
                        << " -> " << dst_w << "x" << dst_h
                        << ", falling back to CPU";
  }

  CpuConvertNv16ToNv12(src, src_w, src_h, src_stride, dst, dst_w, dst_h,
                       dst_y_stride, dst_uv_stride);
  return true;
}

}  // namespace webrtc_media

#pragma GCC diagnostic pop
