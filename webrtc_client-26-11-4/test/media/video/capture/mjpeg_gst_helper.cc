// Native helper: V4L2 MJPG -> mppjpegdec -> NV16 -> POSIX SHM ring.
//
// Build on the board:
//   g++ -O2 -std=c++17 mjpeg_gst_helper.cc -o mjpeg_gst_helper \
//       $(pkg-config --cflags --libs gstreamer-1.0 gstreamer-app-1.0 \
//         gstreamer-video-1.0)
//
// CLI matches the Python helper:
//   --device /dev/video21 --width 1920 --height 1080 --fps 30
//   --shm-name wc_gst_1 --slots 3 [--num-frames N] [--duration S]

#include <fcntl.h>
#include <glib-unix.h>
#include <gst/app/gstappsink.h>
#include <gst/allocators/gstdmabuf.h>
#include <gst/gst.h>
#include <gst/video/video.h>
#include <poll.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <string>

#include "gst_helper_protocol.h"
#include "gst_dma_protocol.h"
#include "media/gst_dma_ack.h"
#include "dma_buf_pool.h"

#include <rga/RgaApi.h>

using namespace webrtc_media;

namespace {

struct Options {
  std::string device = "/dev/video21";
  int width = 1920;
  int height = 1080;
  int fps = 30;
  int num_frames = 0;
  int duration = 0;
  std::string shm_name = "wc_gst_test";
  int slots = 3;
  bool no_copy = false;
  bool rga = false;
  bool dma = false;
  std::string dma_socket;
};

struct State {
  Options opt;
  int shm_fd = -1;
  uint8_t* shm = nullptr;
  size_t shm_size = 0;
  size_t max_payload = 0;
  uint32_t slot_size = 0;
  uint32_t seq = 0;
  uint64_t frames = 0;
  int64_t last_report_us = 0;
  GMainLoop* loop = nullptr;
  GstElement* pipeline = nullptr;
  DmaBufPool* dma_pool = nullptr;
  size_t dma_frame_size = 0;
  int dma_ver_stride = 0;
  int dma_server_fd = -1;
  std::thread dma_thread;
  std::atomic<bool> dma_running{false};
  DmaAckBlock* ack = nullptr;
  int ack_fd = -1;
  size_t ack_size = 0;
  std::string ack_name;
  int dma_client_fds[kMaxDmaConsumers] = {-1, -1, -1, -1};
  int dma_consumer_ids[kMaxDmaConsumers] = {-1, -1, -1, -1};
  uint64_t dropped = 0;

