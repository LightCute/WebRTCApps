// mjpeg_mpp_probe — standalone feasibility probe for the RK3588 chain:
//   V4L2 MJPG capture -> MPP JPEG decode (NV16) -> RGA (NV16->NV12, scale)
//
// It intentionally does not depend on WebRTC. Build/run on the board:
//   g++ -O2 -std=c++17 mjpeg_mpp_probe.cc -o mjpeg_mpp_probe \
//       -lrockchip_mpp -lrga -lpthread
//   ./mjpeg_mpp_probe --device /dev/video21 --capture 1920x1080 \
//       --frames 60 --scale 1280x720 --dump /tmp/out_720.nv12
//
// Exit code 0 means the whole chain worked for every captured frame.

#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include <rockchip/mpp_buffer.h>
#include <rockchip/mpp_err.h>
#include <rockchip/mpp_frame.h>
#include <rockchip/mpp_meta.h>
#include <rockchip/mpp_packet.h>
#include <rockchip/rk_mpi.h>
#include <rockchip/rk_vdec_cfg.h>

#include <rga/RgaApi.h>

namespace {

struct Options {
  std::string device = "/dev/video21";
  int capture_w = 1920;
  int capture_h = 1080;
  int fps = 30;
  int frames = 60;
  int scale_w = 0;  // 0 = same as capture
  int scale_h = 0;
  std::string dump;
  bool no_thread = false;
};

bool ParseSize(const char* s, int* w, int* h) {
  return std::sscanf(s, "%dx%d", w, h) == 2 && *w > 0 && *h > 0;
}

bool ParseArgs(int argc, char** argv, Options* o) {
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    auto need = [&](const char* name) -> const char* {
      if (i + 1 >= argc) {
        std::fprintf(stderr, "missing value for %s\n", name);
        std::exit(2);
      }
      return argv[++i];
    };
    if (a == "--device") {
      o->device = need("--device");
    } else if (a == "--capture") {
      if (!ParseSize(need("--capture"), &o->capture_w, &o->capture_h)) {
        std::fprintf(stderr, "bad --capture, expect WxH\n");
        return false;
      }
    } else if (a == "--scale") {
      if (!ParseSize(need("--scale"), &o->scale_w, &o->scale_h)) {
        std::fprintf(stderr, "bad --scale, expect WxH\n");
        return false;
      }
    } else if (a == "--fps") {
      o->fps = std::atoi(need("--fps"));
    } else if (a == "--frames") {
      o->frames = std::atoi(need("--frames"));
    } else if (a == "--dump") {
      o->dump = need("--dump");
    } else if (a == "--no-thread") {
      o->no_thread = true;
    } else if (a == "-h" || a == "--help") {
      std::printf(
          "usage: %s --device /dev/videoN --capture WxH [--fps 30] "
          "[--frames 60] [--scale WxH] [--dump out.nv12]\n",
          argv[0]);
      return false;
    } else {
      std::fprintf(stderr, "unknown arg: %s\n", a.c_str());
      return false;
    }
  }
  if (o->scale_w == 0 || o->scale_h == 0) {
    o->scale_w = o->capture_w;
    o->scale_h = o->capture_h;
  }
  return true;
}

class V4l2MjpegCapture {
 public:
  ~V4l2MjpegCapture() { Close(); }

