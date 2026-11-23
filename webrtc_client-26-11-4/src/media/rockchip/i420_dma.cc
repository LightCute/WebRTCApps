#include "media/rockchip/i420_dma.h"

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunsafe-buffer-usage"
#pragma clang diagnostic ignored "-Wunsafe-buffer-usage"

#include <sys/mman.h>
#include <unistd.h>

#include <cstdint>
#include <cstring>

#include "api/make_ref_counted.h"
#include "api/video/video_frame.h"
#include "rtc_base/logging.h"

namespace webrtc {
namespace {

class I420DmaBufBuffer : public I420BufferInterface {
 public:
  static constexpr uint32_t kMagic = 0x49343230;  // "I420"

  static scoped_refptr<I420DmaBufBuffer> Create(int width,
                                                int height,
                                                int fd,
                                                int stride) {
    if (width <= 0 || height <= 0 || fd < 0 || stride < width) return nullptr;
    const size_t size = static_cast<size_t>(stride) * height * 3 / 2;
    void* ptr = mmap(nullptr, size, PROT_READ, MAP_SHARED, fd, 0);
    if (ptr == MAP_FAILED) {
      RTC_LOG(LS_ERROR) << "I420DmaBufBuffer: mmap failed";
      return nullptr;
    }
    return make_ref_counted<I420DmaBufBuffer>(width, height, fd, stride, size,
                                              static_cast<uint8_t*>(ptr));
  }

  ~I420DmaBufBuffer() override {
    if (data_) munmap(data_, size_);
  }

  bool IsDmaBuf() const { return magic_ == kMagic; }
  int fd() const { return fd_; }

  int width() const override { return width_; }
  int height() const override { return height_; }
  const uint8_t* DataY() const override { return data_; }
  const uint8_t* DataU() const override {
    return data_ + static_cast<size_t>(stride_) * height_;
  }
  const uint8_t* DataV() const override {
    return DataU() + static_cast<size_t>(uv_stride_) * ChromaHeight();
  }
  int StrideY() const override { return stride_; }
  int StrideU() const override { return uv_stride_; }
  int StrideV() const override { return uv_stride_; }

 public:
  I420DmaBufBuffer(int width,
                   int height,
                   int fd,
                   int stride,
                   size_t size,
                   uint8_t* data)
      : magic_(kMagic),
        fd_(fd),
        width_(width),
        height_(height),
        stride_(stride),
        uv_stride_(stride / 2),
        size_(size),
        data_(data) {}

 private:
  uint32_t magic_;
  int fd_;
  int width_;
  int height_;
  int stride_;
  int uv_stride_;
  size_t size_;
  uint8_t* data_;
};

}  // namespace

scoped_refptr<VideoFrameBuffer> CreateI420DmaBufBuffer(int width,
                                                       int height,
                                                       int fd,
                                                       int stride) {
  return I420DmaBufBuffer::Create(width, height, fd, stride);
}

int GetI420DmaBufFd(const VideoFrame& frame) {
  auto* raw = frame.video_frame_buffer().get();
  if (!raw || raw->type() != VideoFrameBuffer::Type::kI420) return -1;
  auto* dma = static_cast<I420DmaBufBuffer*>(raw);
  if (dma->IsDmaBuf() && dma->fd() >= 0) return dma->fd();
  return -1;
}

}  // namespace webrtc

#pragma GCC diagnostic pop