  // helper 侧诊断（WEBRTC_HELPER_DIAG=1 时每秒打印）。
  int64_t last_cb_us = 0;
  int64_t stat_start_us = 0;
  int64_t stat_frames = 0;
  int64_t stat_dropped = 0;
  int64_t max_cb_gap_us = 0;
  int64_t max_pull_us = 0;
  int64_t max_rga_us = 0;
  int64_t sum_rga_us = 0;
  int64_t max_age_us = 0;
  int64_t max_write_us = 0;
};

void ReportHelperStats(State* s, int64_t now_us) {
  if (s->stat_start_us == 0) s->stat_start_us = now_us;
  if (now_us - s->stat_start_us < 1000000) return;
  const bool diag = std::getenv("WEBRTC_HELPER_DIAG") != nullptr;
  if (diag) {
    const double sec = (now_us - s->stat_start_us) / 1000000.0;
    const double fps = sec > 0 ? s->stat_frames / sec : 0.0;
    const double rga_avg = s->stat_frames > 0
                               ? static_cast<double>(s->sum_rga_us) /
                                     s->stat_frames
                               : 0.0;
    std::fprintf(
        stderr,
        "helper-diag: fps=%.1f cb_gap_max=%lldus pull_max=%lldus "
        "rga_avg=%.0fus rga_max=%lldus age_max=%lldus write_max=%lldus "
        "dropped=%lld\n",
        fps, static_cast<long long>(s->max_cb_gap_us),
        static_cast<long long>(s->max_pull_us), rga_avg,
        static_cast<long long>(s->max_rga_us),
        static_cast<long long>(s->max_age_us),
        static_cast<long long>(s->max_write_us),
        static_cast<long long>(s->stat_dropped));
    std::fflush(stderr);
  }
  s->stat_start_us = now_us;
  s->stat_frames = 0;
  s->stat_dropped = 0;
  s->max_cb_gap_us = 0;
  s->max_pull_us = 0;
  s->max_rga_us = 0;
  s->sum_rga_us = 0;
  s->max_age_us = 0;
  s->max_write_us = 0;
}

bool ParseArgs(int argc, char** argv, Options* o) {
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    auto next = [&]() -> const char* {
      if (i + 1 >= argc) {
        std::fprintf(stderr, "missing value for %s\n", a.c_str());
        std::exit(2);
      }
      return argv[++i];
    };
    if (a == "--device") o->device = next();
    else if (a == "--width") o->width = std::atoi(next());
    else if (a == "--height") o->height = std::atoi(next());
    else if (a == "--fps") o->fps = std::atoi(next());
    else if (a == "--num-frames") o->num_frames = std::atoi(next());
    else if (a == "--duration") o->duration = std::atoi(next());
    else if (a == "--shm-name") o->shm_name = next();
    else if (a == "--slots") o->slots = std::atoi(next());
    else if (a == "--no-copy") o->no_copy = true;
    else if (a == "--rga") o->rga = true;
    else if (a == "--dma") o->dma = true;
    else if (a == "--dma-socket") o->dma_socket = next();
    else if (a == "-h" || a == "--help") {
      std::printf(
          "usage: %s --device /dev/videoN --width W --height H --fps F "
          "--shm-name NAME [--slots 3] [--num-frames N] [--duration S]\n",
          argv[0]);
      return false;
    } else {
      std::fprintf(stderr, "unknown arg: %s\n", a.c_str());
      return false;
    }
  }
  if (o->width <= 0 || o->height <= 0 || o->slots <= 0) return false;
  return true;
}

bool CreateShm(State* s) {
  const int max_stride = ((s->opt.width + 31) / 32) * 32;
  if (s->opt.dma) {
    s->max_payload = 0;
    s->slot_size = sizeof(GstShmSlotHeader);
  } else {
    s->max_payload = static_cast<size_t>(max_stride) * s->opt.height * 2;
    s->slot_size = sizeof(GstShmSlotHeader) + s->max_payload;
  }
  s->shm_size = kGstSlotAreaOffset +
                static_cast<size_t>(s->opt.slots) * s->slot_size;
  const std::string path = "/" + s->opt.shm_name;
  s->shm_fd = shm_open(path.c_str(), O_CREAT | O_RDWR | O_TRUNC, 0666);
  if (s->shm_fd < 0) {
    std::fprintf(stderr, "shm_open %s: %s\n", path.c_str(), std::strerror(errno));
    return false;
  }
  if (ftruncate(s->shm_fd, s->shm_size) != 0) {
    std::fprintf(stderr, "ftruncate: %s\n", std::strerror(errno));
    return false;
  }
  s->shm = static_cast<uint8_t*>(
      mmap(nullptr, s->shm_size, PROT_READ | PROT_WRITE, MAP_SHARED,
           s->shm_fd, 0));
  if (s->shm == MAP_FAILED) {
    s->shm = nullptr;
    std::fprintf(stderr, "mmap: %s\n", std::strerror(errno));
    return false;
  }
  auto* global = reinterpret_cast<GstShmGlobal*>(s->shm);
  global->magic = kGstShmMagic;
  global->version = kGstShmVersion;
  global->slots = s->opt.slots;
  global->slot_size = s->slot_size;
  global->width = s->opt.width;
  global->height = s->opt.height;
  global->stride = max_stride;
  global->reserved = 0;
  std::printf("helper: shm=%s size=%zu slots=%d slot_size=%u\n",
              path.c_str(), s->shm_size, s->opt.slots, s->slot_size);
  std::fflush(stdout);
  return true;
}