  bool Open(const Options& o) {
    fd_ = open(o.device.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd_ < 0) {
      std::fprintf(stderr, "open %s: %s\n", o.device.c_str(),
                   std::strerror(errno));
      return false;
    }

    v4l2_capability cap{};
    if (ioctl(fd_, VIDIOC_QUERYCAP, &cap) != 0) {
      std::fprintf(stderr, "VIDIOC_QUERYCAP: %s\n", std::strerror(errno));
      return false;
    }
    if (!(cap.capabilities & V4L2_CAP_VIDEO_CAPTURE) ||
        !(cap.capabilities & V4L2_CAP_STREAMING)) {
      std::fprintf(stderr, "device is not a streaming capture device\n");
      return false;
    }

    v4l2_format fmt{};
    fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    fmt.fmt.pix.width = o.capture_w;
    fmt.fmt.pix.height = o.capture_h;
    fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_MJPEG;
    fmt.fmt.pix.field = V4L2_FIELD_ANY;
    if (ioctl(fd_, VIDIOC_S_FMT, &fmt) != 0) {
      std::fprintf(stderr, "VIDIOC_S_FMT MJPG %dx%d: %s\n", o.capture_w,
                   o.capture_h, std::strerror(errno));
      return false;
    }
    width_ = fmt.fmt.pix.width;
    height_ = fmt.fmt.pix.height;
    if (fmt.fmt.pix.pixelformat != V4L2_PIX_FMT_MJPEG) {
      std::fprintf(stderr, "driver did not accept MJPG (fourcc=0x%08x)\n",
                   fmt.fmt.pix.pixelformat);
      return false;
    }

    v4l2_streamparm parm{};
    parm.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    parm.parm.capture.timeperframe.numerator = 1;
    parm.parm.capture.timeperframe.denominator = o.fps;
    if (ioctl(fd_, VIDIOC_S_PARM, &parm) != 0) {
      std::fprintf(stderr, "VIDIOC_S_PARM %dfps: %s (ignored)\n", o.fps,
                   std::strerror(errno));
    }

    v4l2_requestbuffers req{};
    req.count = kBufferCount;
    req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    req.memory = V4L2_MEMORY_MMAP;
    if (ioctl(fd_, VIDIOC_REQBUFS, &req) != 0 || req.count < 2) {
      std::fprintf(stderr, "VIDIOC_REQBUFS: %s\n", std::strerror(errno));
      return false;
    }

    buffers_.resize(req.count);
    for (uint32_t i = 0; i < req.count; ++i) {
      v4l2_buffer buf{};
      buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
      buf.memory = V4L2_MEMORY_MMAP;
      buf.index = i;
      if (ioctl(fd_, VIDIOC_QUERYBUF, &buf) != 0) {
        std::fprintf(stderr, "VIDIOC_QUERYBUF[%u]: %s\n", i,
                     std::strerror(errno));
        return false;
      }
      void* p = mmap(nullptr, buf.length, PROT_READ | PROT_WRITE, MAP_SHARED,
                     fd_, buf.m.offset);
      if (p == MAP_FAILED) {
        std::fprintf(stderr, "mmap[%u]: %s\n", i, std::strerror(errno));
        return false;
      }
      buffers_[i].data = p;
      buffers_[i].length = buf.length;
      if (ioctl(fd_, VIDIOC_QBUF, &buf) != 0) {
        std::fprintf(stderr, "VIDIOC_QBUF[%u]: %s\n", i, std::strerror(errno));
        return false;
      }
    }

    v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (ioctl(fd_, VIDIOC_STREAMON, &type) != 0) {
      std::fprintf(stderr, "VIDIOC_STREAMON: %s\n", std::strerror(errno));
      return false;
    }
    streaming_ = true;
    std::printf("PROBE capture: %s %dx%d MJPG -> requested %dfps, buffers=%u\n",
                o.device.c_str(), width_, height_, o.fps, req.count);
    return true;
  }

  // Blocks up to timeout_ms for one frame. Returns false on timeout/error.
  bool Next(const uint8_t** data, size_t* size, uint32_t* index,
            int64_t* timestamp_us, int timeout_ms = 2000) {
    pollfd pfd{};
    pfd.fd = fd_;
    pfd.events = POLLIN;
    int pr = poll(&pfd, 1, timeout_ms);
    if (pr <= 0) {
      return false;
    }
    v4l2_buffer buf{};
    buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    buf.memory = V4L2_MEMORY_MMAP;
    if (ioctl(fd_, VIDIOC_DQBUF, &buf) != 0) {
      if (errno == EAGAIN) return false;
      std::fprintf(stderr, "VIDIOC_DQBUF: %s\n", std::strerror(errno));
      return false;
    }
    *data = static_cast<const uint8_t*>(buffers_[buf.index].data);
    *size = buf.bytesused;
    *index = buf.index;
    *timestamp_us = static_cast<int64_t>(buf.timestamp.tv_sec) * 1000000 +
                    buf.timestamp.tv_usec;
    return true;
  }

  void Requeue(uint32_t index) {
    v4l2_buffer buf{};
    buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    buf.memory = V4L2_MEMORY_MMAP;
    buf.index = index;
    if (ioctl(fd_, VIDIOC_QBUF, &buf) != 0) {
      std::fprintf(stderr, "VIDIOC_QBUF(index=%u): %s\n", index,
                   std::strerror(errno));
    }
  }

