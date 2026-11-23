#include "media/rockchip/nv12_dma.h"

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunsafe-buffer-usage"
#pragma clang diagnostic ignored "-Wunsafe-buffer-usage"

#include <dlfcn.h>

#include <cstdint>
#include <mutex>

#include "api/make_ref_counted.h"
#include "api/video/i420_buffer.h"
#include "api/video/nv12_buffer.h"
#include "api/video/video_frame.h"
#include "rtc_base/logging.h"

#include "media/rockchip/rga_headers/drmrga.h"

namespace webrtc {
namespace {

using RgaBlitFn = int (*)(rga_info_t*, rga_info_t*, rga_info_t*);

RgaBlitFn GetRgaBlit() {
  static RgaBlitFn fn = nullptr;
  static std::once_flag once;
  std::call_once(once, [] {
    void* lib = dlopen("librga.so.2", RTLD_NOW | RTLD_LOCAL);
    if (!lib) lib = dlopen("librga.so", RTLD_NOW | RTLD_LOCAL);
    if (lib) {
      fn = reinterpret_cast<RgaBlitFn>(dlsym(lib, "c_RkRgaBlit"));
    }
    if (!fn) {
      RTC_LOG(LS_WARNING) << "librga unavailable for DMA-BUF ToI420";
    }
  });
  return fn;
}

class Nv12DmaBufBuffer : public NV12Buffer {
 public:
  static constexpr uint32_t kMagic = 0xA3B52480;

  Nv12DmaBufBuffer(int width, int height, int fd)
      : NV12Buffer(width, height, width, width), magic_(kMagic), fd_(fd) {}

  bool IsDmaBuf() const { return magic_ == kMagic; }
  int fd() const { return fd_; }

  scoped_refptr<I420BufferInterface> ToI420() override {
    auto i420 = I420Buffer::Create(width(), height());
    if (!i420) return nullptr;
    RgaBlitFn blit = GetRgaBlit();
    if (!blit) return nullptr;

    rga_info_t src{};
    src.fd = fd_;
    src.format = RK_FORMAT_YCbCr_420_SP;
    src.rect.width = width();
    src.rect.height = height();
    src.rect.wstride = width();
    src.rect.hstride = height();
    src.rect.format = RK_FORMAT_YCbCr_420_SP;
    src.mmuFlag = 1;
    src.sync_mode = 1;

    rga_info_t dst{};
    dst.virAddr = i420->MutableDataY();
    dst.format = RK_FORMAT_YCbCr_420_P;
    dst.rect.width = width();
    dst.rect.height = height();
    dst.rect.wstride = i420->StrideY();
    dst.rect.hstride = height();
    dst.rect.format = RK_FORMAT_YCbCr_420_P;
    dst.mmuFlag = 1;
    dst.sync_mode = 1;

    if (blit(&src, &dst, nullptr) != 0) {
      RTC_LOG(LS_WARNING) << "RGA NV12 fd -> I420 failed for preview";
      return nullptr;
    }
    return i420;
  }

 private:
  uint32_t magic_;
  int fd_;
};

}  // namespace

scoped_refptr<VideoFrameBuffer> CreateNv12DmaBufBuffer(int width,
                                                       int height,
                                                       int fd) {
  if (width <= 0 || height <= 0 || fd < 0) return nullptr;
  return make_ref_counted<Nv12DmaBufBuffer>(width, height, fd);
}

int GetNv12DmaBufFd(const VideoFrame& frame) {
  auto* raw = frame.video_frame_buffer().get();
  if (!raw || raw->type() != VideoFrameBuffer::Type::kNV12) return -1;
  auto* dma = static_cast<Nv12DmaBufBuffer*>(raw);
  if (dma->IsDmaBuf() && dma->fd() >= 0) return dma->fd();
  return -1;
}

}  // namespace webrtc

#pragma GCC diagnostic pop