bool CreateDma(State* s) {
  if (!s->opt.dma) return true;
  const int stride = ((s->opt.width + 31) / 32) * 32;
  // NV12 的 UV 平面按 16 对齐高度存放（2592×1944 这类非 16 对齐高度必需）。
  s->dma_ver_stride = (s->opt.height + 15) & ~15;
  s->dma_frame_size =
      static_cast<size_t>(stride) * s->dma_ver_stride * 3 / 2;
  s->dma_pool = new DmaBufPool();
  if (s->dma_pool->Allocate(s->dma_frame_size) != 0) {
    std::fprintf(stderr, "helper: DMA-BUF pool allocation failed\n");
    delete s->dma_pool;
    s->dma_pool = nullptr;
    return false;
  }
  std::printf("helper: dma pool slots=%d frame_size=%zu\n",
              DmaBufPool::kNumSlots, s->dma_frame_size);
  std::fflush(stdout);
  return true;
}

bool CreateAck(State* s) {
  if (!s->opt.dma) return true;
  s->ack_name = s->opt.shm_name + ".ack";
  const std::string path = "/" + s->ack_name;
  s->ack_size = sizeof(DmaAckBlock);
  s->ack_fd = shm_open(path.c_str(), O_CREAT | O_RDWR | O_TRUNC, 0666);
  if (s->ack_fd < 0) {
    std::fprintf(stderr, "helper: shm_open ack: %s\n", std::strerror(errno));
    return false;
  }
  if (ftruncate(s->ack_fd, s->ack_size) != 0) {
    std::fprintf(stderr, "helper: ftruncate ack: %s\n", std::strerror(errno));
    return false;
  }
  s->ack = static_cast<DmaAckBlock*>(
      mmap(nullptr, s->ack_size, PROT_READ | PROT_WRITE, MAP_SHARED,
           s->ack_fd, 0));
  if (s->ack == MAP_FAILED) {
    s->ack = nullptr;
    return false;
  }
  if (!InitDmaAck(s->ack)) return false;
  std::printf("helper: ack shm=%s size=%zu\n", path.c_str(), s->ack_size);
  std::fflush(stdout);
  return true;
}

int SendFds(int client, const GstDmaHandshake& hs, const int* fds, int n) {
  struct iovec iov{};
  iov.iov_base = const_cast<GstDmaHandshake*>(&hs);
  iov.iov_len = sizeof(hs);
  char cbuf[CMSG_SPACE(sizeof(int) * DmaBufPool::kNumSlots)] = {};
  struct msghdr mh{};
  mh.msg_iov = &iov;
  mh.msg_iovlen = 1;
  mh.msg_control = cbuf;
  mh.msg_controllen = CMSG_SPACE(sizeof(int) * n);
  struct cmsghdr* cmsg = CMSG_FIRSTHDR(&mh);
  cmsg->cmsg_level = SOL_SOCKET;
  cmsg->cmsg_type = SCM_RIGHTS;
  cmsg->cmsg_len = CMSG_LEN(sizeof(int) * n);
  std::memcpy(CMSG_DATA(cmsg), fds, sizeof(int) * n);
  return sendmsg(client, &mh, 0) == static_cast<ssize_t>(sizeof(hs)) ? 0 : -1;
}