  int width() const { return width_; }
  int height() const { return height_; }
  int64_t elapsed_us() const { return last_elapsed_us_; }
  void set_elapsed(int64_t us) { last_elapsed_us_ = us; }

 private:
  struct Buffer {
    void* data = nullptr;
    size_t length = 0;
  };
  static constexpr uint32_t kBufferCount = 4;

  void Close() {
    if (streaming_) {
      v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
      ioctl(fd_, VIDIOC_STREAMOFF, &type);
      streaming_ = false;
    }
    for (auto& b : buffers_) {
      if (b.data) {
        munmap(b.data, b.length);
        b.data = nullptr;
      }
    }
    buffers_.clear();
    if (fd_ >= 0) {
      close(fd_);
      fd_ = -1;
    }
  }

  int fd_ = -1;
  int width_ = 0;
  int height_ = 0;
  bool streaming_ = false;
  int64_t last_elapsed_us_ = 0;
  std::vector<Buffer> buffers_;
};

class MppJpegDecoder {
 public:
  ~MppJpegDecoder() { Close(); }

  bool Init(int width, int height, bool no_thread) {
    no_thread_ = no_thread;
    // JPEG's "advanced" decode path requires the user to supply the output
    // frame (and its buffer) with each packet. See mpi_dec_test.c for the
    // reference usage: buffer must cover both YUV420 and YUV422, aligned 16.
    const int hor_stride = (width + 15) & ~15;
    const int ver_stride = (height + 15) & ~15;
    const size_t buf_size =
        static_cast<size_t>(hor_stride) * ver_stride * 4;

    // Mirror mpi_dec_test.c: output frame/buffer and packet group are set up
    // before the decoder context starts its advanced thread.
    if (mpp_buffer_group_get(&frm_grp_, MPP_BUFFER_TYPE_ION,
                             MPP_BUFFER_INTERNAL, "mjpeg_probe", __func__) !=
        MPP_OK) {
      std::fprintf(stderr, "frame buffer group failed\n");
      return false;
    }
    mpp_buffer_group_limit_config(frm_grp_, buf_size, 4);
    if (mpp_buffer_group_get(&pkt_grp_, MPP_BUFFER_TYPE_ION,
                             MPP_BUFFER_INTERNAL, "mjpeg_pkt", __func__) !=
        MPP_OK) {
      std::fprintf(stderr, "packet buffer group failed\n");
      return false;
    }
    pkt_capacity_ = 8 * 1024 * 1024;
    if (mpp_buffer_get(pkt_grp_, &pkt_buf_, pkt_capacity_) != MPP_OK) {
      std::fprintf(stderr, "packet buffer alloc failed\n");
      return false;
    }
    if (mpp_buffer_get(frm_grp_, &frm_buf_, buf_size) != MPP_OK) {
      std::fprintf(stderr, "mpp_buffer_get failed\n");
      return false;
    }
    if (mpp_frame_init(&out_frame_) != MPP_OK) {
      std::fprintf(stderr, "mpp_frame_init failed\n");
      return false;
    }
    mpp_frame_set_width(out_frame_, width);
    mpp_frame_set_height(out_frame_, height);
    mpp_frame_set_hor_stride(out_frame_, hor_stride);
    mpp_frame_set_ver_stride(out_frame_, ver_stride);
    mpp_frame_set_fmt(out_frame_, MPP_FMT_YUV422SP);
    mpp_frame_set_buf_size(out_frame_, buf_size);
    mpp_frame_set_buffer(out_frame_, frm_buf_);

    if (mpp_create(&ctx_, &mpi_) != MPP_OK) {
      std::fprintf(stderr, "mpp_create failed\n");
      return false;
    }
    if (no_thread_) {
      mpi_->control(ctx_, MPP_SET_DISABLE_THREAD, nullptr);
    }
    if (mpp_init(ctx_, MPP_CTX_DEC, MPP_VIDEO_CodingMJPEG) != MPP_OK) {
      std::fprintf(stderr, "mpp_init JPEG failed\n");
      return false;
    }

    MppPollType in_timeout = MPP_POLL_BLOCK;
    mpi_->control(ctx_, MPP_SET_INPUT_TIMEOUT, &in_timeout);

    // Mirror mpi_dec_test.c exactly: only GET_CFG/SET_CFG are used here.
    MppDecCfg cfg = nullptr;
    mpp_dec_cfg_init(&cfg);
    mpi_->control(ctx_, MPP_DEC_GET_CFG, cfg);
    mpp_dec_cfg_set_u32(cfg, "base:split_parse", 1);
    mpi_->control(ctx_, MPP_DEC_SET_CFG, cfg);

    std::printf(
        "PROBE mpp: JPEG decoder ready (out buffer %dx%d aligned %dx%d)\n",
        width, height, hor_stride, ver_stride);
    return true;
  }

