#include "media/rockchip/nv12_dma.h"

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunsafe-buffer-usage"
#pragma clang diagnostic ignored "-Wunsafe-buffer-usage"

#include <sys/mman.h>

#include <cstdint>

#include "api/make_ref_counted.h"
#include "api/video/i420_buffer.h"
#include "api/video/nv12_buffer.h"
#include "api/video/video_frame.h"
#include "rtc_base/logging.h"

#include <libyuv/convert.h>

namespace webrtc {
namespace {

class Nv12DmaBufBuffer : public NV12Buffer {
 public:
  static constexpr uint32_t kMagic = 0xA3B52480;

  Nv12DmaBufBuffer(int width, int height, int fd, int stride, int ver_stride)
      : NV12Buffer(width, height, stride, stride),
        magic_(kMagic),
        fd_(fd),
        stride_(stride),
        ver_stride_(ver_stride) {}

  bool IsDmaBuf() const { return magic_ == kMagic; }
  int fd() const { return fd_; }

  ~Nv12DmaBufBuffer() override {
    if (map_ != nullptr) munmap(map_, map_size_);
  }

  // 兜底：DMA 缓冲转 I420 用 CPU（libyuv），绝不在 daemon 里提交 RGA。
  scoped_refptr<I420BufferInterface> ToI420() override {
    // ver_stride 由 helper 通过 DMA 握手提供，daemon 不再自己猜。
    const size_t y_size =
        static_cast<size_t>(stride_) * static_cast<size_t>(ver_stride_);
    const size_t size = y_size * 3 / 2;
    if (map_ == nullptr) {
      map_ = mmap(nullptr, size, PROT_READ, MAP_SHARED, fd_, 0);
      if (map_ == MAP_FAILED) {
        map_ = nullptr;
        return nullptr;
      }
      map_size_ = size;
    }
    auto i420 = I420Buffer::Create(width(), height());
    if (!i420) return nullptr;
    const auto* src = static_cast<const uint8_t*>(map_);
    libyuv::NV12ToI420(src, stride_, src + y_size, stride_,
                       i420->MutableDataY(), i420->StrideY(),
                       i420->MutableDataU(), i420->StrideU(),
                       i420->MutableDataV(), i420->StrideV(), width(),
                       height());
    return i420;
  }
 private:
  uint32_t magic_;
  int fd_;
  int stride_ = 0;
  int ver_stride_ = 0;
  void* map_ = nullptr;
  size_t map_size_ = 0;
};

}  // namespace

scoped_refptr<VideoFrameBuffer> CreateNv12DmaBufBuffer(int width,
                                                       int height,
                                                       int fd,
                                                       int stride,
                                                       int ver_stride) {
  if (width <= 0 || height <= 0 || fd < 0 || stride < width ||
      ver_stride < height) {
    return nullptr;
  }
  return make_ref_counted<Nv12DmaBufBuffer>(width, height, fd, stride,
                                            ver_stride);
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