void DmaServerLoop(State* s) {
  while (s->dma_running) {
    struct pollfd pfds[1 + kMaxDmaConsumers];
    int map[1 + kMaxDmaConsumers];
    int nfds = 0;
    pfds[nfds].fd = s->dma_server_fd;
    pfds[nfds].events = POLLIN;
    map[nfds] = -1;
    nfds++;
    for (int i = 0; i < kMaxDmaConsumers; ++i) {
      if (s->dma_client_fds[i] >= 0) {
        pfds[nfds].fd = s->dma_client_fds[i];
        pfds[nfds].events = POLLIN;
        map[nfds] = i;
        nfds++;
      }
    }
    if (poll(pfds, nfds, 100) <= 0) continue;

    for (int i = 0; i < nfds; ++i) {
      if (!(pfds[i].revents & (POLLIN | POLLHUP | POLLERR))) continue;
      if (map[i] < 0) {
        int client = accept(s->dma_server_fd, nullptr, nullptr);
        if (client < 0) continue;
        const int cid = RegisterDmaConsumer(s->ack);
        if (cid < 0) {
          close(client);
          continue;
        }
        int slot = -1;
        for (int j = 0; j < kMaxDmaConsumers; ++j) {
          if (s->dma_client_fds[j] < 0) {
            slot = j;
            break;
          }
        }
        if (slot < 0) {
          UnregisterDmaConsumer(s->ack, cid);
          close(client);
          continue;
        }
        GstDmaHandshake hs{};
        hs.magic = kGstDmaMagic;
        hs.version = kGstDmaVersion;
        hs.consumer_id = static_cast<uint32_t>(cid);
        hs.slot_count = DmaBufPool::kNumSlots;
        hs.width = s->opt.width;
        hs.height = s->opt.height;
        hs.stride = ((s->opt.width + 31) / 32) * 32;
        hs.frame_size = s->dma_frame_size;
        hs.format = static_cast<uint32_t>(GstPixelFormat::kNV12DmaBuf);
        hs.ver_stride = static_cast<uint32_t>(s->dma_ver_stride);
        std::strncpy(hs.ack_name, s->ack_name.c_str(),
                     sizeof(hs.ack_name) - 1);
        int fds[DmaBufPool::kNumSlots];
        for (int k = 0; k < DmaBufPool::kNumSlots; ++k) {
          fds[k] = s->dma_pool->GetFd(k);
        }
        if (SendFds(client, hs, fds, DmaBufPool::kNumSlots) != 0) {
          std::fprintf(stderr, "helper: send dma fds failed\n");
          UnregisterDmaConsumer(s->ack, cid);
          close(client);
          continue;
        }
        s->dma_client_fds[slot] = client;
        s->dma_consumer_ids[slot] = cid;
        std::printf("helper: consumer %d connected, sent %d fds\n", cid,
                    DmaBufPool::kNumSlots);
        std::fflush(stdout);
      } else {
        const int slot = map[i];
        char dummy;
        if (recv(pfds[i].fd, &dummy, 1, MSG_PEEK | MSG_DONTWAIT) <= 0) {
          UnregisterDmaConsumer(s->ack, s->dma_consumer_ids[slot]);
          close(s->dma_client_fds[slot]);
          std::printf("helper: consumer %d disconnected\n",
                      s->dma_consumer_ids[slot]);
          std::fflush(stdout);
          s->dma_client_fds[slot] = -1;
          s->dma_consumer_ids[slot] = -1;
        }
      }
    }
  }
}

bool StartDmaServer(State* s) {
  if (!s->opt.dma) return true;
  if (s->opt.dma_socket.empty()) {
    std::fprintf(stderr, "helper: --dma requires --dma-socket\n");
    return false;
  }
  unlink(s->opt.dma_socket.c_str());
  s->dma_server_fd = socket(AF_UNIX, SOCK_STREAM, 0);
  if (s->dma_server_fd < 0) return false;
  struct sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  std::strncpy(addr.sun_path, s->opt.dma_socket.c_str(),
               sizeof(addr.sun_path) - 1);
  if (bind(s->dma_server_fd, reinterpret_cast<struct sockaddr*>(&addr),
           sizeof(addr)) != 0 ||
      listen(s->dma_server_fd, 1) != 0) {
    std::fprintf(stderr, "helper: dma socket bind/listen failed\n");
    close(s->dma_server_fd);
    s->dma_server_fd = -1;
    return false;
  }
  s->dma_running = true;
  s->dma_thread = std::thread(DmaServerLoop, s);
  return true;
}