  // Decodes one JPEG frame. The output frame/buffer is reused across frames
  // (same contract as mpi_dec_test.c).
  bool Decode(const uint8_t* data, size_t size) {
    if (no_thread_) {
      MppPacket packet = nullptr;
      if (mpp_packet_init(&packet, const_cast<uint8_t*>(data), size) !=
          MPP_OK) {
        return false;
      }
      MppFrame frame = nullptr;
      MPP_RET ret = mpi_->decode(ctx_, packet, &frame);
      mpp_packet_deinit(&packet);
      if (ret != MPP_OK || !frame) {
        std::fprintf(stderr, "no-thread decode ret=%d frame=%p\n", ret, frame);
        return false;
      }
      frame_cur_ = frame;
      width_ = mpp_frame_get_width(frame);
      height_ = mpp_frame_get_height(frame);
      hor_stride_ = mpp_frame_get_hor_stride(frame);
      ver_stride_ = mpp_frame_get_ver_stride(frame);
      format_ = mpp_frame_get_fmt(frame);
      buffer_ = mpp_frame_get_buffer(frame);
      return buffer_ != nullptr;
    }

    MppPacket packet = nullptr;
    if (!pkt_buf_ || size > pkt_capacity_) {
      std::fprintf(stderr, "packet too large (%zu)\n", size);
      return false;
    }
    std::memcpy(mpp_buffer_get_ptr(pkt_buf_), data, size);
    if (mpp_packet_init_with_buffer(&packet, pkt_buf_) != MPP_OK) {
      return false;
    }
    mpp_packet_set_length(packet, size);
    mpp_packet_set_eos(packet);
    MppMeta meta = mpp_packet_get_meta(packet);
    if (meta) {
      MPP_RET mret = mpp_meta_set_frame(meta, KEY_OUTPUT_FRAME, out_frame_);
      MppFrame check = nullptr;
      mpp_meta_get_frame(meta, KEY_OUTPUT_FRAME, &check);
      std::fprintf(stderr, "meta set=%d check=%p out=%p\n", mret, check,
                   out_frame_);
    } else {
      std::fprintf(stderr, "packet meta is NULL\n");
    }

    std::printf("PROBE mpp: put packet size=%zu meta=%p\n", size, meta);
    MPP_RET ret = MPP_NOK;
    MppFrame frame_ret = nullptr;
    // mpi_dec_test.c feeds packets from a separate decode thread; mirror it.
    std::thread worker([&] {
      for (int i = 0; i < 100; ++i) {
        ret = mpi_->decode_put_packet(ctx_, packet);
        if (ret >= 0) break;
        std::printf("PROBE mpp: put retry %d ret=%d\n", i, ret);
        usleep(1000);
      }
      std::printf("PROBE mpp: put done ret=%d\n", ret);
      if (ret < 0) return;
      for (int i = 0; i < 2000; ++i) {
        ret = mpi_->decode_get_frame(ctx_, &frame_ret);
        if (ret == MPP_OK && frame_ret) break;
        frame_ret = nullptr;
        usleep(1000);
      }
    });
    worker.join();
    mpp_packet_deinit(&packet);
    if (ret < 0) {
      std::fprintf(stderr, "decode_put_packet: %d\n", ret);
      return false;
    }
    if (!frame_ret) {
      std::fprintf(stderr, "decode_get_frame: no frame\n");
      return false;
    }

    width_ = mpp_frame_get_width(frame_ret);
    height_ = mpp_frame_get_height(frame_ret);
    hor_stride_ = mpp_frame_get_hor_stride(frame_ret);
    ver_stride_ = mpp_frame_get_ver_stride(frame_ret);
    format_ = mpp_frame_get_fmt(frame_ret);
    buffer_ = mpp_frame_get_buffer(frame_ret);
    return buffer_ != nullptr;
  }

  void EndFrame() {
    if (frame_cur_) {
      mpp_frame_deinit(&frame_cur_);
      frame_cur_ = nullptr;
    }
    buffer_ = nullptr;
  }

