#include "media/rockchip/gst_helper_capture.h"

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunsafe-buffer-usage"
#pragma clang diagnostic ignored "-Wunsafe-buffer-usage"

#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

#include "api/scoped_refptr.h"
#include "api/video/nv12_buffer.h"
#include "api/video/video_frame.h"
#include "media/rockchip/i420_dma.h"
#include "media/rockchip/nv12_dma.h"
#include "media/gst_dma_protocol.h"
#include "media/rockchip/rga_converter.h"
#include "rtc_base/logging.h"
#include "rtc_base/time_utils.h"

extern char** environ;

namespace webrtc_media {
namespace {

constexpr const char* kDefaultHelper =
    "/home/elf/wc_app/mjpeg_gst_helper.py";
constexpr const char* kPython = "/usr/bin/python3";

// WebRTC ntp_time_ms 使用 1900 起的 NTP 毫秒。注意 webrtc::TimeMicros()
// 在 Linux 上是 CLOCK_MONOTONIC，不能当 Unix 时间用；这里必须取实时钟。
int64_t AbsoluteNtpMs() {
  constexpr int64_t kNtpToUnixMs = 2208988800000LL;
  struct timespec ts {};
  if (clock_gettime(CLOCK_REALTIME, &ts) != 0) {
    return webrtc::TimeMicros() / 1000 + kNtpToUnixMs;
  }
  return static_cast<int64_t>(ts.tv_sec) * 1000 +
         static_cast<int64_t>(ts.tv_nsec) / 1000000 + kNtpToUnixMs;
}

std::atomic<uint32_t> g_shm_counter{0};

// 16x12 亮度指纹（只读诊断）：用于和接收端逐帧指纹对齐。
std::string GridFingerprint(const webrtc::VideoFrame& frame) {
  webrtc::scoped_refptr<webrtc::I420BufferInterface> i420 =
      frame.video_frame_buffer()->ToI420();
  if (!i420) {
    return "null";
  }
  const uint8_t* y = i420->DataY();
  const int stride = i420->StrideY();
  const int w = i420->width();
  const int h = i420->height();
  if (w <= 0 || h <= 0) {
    return "null";
  }
  char out[16 * 12 * 2 + 1];
  int p = 0;
  for (int j = 0; j < 12; ++j) {
    const int yy = j * (h - 1) / 11;
    for (int i = 0; i < 16; ++i) {
      const int xx = i * (w - 1) / 15;
      p += snprintf(out + p, sizeof(out) - static_cast<size_t>(p), "%02x",
                    y[yy * stride + xx]);
    }
  }
  out[p] = 0;
  return std::string(out);
}


std::string HelperPath() {
  const char* env = std::getenv("WEBRTC_GST_HELPER");
  if (env && *env) return env;
  const char* native = "/home/elf/wc_app/mjpeg_gst_helper";
  if (access(native, R_OK) == 0) return native;
  return kDefaultHelper;
}

}  // namespace

std::unique_ptr<HelperVideoCapturer> HelperVideoCapturer::Create(
    const VideoDeviceInfo& dev) {
  const char* source_file = std::getenv("WEBRTC_GST_SOURCE_FILE");
  const bool file_mode = source_file != nullptr && *source_file != '\0';
  if (dev.is_synthetic && !file_mode) {
    return nullptr;
  }
  int node = 0;
  if (!file_mode) {
    const std::vector<VideoFormatCapability> caps =
        GetVideoDeviceCapabilities(dev);
    if (EffectivePixelFormat(caps, dev.width, dev.height) != "MJPG") {
      RTC_LOG(LS_INFO) << "HelperVideoCapturer: " << dev.id
                       << " has no MJPG for " << dev.width << "x" << dev.height;
      return nullptr;
    }
    node = ResolveV4l2Node(dev);
    if (node < 0) {
      RTC_LOG(LS_WARNING) << "HelperVideoCapturer: cannot resolve " << dev.id;
      return nullptr;
    }
  }
  const std::string helper = HelperPath();
  if (access(helper.c_str(), R_OK) != 0) {
    RTC_LOG(LS_WARNING) << "HelperVideoCapturer: helper not found: " << helper;
    return nullptr;
  }
  return std::unique_ptr<HelperVideoCapturer>(
      new HelperVideoCapturer(dev, node));
}

HelperVideoCapturer::HelperVideoCapturer(const VideoDeviceInfo& dev,
                                         int node)
    : dev_(dev),
      device_path_("/dev/video" + std::to_string(node)),
      helper_path_(HelperPath()),
      width_(dev.width),
      height_(dev.height),
      fps_(dev.fps > 0 ? dev.fps : 30) {
  shm_name_ = "wc_gst_" + std::to_string(getpid()) + "_" +
              std::to_string(g_shm_counter.fetch_add(1));
  dma_socket_ = "/tmp/" + shm_name_ + ".dma";
  SetEnableAdaptation(false);
  RTC_LOG(LS_INFO) << "HelperVideoCapturer: " << device_path_ << " "
                   << width_ << "x" << height_ << "@" << fps_
                   << " helper=" << helper_path_;
}

HelperVideoCapturer::~HelperVideoCapturer() {
  Stop();
}

void HelperVideoCapturer::Start() {
  if (reader_.joinable()) {
    return;
  }
  if (!SpawnHelper()) {
    return;
  }
  if (!OpenShm()) {
    KillHelper();
    CloseShm();
    return;
  }
  if (use_dma_ && !ConnectDma()) {
    KillHelper();
    CloseShm();
    CloseDma();
    return;
  }
  stop_ = false;
  reader_ = std::thread(&HelperVideoCapturer::ReaderLoop, this);
}

void HelperVideoCapturer::Stop() {
  stop_ = true;
  if (reader_.joinable()) {
    reader_.join();
  }
  KillHelper();
  CloseShm();
  CloseDma();
}

int HelperVideoCapturer::GetFrameWidth() const {
  return width_;
}

int HelperVideoCapturer::GetFrameHeight() const {
  return height_;
}

bool HelperVideoCapturer::SpawnHelper() {
  const bool is_python =
      helper_path_.size() > 3 &&
      helper_path_.compare(helper_path_.size() - 3, 3, ".py") == 0;
  const char* dma_env = std::getenv("WEBRTC_GST_DMABUF");
  use_dma_ = !is_python && dma_env && std::strcmp(dma_env, "0") != 0;
  std::vector<std::string> args;
  const char* exe = helper_path_.c_str();
  if (is_python) {
    exe = kPython;
    args.push_back(kPython);
  }
  const char* source_file = std::getenv("WEBRTC_GST_SOURCE_FILE");
  args.insert(args.end(), {
      helper_path_,
      "--device",
      device_path_,
      "--width",
      std::to_string(width_),
      "--height",
      std::to_string(height_),
      "--fps",
      std::to_string(fps_),
      "--shm-name",
      shm_name_,
      "--slots",
      "3",
  });
  if (source_file != nullptr && *source_file != '\0') {
    args.push_back("--file");
    args.push_back(source_file);
    args.push_back("--loop");
  }
  if (!is_python) {
    args.push_back("--rga");
    if (use_dma_) {
      args.push_back("--dma");
      args.push_back("--dma-socket");
      args.push_back(dma_socket_);
    }
  }
  std::vector<char*> argv;
  argv.reserve(args.size() + 1);
  for (auto& a : args) {
    argv.push_back(const_cast<char*>(a.c_str()));
  }
  argv.push_back(nullptr);

  helper_exited_ = false;
  const int ret = posix_spawn(&helper_pid_, exe, nullptr, nullptr,
                              argv.data(), environ);
  if (ret != 0) {
    RTC_LOG(LS_ERROR) << "HelperVideoCapturer: posix_spawn failed: " << ret;
    helper_pid_ = -1;
    return false;
  }
  RTC_LOG(LS_INFO) << "HelperVideoCapturer: spawned pid=" << helper_pid_
                   << " shm=" << shm_name_;
  return true;
}

bool HelperVideoCapturer::OpenShm() {
  const std::string path = "/" + shm_name_;
  for (int i = 0; i < 100; ++i) {
    shm_fd_ = shm_open(path.c_str(), O_RDONLY, 0);
    if (shm_fd_ >= 0) {
      break;
    }
    int status = 0;
    if (helper_pid_ > 0 &&
        waitpid(helper_pid_, &status, WNOHANG) == helper_pid_) {
      helper_exited_ = true;
      RTC_LOG(LS_ERROR) << "HelperVideoCapturer: helper exited before shm";
      return false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  if (shm_fd_ < 0) {
    RTC_LOG(LS_ERROR) << "HelperVideoCapturer: shm_open " << path
                      << " timeout: " << std::strerror(errno);
    return false;
  }

  struct stat st{};
  if (fstat(shm_fd_, &st) != 0 || st.st_size <= 0) {
    RTC_LOG(LS_ERROR) << "HelperVideoCapturer: fstat failed";
    return false;
  }
  shm_size_ = static_cast<size_t>(st.st_size);
  shm_ = static_cast<uint8_t*>(
      mmap(nullptr, shm_size_, PROT_READ, MAP_SHARED, shm_fd_, 0));
  if (shm_ == MAP_FAILED) {
    shm_ = nullptr;
    RTC_LOG(LS_ERROR) << "HelperVideoCapturer: mmap failed";
    return false;
  }

  const auto* global = reinterpret_cast<const GstShmGlobal*>(shm_);
  if (global->magic != kGstShmMagic || global->version != kGstShmVersion ||
      global->slots == 0 || global->slot_size < sizeof(GstShmSlotHeader) ||
      kGstSlotAreaOffset + static_cast<size_t>(global->slots) *
                                   global->slot_size >
          shm_size_) {
    RTC_LOG(LS_ERROR) << "HelperVideoCapturer: bad shm header";
    return false;
  }
  slot_count_ = global->slots;
  slot_size_ = global->slot_size;
  RTC_LOG(LS_INFO) << "HelperVideoCapturer: shm " << path << " slots="
                   << slot_count_ << " slot_size=" << slot_size_
                   << " size=" << shm_size_;
  return true;
}

void HelperVideoCapturer::CloseShm() {
  if (shm_) {
    munmap(shm_, shm_size_);
    shm_ = nullptr;
  }
  if (shm_fd_ >= 0) {
    close(shm_fd_);
    shm_fd_ = -1;
  }
  if (!shm_name_.empty()) {
    const std::string path = "/" + shm_name_;
    shm_unlink(path.c_str());
  }
  shm_size_ = 0;
  slot_count_ = 0;
  slot_size_ = 0;
}

void HelperVideoCapturer::KillHelper() {
  if (helper_pid_ <= 0) {
    return;
  }
  if (!helper_exited_) {
    kill(helper_pid_, SIGTERM);
    int status = 0;
    for (int i = 0; i < 40; ++i) {
      const pid_t r = waitpid(helper_pid_, &status, WNOHANG);
      if (r == helper_pid_ || r < 0) {
        helper_exited_ = true;
        break;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    if (!helper_exited_) {
      kill(helper_pid_, SIGKILL);
      waitpid(helper_pid_, &status, 0);
      helper_exited_ = true;
    }
  }
  helper_pid_ = -1;
}

bool HelperVideoCapturer::ConnectDma() {
  int sock = -1;
  for (int i = 0; i < 100; ++i) {
    sock = socket(AF_UNIX, SOCK_STREAM, 0);
    if (sock < 0) return false;
    struct sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, dma_socket_.c_str(),
                 sizeof(addr.sun_path) - 1);
    if (connect(sock, reinterpret_cast<struct sockaddr*>(&addr),
                sizeof(addr)) == 0) {
      break;
    }
    close(sock);
    sock = -1;
    if (helper_pid_ > 0) {
      int status = 0;
      if (waitpid(helper_pid_, &status, WNOHANG) == helper_pid_) {
        helper_exited_ = true;
        return false;
      }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  if (sock < 0) {
    RTC_LOG(LS_ERROR) << "HelperVideoCapturer: dma socket connect timeout";
    return false;
  }

  GstDmaHandshake hs{};
  struct iovec iov{};
  iov.iov_base = &hs;
  iov.iov_len = sizeof(hs);
  char cbuf[CMSG_SPACE(sizeof(int) * 16)] = {};
  struct msghdr mh{};
  mh.msg_iov = &iov;
  mh.msg_iovlen = 1;
  mh.msg_control = cbuf;
  mh.msg_controllen = sizeof(cbuf);
  const ssize_t n = recvmsg(sock, &mh, 0);
  const uint64_t min_frame_size =
      static_cast<uint64_t>(hs.stride) * hs.ver_stride * 3 / 2;
  if (n != static_cast<ssize_t>(sizeof(hs)) ||
      hs.magic != kGstDmaMagic || hs.version != kGstDmaVersion ||
      hs.slot_count == 0 || hs.slot_count > 16 || hs.frame_size == 0 ||
      hs.ack_name[0] == '\0' || hs.width == 0 || hs.height == 0 ||
      hs.stride < hs.width || hs.ver_stride < hs.height ||
      hs.frame_size < min_frame_size) {
    close(sock);
    RTC_LOG(LS_ERROR) << "HelperVideoCapturer: bad dma handshake"
                      << " magic=" << hs.magic << " ver=" << hs.version
                      << " " << hs.width << "x" << hs.height
                      << " stride=" << hs.stride
                      << " ver_stride=" << hs.ver_stride
                      << " frame_size=" << hs.frame_size
                      << " min=" << min_frame_size;
    return false;
  }
  for (struct cmsghdr* c = CMSG_FIRSTHDR(&mh); c != nullptr;
       c = CMSG_NXTHDR(&mh, c)) {
    if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS) {
      const size_t bytes = c->cmsg_len - CMSG_LEN(0);
      const int count = static_cast<int>(bytes / sizeof(int));
      const int* fds = reinterpret_cast<const int*>(CMSG_DATA(c));
      for (int i = 0; i < count; ++i) {
        dma_fds_.push_back(fds[i]);
      }
    }
  }
  if (dma_fds_.size() != hs.slot_count) {
    RTC_LOG(LS_ERROR) << "HelperVideoCapturer: dma fds=" << dma_fds_.size()
                      << " expected=" << hs.slot_count;
    close(sock);
    CloseDma();
    return false;
  }
  const std::string ack_path = "/" + std::string(hs.ack_name);
  dma_ack_fd_ = shm_open(ack_path.c_str(), O_RDWR, 0);
  if (dma_ack_fd_ < 0) {
    RTC_LOG(LS_ERROR) << "HelperVideoCapturer: shm_open ack failed";
    close(sock);
    CloseDma();
    return false;
  }
  struct stat st{};
  if (fstat(dma_ack_fd_, &st) != 0 || st.st_size < (off_t)sizeof(DmaAckBlock)) {
    close(sock);
    CloseDma();
    return false;
  }
  dma_ack_ = static_cast<DmaAckBlock*>(
      mmap(nullptr, sizeof(DmaAckBlock), PROT_READ | PROT_WRITE, MAP_SHARED,
           dma_ack_fd_, 0));
  if (dma_ack_ == MAP_FAILED) {
    dma_ack_ = nullptr;
    close(sock);
    CloseDma();
    return false;
  }
  dma_consumer_id_ = static_cast<int>(hs.consumer_id);
  dma_client_fd_ = sock;
  dma_stride_ = static_cast<int>(hs.stride);
  dma_ver_stride_ = static_cast<int>(hs.ver_stride);
  RTC_LOG(LS_INFO) << "HelperVideoCapturer: consumer " << dma_consumer_id_
                   << " received " << dma_fds_.size()
                   << " dma fds " << hs.width << "x" << hs.height
                   << " stride=" << dma_stride_
                   << " ver_stride=" << dma_ver_stride_
                   << " frame_size=" << hs.frame_size << " ack=" << ack_path;
  return true;
}

void HelperVideoCapturer::CloseDma() {
  if (dma_ack_ && dma_consumer_id_ >= 0) {
    UnregisterDmaConsumer(dma_ack_, dma_consumer_id_);
  }
  if (dma_ack_) {
    munmap(dma_ack_, sizeof(DmaAckBlock));
    dma_ack_ = nullptr;
  }
  if (dma_ack_fd_ >= 0) {
    close(dma_ack_fd_);
    dma_ack_fd_ = -1;
  }
  dma_consumer_id_ = -1;
  for (int fd : dma_fds_) {
    if (fd >= 0) close(fd);
  }
  dma_fds_.clear();
  if (dma_client_fd_ >= 0) {
    close(dma_client_fd_);
    dma_client_fd_ = -1;
  }
}

void HelperVideoCapturer::CountFrame() {
  const int64_t now = webrtc::TimeMillis();
  ++rate_frames_;
  if (rate_start_ms_ == 0) {
    rate_start_ms_ = now;
  } else if (now - rate_start_ms_ >= 1000) {
    RTC_LOG(LS_INFO) << "HelperVideoCapturer fps="
                     << rate_frames_ * 1000.0 / (now - rate_start_ms_);
    rate_frames_ = 0;
    rate_start_ms_ = now;
  }
}

void HelperVideoCapturer::ReaderLoop() {
  uint32_t last_seq = 0;
  bool logged_first = false;
  int restarts = 0;
  const bool src_trace = std::getenv("WEBRTC_SRC_TRACE") != nullptr;
  std::atomic<uint64_t> src_idx{0};
  auto emit = [&](const webrtc::VideoFrame& f) {
    if (src_trace) {
      RTC_LOG(LS_INFO) << "WC_SRC i=" << src_idx.fetch_add(1)
                       << " ts_us=" << f.timestamp_us()
                       << " fp=" << GridFingerprint(f);
    }
    OnFrame(f);
  };
  while (!stop_) {
    const GstShmSlotHeader* best = nullptr;
    size_t best_off = 0;
    for (uint32_t i = 0; i < slot_count_; ++i) {
      const size_t off = kGstSlotAreaOffset + i * slot_size_;
      const auto* h = reinterpret_cast<const GstShmSlotHeader*>(shm_ + off);
      const uint32_t seq = h->seq;
      std::atomic_thread_fence(std::memory_order_acquire);
      if (h->magic != kGstSlotMagic || (seq & 1) || seq <= last_seq ||
          seq != h->seq) {
        continue;
      }
      const bool dma_slot =
          h->format == static_cast<uint32_t>(GstPixelFormat::kNV12DmaBuf) ||
          h->format == static_cast<uint32_t>(GstPixelFormat::kI420DmaBuf);
      if (h->size == 0 ||
          (!dma_slot && h->size > slot_size_ - sizeof(GstShmSlotHeader))) {
        continue;
      }
      if (best == nullptr || seq > best->seq) {
        best = h;
        best_off = off;
      }
    }

    if (best != nullptr) {
      last_seq = best->seq;
      const uint32_t w = best->width;
      const uint32_t h = best->height;
      const uint32_t stride = best->stride;
      const uint32_t ver_stride = best->ver_stride != 0 ? best->ver_stride : h;
      const uint32_t size = best->size;
      const bool is_nv16 =
          best->format == static_cast<uint32_t>(GstPixelFormat::kNV16);
      const bool is_nv12 =
          best->format == static_cast<uint32_t>(GstPixelFormat::kNV12);
      const bool is_dma =
          best->format == static_cast<uint32_t>(GstPixelFormat::kNV12DmaBuf);
      const bool is_i420_dma =
          best->format == static_cast<uint32_t>(GstPixelFormat::kI420DmaBuf);
      const bool bad_shm_nv16 =
          is_nv16 &&
          size < static_cast<uint64_t>(stride) * h * 2;
      const bool bad_shm_nv12 =
          is_nv12 &&
          (ver_stride < h ||
           size < static_cast<uint64_t>(stride) * ver_stride * 3 / 2);
      if ((!is_nv16 && !is_nv12 && !is_dma && !is_i420_dma) || w == 0 ||
          h == 0 || stride < w || ver_stride < h || bad_shm_nv16 ||
          bad_shm_nv12) {
        RTC_LOG(LS_WARNING) << "HelperVideoCapturer: bad frame " << w << "x"
                            << h << " stride=" << stride
                            << " ver_stride=" << ver_stride
                            << " size=" << size << " fmt=" << best->format;
        continue;
      }
      if (static_cast<int>(w) != width_ || static_cast<int>(h) != height_) {
        RTC_LOG(LS_INFO) << "HelperVideoCapturer: frame size changed to " << w
                         << "x" << h;
        width_ = static_cast<int>(w);
        height_ = static_cast<int>(h);
      }

      if (is_i420_dma) {
        const uint32_t slot = best->reserved;
        if (slot >= dma_fds_.size()) continue;
        auto buf = webrtc::CreateI420DmaBufBuffer(
            width_, height_, dma_fds_[slot], static_cast<int>(stride));
        if (!buf) continue;
        webrtc::VideoFrame frame =
            webrtc::VideoFrame::Builder()
                .set_video_frame_buffer(buf)
                .set_timestamp_us(webrtc::TimeMicros())
                .set_ntp_time_ms(AbsoluteNtpMs())
                .build();
        emit(frame);
        CountFrame();
        if (dma_ack_) DmaAck(dma_ack_, dma_consumer_id_, best->seq);
        if (!logged_first) {
          logged_first = true;
          RTC_LOG(LS_INFO) << "HelperVideoCapturer: first I420 DMA frame "
                           << width_ << "x" << height_ << " slot=" << slot;
        }
        continue;
      }

      if (is_dma) {
        const uint32_t slot = best->reserved;
        if (slot >= dma_fds_.size()) {
          continue;
        }
        auto buf = webrtc::CreateNv12DmaBufBuffer(
            width_, height_, dma_fds_[slot], static_cast<int>(stride),
            static_cast<int>(ver_stride));
        if (!buf) {
          continue;
        }
        webrtc::VideoFrame frame =
            webrtc::VideoFrame::Builder()
                .set_video_frame_buffer(buf)
                .set_timestamp_us(webrtc::TimeMicros())
                .set_ntp_time_ms(AbsoluteNtpMs())
                .build();
        emit(frame);
        CountFrame();
        if (dma_ack_) DmaAck(dma_ack_, dma_consumer_id_, best->seq);
        if (!logged_first) {
          logged_first = true;
          RTC_LOG(LS_INFO) << "HelperVideoCapturer: first DMA-BUF frame "
                           << width_ << "x" << height_ << " slot=" << slot;
        }
        continue;
      }

      auto nv12 = webrtc::NV12Buffer::Create(width_, height_);
      if (!nv12) {
        continue;
      }
      const uint8_t* data = shm_ + best_off + sizeof(GstShmSlotHeader);
      if (is_nv16) {
        if (!ConvertNv16ToNv12(data, width_, height_,
                               static_cast<int>(stride), nv12->MutableDataY(),
                               width_, height_, nv12->StrideY(),
                               nv12->StrideUV())) {
          continue;
        }
      } else {
        // Helper already did RGA NV16->NV12 into SHM; copy planes.
        const uint8_t* src_y = data;
        const uint8_t* src_uv =
            data + static_cast<size_t>(stride) * ver_stride;
        for (int y = 0; y < height_; ++y) {
          std::memcpy(nv12->MutableDataY() +
                          static_cast<size_t>(y) * nv12->StrideY(),
                      src_y + static_cast<size_t>(y) * stride, width_);
        }
        for (int y = 0; y < height_ / 2; ++y) {
          std::memcpy(nv12->MutableDataUV() +
                          static_cast<size_t>(y) * nv12->StrideUV(),
                      src_uv + static_cast<size_t>(y) * stride, width_);
        }
      }
      // WebRTC capture timestamps are epoch microseconds. The helper's pts is
      // monotonic (useful for its own stats), so stamp on arrival here.
      webrtc::VideoFrame frame =
          webrtc::VideoFrame::Builder()
              .set_video_frame_buffer(nv12)
              .set_timestamp_us(webrtc::TimeMicros())
              .set_ntp_time_ms(AbsoluteNtpMs())
              .build();
      emit(frame);
      CountFrame();
      if (!logged_first) {
        logged_first = true;
        RTC_LOG(LS_INFO) << "HelperVideoCapturer: first frame " << width_ << "x"
                         << height_ << " stride=" << stride;
      }
    } else {
      int status = 0;
      if (helper_pid_ > 0 &&
          waitpid(helper_pid_, &status, WNOHANG) == helper_pid_) {
        helper_exited_ = true;
        RTC_LOG(LS_ERROR) << "HelperVideoCapturer: helper exited";
        if (stop_ || restarts++ >= 3) break;
        KillHelper();
        CloseShm();
        CloseDma();
        if (!SpawnHelper() || !OpenShm() ||
            (use_dma_ && !ConnectDma())) {
          RTC_LOG(LS_ERROR) << "HelperVideoCapturer: helper restart failed";
          break;
        }
        last_seq = 0;
        RTC_LOG(LS_INFO) << "HelperVideoCapturer: helper restarted";
        continue;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
  }
}

}  // namespace webrtc_media

#pragma GCC diagnostic pop