gboolean BusCall(GstBus*, GstMessage* msg, gpointer user_data) {
  State* s = static_cast<State*>(user_data);
  switch (GST_MESSAGE_TYPE(msg)) {
    case GST_MESSAGE_ERROR: {
      GError* err = nullptr;
      gchar* dbg = nullptr;
      gst_message_parse_error(msg, &err, &dbg);
      std::fprintf(stderr, "helper: ERROR %s (%s)\n", err->message,
                   dbg ? dbg : "");
      g_error_free(err);
      g_free(dbg);
      g_main_loop_quit(s->loop);
      break;
    }
    case GST_MESSAGE_EOS:
      std::printf("helper: EOS\n");
      std::fflush(stdout);
      g_main_loop_quit(s->loop);
      break;
    default:
      break;
  }
  return TRUE;
}

GstFlowReturn OnSample(GstAppSink* sink, gpointer user_data) {
  State* s = static_cast<State*>(user_data);
  const int64_t t_cb = g_get_monotonic_time();
  if (s->last_cb_us > 0) {
    s->max_cb_gap_us =
        std::max(s->max_cb_gap_us, t_cb - s->last_cb_us);
  }
  s->last_cb_us = t_cb;
  const int64_t pull_t0 = g_get_monotonic_time();
  GstSample* sample = gst_app_sink_pull_sample(sink);
  s->max_pull_us = std::max(s->max_pull_us,
                            g_get_monotonic_time() - pull_t0);
  if (!sample) return GST_FLOW_EOS;

  GstCaps* caps = gst_sample_get_caps(sample);
  GstVideoInfo info;
  if (!caps || !gst_video_info_from_caps(&info, caps)) {
    gst_sample_unref(sample);
    return GST_FLOW_ERROR;
  }
  if (GST_VIDEO_INFO_FORMAT(&info) != GST_VIDEO_FORMAT_NV16) {
    std::fprintf(stderr, "helper: unexpected format %d\n",
                 GST_VIDEO_INFO_FORMAT(&info));
    gst_sample_unref(sample);
    return GST_FLOW_ERROR;
  }

  GstBuffer* buf = gst_sample_get_buffer(sample);
  const GstClockTime pts = GST_BUFFER_PTS(buf);
  if (GST_CLOCK_TIME_IS_VALID(pts)) {
    const int64_t age_us = t_cb - static_cast<int64_t>(pts / 1000);
    // PTS 可能是 pipeline running-time（从 0 开始），过大就忽略。
    if (age_us >= 0 && age_us < 10 * 1000 * 1000) {
      s->max_age_us = std::max(s->max_age_us, age_us);
    }
  }
  const int w = GST_VIDEO_INFO_WIDTH(&info);
  const int h = GST_VIDEO_INFO_HEIGHT(&info);
  const int stride = GST_VIDEO_INFO_PLANE_STRIDE(&info, 0);
  const int stride_uv = GST_VIDEO_INFO_PLANE_STRIDE(&info, 1);
  const size_t off_y = GST_VIDEO_INFO_PLANE_OFFSET(&info, 0);
  const size_t off_uv = GST_VIDEO_INFO_PLANE_OFFSET(&info, 1);
  const size_t y_size = static_cast<size_t>(stride) * h;
  const size_t uv_size = static_cast<size_t>(stride_uv) * h;

  const uint32_t slot = s->frames % s->opt.slots;
  if (s->opt.dma && s->ack) {
    const int64_t wait_t0 = g_get_monotonic_time();
    const bool can_write = DmaCanWrite(s->ack, static_cast<int>(slot));
    s->max_write_us = std::max(s->max_write_us,
                               g_get_monotonic_time() - wait_t0);
    if (!can_write) {
      s->dropped++;
      s->stat_dropped++;
      gst_sample_unref(sample);
      return GST_FLOW_OK;
    }
  }
  const size_t off = kGstSlotAreaOffset + slot * s->slot_size;
  auto* hdr = reinterpret_cast<GstShmSlotHeader*>(s->shm + off);
  const uint32_t seq = s->seq * 2 + 1;
  uint32_t fmt = static_cast<uint32_t>(GstPixelFormat::kNV16);
  size_t size = y_size + uv_size;

  GstMapInfo map;
  if (!gst_buffer_map(buf, &map, GST_MAP_READ)) {
    gst_sample_unref(sample);
    return GST_FLOW_ERROR;
  }

  if (s->opt.rga && off_y + y_size <= map.size) {
    rga_info_t src{};
    src.virAddr = map.data + off_y;
    src.format = RK_FORMAT_YCbCr_422_SP;
    src.rect.width = w;
    src.rect.height = h;
    src.rect.wstride = stride;
    src.rect.hstride = h;
    src.rect.format = RK_FORMAT_YCbCr_422_SP;
    src.mmuFlag = 1;
    src.sync_mode = 1;
    rga_info_t dst{};
    if (s->opt.dma && s->dma_pool) {
      dst.fd = s->dma_pool->GetFd(slot);
    } else {
      dst.virAddr = s->shm + off + sizeof(GstShmSlotHeader);
    }
    // v4：DMA 输出统一 NV12（MPP 编码器/UI 着色器都吃 NV12），不再转 I420。
    dst.format = RK_FORMAT_YCbCr_420_SP;
    dst.rect.width = w;
    dst.rect.height = h;
    dst.rect.wstride = stride;
    dst.rect.hstride = (s->opt.dma && s->dma_pool) ? s->dma_ver_stride : h;
    dst.rect.format = dst.format;
    dst.mmuFlag = 1;
    dst.sync_mode = (s->opt.dma && s->dma_pool) ? 0 : 1;
    const int64_t rga_t0 = g_get_monotonic_time();
    const int rga_ret = c_RkRgaBlit(&src, &dst, nullptr);
    const int64_t rga_us = g_get_monotonic_time() - rga_t0;
    static uint64_t rga_n = 0;
    if (rga_n++ == 0) {
      std::fprintf(stderr, "helper: first rga ret=%d dt=%lldus dma=%d\n",
                   rga_ret, (long long)rga_us, s->opt.dma ? 1 : 0);
    }
    if (rga_ret == 0) {
      s->max_rga_us = std::max(s->max_rga_us, rga_us);
      s->sum_rga_us += rga_us;
      if (s->opt.dma && s->dma_pool) {
        fmt = static_cast<uint32_t>(GstPixelFormat::kNV12DmaBuf);
        size = s->dma_frame_size;
      } else {
        fmt = static_cast<uint32_t>(GstPixelFormat::kNV12);
        size = static_cast<size_t>(stride) * h * 3 / 2;
      }
      hdr->magic = kGstSlotMagic;
      hdr->seq = seq;
      hdr->width = w;
      hdr->height = h;
      hdr->stride = stride;
      hdr->format = fmt;
      hdr->pts_us = static_cast<uint64_t>(g_get_monotonic_time());
      hdr->size = static_cast<uint32_t>(size);
      hdr->reserved = (s->opt.dma && s->dma_pool) ? slot : 0;
      std::atomic_thread_fence(std::memory_order_seq_cst);
      hdr->seq = seq + 1;
      if (s->opt.dma && s->ack) {
        const int64_t fin_t0 = g_get_monotonic_time();
        DmaFinishWrite(s->ack, slot, seq + 1);
        s->max_write_us = std::max(s->max_write_us,
                                   g_get_monotonic_time() - fin_t0);
      }
      s->seq++;
      s->frames++;
      s->stat_frames++;
      gst_buffer_unmap(buf, &map);
      gst_sample_unref(sample);
      ReportHelperStats(s, t_cb);
      if (s->opt.num_frames > 0 &&
          s->frames >= static_cast<uint64_t>(s->opt.num_frames)) {
        g_main_loop_quit(s->loop);
      }
      return GST_FLOW_OK;
    }
    std::fprintf(stderr, "helper: RGA NV16->NV12 failed, fallback\n");
  }
  if (size > s->max_payload || off_y + y_size > map.size ||
      off_uv + uv_size > map.size) {
    std::fprintf(stderr,
                 "helper: bad frame %dx%d stride=%d/%d size=%zu raw=%zu\n", w,
                 h, stride, stride_uv, size, map.size);
    gst_buffer_unmap(buf, &map);
    gst_sample_unref(sample);
    return GST_FLOW_ERROR;
  }

  hdr->magic = kGstSlotMagic;
  hdr->seq = seq;
  hdr->width = w;
  hdr->height = h;
  hdr->stride = stride;
  hdr->format = fmt;
  hdr->pts_us = static_cast<uint64_t>(g_get_monotonic_time());
  hdr->size = static_cast<uint32_t>(size);
  hdr->reserved = 0;
  std::atomic_thread_fence(std::memory_order_seq_cst);
  if (!s->opt.no_copy) {
    std::memcpy(s->shm + off + sizeof(GstShmSlotHeader), map.data + off_y,
                y_size);
    std::memcpy(s->shm + off + sizeof(GstShmSlotHeader) + y_size,
                map.data + off_uv, uv_size);
  }
  std::atomic_thread_fence(std::memory_order_seq_cst);
  hdr->seq = seq + 1;
  s->seq++;
  s->frames++;
  s->stat_frames++;
  ReportHelperStats(s, t_cb);

  gst_buffer_unmap(buf, &map);
  gst_sample_unref(sample);

  const int64_t now = g_get_monotonic_time();
  if (s->last_report_us == 0) s->last_report_us = now;
  static uint64_t last_frames = 0;
  if (now - s->last_report_us >= 1000000) {
    const double sec = (now - s->last_report_us) / 1000000.0;
    std::printf("helper: frames=%llu fps=%.1f last=%dx%d stride=%d size=%zu\n",
                static_cast<unsigned long long>(s->frames),
                (s->frames - last_frames) / sec, w, h, stride, size);
    std::fflush(stdout);
    last_frames = s->frames;
    s->last_report_us = now;
  }
  if (s->opt.num_frames > 0 &&
      s->frames >= static_cast<uint64_t>(s->opt.num_frames)) {
    g_main_loop_quit(s->loop);
  }
  return GST_FLOW_OK;
}