  int width() const { return width_; }
  int height() const { return height_; }
  int hor_stride() const { return hor_stride_; }
  int ver_stride() const { return ver_stride_; }
  MppFrameFormat format() const { return format_; }
  MppBuffer buffer() const { return buffer_; }

 private:
  void Close() {
    EndFrame();
    if (out_frame_) {
      mpp_frame_deinit(&out_frame_);
      out_frame_ = nullptr;
    }
    if (frm_buf_) {
      mpp_buffer_put(frm_buf_);
      frm_buf_ = nullptr;
    }
    if (pkt_buf_) {
      mpp_buffer_put(pkt_buf_);
      pkt_buf_ = nullptr;
    }
    if (pkt_grp_) {
      mpp_buffer_group_put(pkt_grp_);
      pkt_grp_ = nullptr;
    }
    if (frm_grp_) {
      mpp_buffer_group_put(frm_grp_);
      frm_grp_ = nullptr;
    }
    if (ctx_) {
      mpp_destroy(ctx_);
      ctx_ = nullptr;
      mpi_ = nullptr;
    }
  }

  MppCtx ctx_ = nullptr;
  MppApi* mpi_ = nullptr;
  MppBufferGroup frm_grp_ = nullptr;
  MppBufferGroup pkt_grp_ = nullptr;
  MppBuffer frm_buf_ = nullptr;
  MppBuffer pkt_buf_ = nullptr;
  size_t pkt_capacity_ = 0;
  MppFrame out_frame_ = nullptr;
  MppFrame frame_cur_ = nullptr;
  bool no_thread_ = false;
  MppBuffer buffer_ = nullptr;
  int width_ = 0;
  int height_ = 0;
  int hor_stride_ = 0;
  int ver_stride_ = 0;
  MppFrameFormat format_ = MPP_FMT_BUTT;
};

const char* FormatName(MppFrameFormat f) {
  switch (f) {
    case MPP_FMT_YUV420SP:
      return "NV12";
    case MPP_FMT_YUV422SP:
      return "NV16";
    case MPP_FMT_YUV420SP_VU:
      return "NV21";
    case MPP_FMT_YUV422SP_VU:
      return "NV61";
    case MPP_FMT_YUV420P:
      return "I420";
    case MPP_FMT_YUV422_YUYV:
      return "YUYV";
    default:
      return "other";
  }
}

// RGA NV16/NV12 -> NV12 with optional scaling. Source is a MPP buffer fd.
bool RgaConvert(int src_fd, const void* src_ptr, int src_w, int src_h,
                int src_hstride, int src_format, int dst_fd, void* dst_ptr,
                int dst_w, int dst_h) {
  rga_info_t src{};
  src.fd = src_fd;
  if (src_fd < 0) src.virAddr = const_cast<void*>(src_ptr);
  src.format = src_format;
  src.rect.width = src_w;
  src.rect.height = src_h;
  src.rect.wstride = src_w;
  src.rect.hstride = src_hstride;
  src.rect.format = src_format;
  src.mmuFlag = 1;
  src.sync_mode = 0;

  rga_info_t dst{};
  dst.fd = dst_fd;
  if (dst_fd < 0) dst.virAddr = dst_ptr;
  dst.format = RK_FORMAT_YCbCr_420_SP;
  dst.rect.width = dst_w;
  dst.rect.height = dst_h;
  dst.rect.wstride = dst_w;
  dst.rect.hstride = dst_h;
  dst.rect.format = RK_FORMAT_YCbCr_420_SP;
  dst.mmuFlag = 1;
  dst.sync_mode = 1;
  return c_RkRgaBlit(&src, &dst, nullptr) == 0;
}

}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  Options o;
  if (!ParseArgs(argc, argv, &o)) return 2;

  V4l2MjpegCapture cap;
  if (!cap.Open(o)) return 1;

  MppJpegDecoder dec;
  if (!dec.Init(cap.width(), cap.height(), o.no_thread)) return 1;

  bo_t dst_bo{};
  int dst_fd = -1;
  if (c_RkRgaGetAllocBuffer(&dst_bo, o.scale_w, o.scale_h, 12) != 0) {
    std::fprintf(stderr, "c_RkRgaGetAllocBuffer %dx%d failed\n", o.scale_w,
                 o.scale_h);
    return 1;
  }
  if (c_RkRgaGetBufferFd(&dst_bo, &dst_fd) != 0 || dst_fd < 0) {
    std::fprintf(stderr, "c_RkRgaGetBufferFd failed\n");
    return 1;
  }
  if (c_RkRgaGetMmap(&dst_bo) != 0 || !dst_bo.ptr) {
    std::fprintf(stderr, "c_RkRgaGetMmap failed\n");
    return 1;
  }
  const size_t dst_size =
      static_cast<size_t>(o.scale_w) * o.scale_h * 3 / 2;
  if (dst_bo.size < dst_size) {
    std::fprintf(stderr, "dst bo too small: %zu < %zu\n", dst_bo.size,
                 dst_size);
    return 1;
  }

  FILE* dump = nullptr;
  if (!o.dump.empty()) {
    dump = std::fopen(o.dump.c_str(), "wb");
    if (!dump) {
      std::fprintf(stderr, "open %s: %s\n", o.dump.c_str(),
                   std::strerror(errno));
      return 1;
    }
  }

  int decoded = 0;
  int rga_ok = 0;
  int rga_fail = 0;
  int64_t total_us = 0;
  int64_t first_ts = -1;
  int64_t last_ts = -1;

  for (int i = 0; i < o.frames; ++i) {
    const uint8_t* data = nullptr;
    size_t size = 0;
    uint32_t index = 0;
    int64_t ts_us = 0;
    if (!cap.Next(&data, &size, &index, &ts_us)) {
      std::fprintf(stderr, "frame %d: capture timeout/error\n", i);
      return 1;
    }
    if (first_ts < 0) first_ts = ts_us;
    last_ts = ts_us;
    cap.Requeue(index);

    if (i == 0) {
      FILE* jf = std::fopen("/tmp/mjpeg_probe/first.jpg", "wb");
      if (jf) {
        std::fwrite(data, 1, size, jf);
        std::fclose(jf);
      }
    }
    auto t0 = std::chrono::steady_clock::now();
    if (!dec.Decode(data, size)) {
      std::fprintf(stderr, "frame %d: MPP JPEG decode failed (%zu bytes)\n", i,
                   size);
      return 1;
    }
    decoded++;

    const bool ok = RgaConvert(
        mpp_buffer_get_fd(dec.buffer()), mpp_buffer_get_ptr(dec.buffer()),
        dec.width(), dec.height(), dec.ver_stride(),
        dec.format() == MPP_FMT_YUV420SP ? RK_FORMAT_YCbCr_420_SP
                                         : RK_FORMAT_YCbCr_422_SP,
        dst_fd, dst_bo.ptr, o.scale_w, o.scale_h);
    if (ok) {
      rga_ok++;
      if (dump) {
        if (std::fwrite(dst_bo.ptr, 1, dst_size, dump) != dst_size) {
          std::fprintf(stderr, "fwrite failed: %s\n", std::strerror(errno));
          return 1;
        }
      }
    } else {
      rga_fail++;
      std::fprintf(stderr, "frame %d: RGA failed\n", i);
    }
    auto t1 = std::chrono::steady_clock::now();
    total_us +=
        std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count();

    if (i == 0 || (i + 1) % 30 == 0 || i + 1 == o.frames) {
      std::printf(
          "PROBE frame %d: jpeg=%zu mpp=%dx%d fmt=%s stride=%dx%d rga=%s\n", i,
          size, dec.width(), dec.height(), FormatName(dec.format()),
          dec.hor_stride(), dec.ver_stride(), ok ? "ok" : "fail");
    }
    dec.EndFrame();
  }

  if (dump) std::fclose(dump);

  const double stream_s =
      (last_ts > first_ts) ? (last_ts - first_ts) / 1000000.0 : 0.0;
  std::printf(
      "PROBE summary: frames=%d decoded=%d rga_ok=%d rga_fail=%d "
      "capture_span=%.3fs eff_fps=%.2f decode_rga_avg=%.3fms\n",
      o.frames, decoded, rga_ok, rga_fail, stream_s,
      stream_s > 0 ? decoded / stream_s : 0.0,
      decoded ? total_us / 1000.0 / decoded : 0.0);

  if (dump) {
    std::printf("PROBE dump: %s %dx%d NV12 frames=%d\n", o.dump.c_str(),
                o.scale_w, o.scale_h, rga_ok);
  }

  c_RkRgaUnmap(&dst_bo);
  c_RkRgaFree(&dst_bo);
  return (decoded == o.frames && rga_ok == o.frames) ? 0 : 1;
}