gboolean QuitCb(gpointer user_data) {
  g_main_loop_quit(static_cast<GMainLoop*>(user_data));
  return G_SOURCE_REMOVE;
}

gboolean TimeoutCb(gpointer user_data) {
  g_main_loop_quit(static_cast<GMainLoop*>(user_data));
  return G_SOURCE_REMOVE;
}

void Cleanup(State* s) {
  // 先停管线并等状态切换完成，确保 appsink 回调不再提交 RGA，再释放 DMA 池。
  // 否则切档退出时最后几帧可能向已释放的 dst 缓冲提交 RGA，触发
  // rga_mm "dst channel map job buffer failed" 及内核 Oops。
  if (s->pipeline) {
    gst_element_set_state(s->pipeline, GST_STATE_NULL);
    gst_element_get_state(s->pipeline, nullptr, nullptr, 5 * GST_SECOND);
  }
  s->dma_running = false;
  if (s->dma_server_fd >= 0) {
    close(s->dma_server_fd);
    s->dma_server_fd = -1;
  }
  if (s->dma_thread.joinable()) s->dma_thread.join();
  for (int i = 0; i < kMaxDmaConsumers; ++i) {
    if (s->dma_client_fds[i] >= 0) {
      if (s->ack && s->dma_consumer_ids[i] >= 0) {
        UnregisterDmaConsumer(s->ack, s->dma_consumer_ids[i]);
      }
      close(s->dma_client_fds[i]);
      s->dma_client_fds[i] = -1;
      s->dma_consumer_ids[i] = -1;
    }
  }
  if (s->ack) {
    munmap(s->ack, s->ack_size);
    s->ack = nullptr;
  }
  if (s->ack_fd >= 0) {
    close(s->ack_fd);
    s->ack_fd = -1;
  }
  if (!s->ack_name.empty()) {
    const std::string path = "/" + s->ack_name;
    shm_unlink(path.c_str());
  }
  if (!s->opt.dma_socket.empty()) unlink(s->opt.dma_socket.c_str());
  if (s->dma_pool) {
    delete s->dma_pool;
    s->dma_pool = nullptr;
  }
  if (s->pipeline) {
    gst_object_unref(s->pipeline);
    s->pipeline = nullptr;
  }
  if (s->shm) {
    munmap(s->shm, s->shm_size);
    s->shm = nullptr;
  }
  if (s->shm_fd >= 0) {
    close(s->shm_fd);
    s->shm_fd = -1;
  }
  const std::string path = "/" + s->opt.shm_name;
  shm_unlink(path.c_str());
}

}  // namespace

int main(int argc, char** argv) {
  prctl(PR_SET_PDEATHSIG, SIGTERM);
  if (getppid() == 1) return 0;

  Options opt;
  if (!ParseArgs(argc, argv, &opt)) return 2;

  if (opt.dma) {
    opt.slots = DmaBufPool::kNumSlots;
  }
  State state;
  state.opt = opt;
  if (!CreateShm(&state)) return 1;
  if (!CreateDma(&state)) return 1;
  if (!CreateAck(&state)) return 1;
  if (!StartDmaServer(&state)) return 1;

  gst_init(&argc, &argv);
  state.loop = g_main_loop_new(nullptr, FALSE);

  const std::string nb =
      opt.num_frames > 0 ? " num-buffers=" + std::to_string(opt.num_frames) : "";
  const std::string desc =
      "v4l2src device=" + opt.device + nb +
      " ! image/jpeg,width=" + std::to_string(opt.width) +
      ",height=" + std::to_string(opt.height) +
      ",framerate=" + std::to_string(opt.fps) + "/1" +
      " ! jpegparse ! mppjpegdec ! video/x-raw,format=NV16" +
      " ! appsink name=sink emit-signals=true max-buffers=2 drop=true "
      "sync=false";
  std::printf("helper: pipeline: %s\n", desc.c_str());
  std::fflush(stdout);

  GError* err = nullptr;
  state.pipeline = gst_parse_launch(desc.c_str(), &err);
  if (!state.pipeline) {
    std::fprintf(stderr, "helper: pipeline: %s\n", err ? err->message : "?");
    if (err) g_error_free(err);
    Cleanup(&state);
    return 1;
  }

  GstElement* sink = gst_bin_get_by_name(GST_BIN(state.pipeline), "sink");
  if (!sink) {
    std::fprintf(stderr, "helper: no appsink\n");
    Cleanup(&state);
    return 1;
  }
  g_signal_connect(sink, "new-sample", G_CALLBACK(OnSample), &state);
  gst_object_unref(sink);

  GstBus* bus = gst_element_get_bus(state.pipeline);
  gst_bus_add_watch(bus, BusCall, &state);
  gst_object_unref(bus);

  g_unix_signal_add(SIGINT, QuitCb, state.loop);
  g_unix_signal_add(SIGTERM, QuitCb, state.loop);
  if (opt.duration > 0) {
    g_timeout_add_seconds(opt.duration, TimeoutCb, state.loop);
  }

  gst_element_set_state(state.pipeline, GST_STATE_PLAYING);
  g_main_loop_run(state.loop);

  const double elapsed = g_get_monotonic_time() / 1000000.0;
  std::printf("helper: done frames=%llu elapsed=%.2fs\n",
              static_cast<unsigned long long>(state.frames), elapsed);
  std::fflush(stdout);
  Cleanup(&state);
  g_main_loop_unref(state.loop);
  return 0;
}
