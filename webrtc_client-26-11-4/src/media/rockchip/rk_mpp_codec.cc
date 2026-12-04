// rk_mpp_codec.cc — RK3588 MPP H264 hardware encoder/decoder via dlopen

// MPP memory operations (I420↔NV12 conversion) require raw buffer access.
// Disable unsafe-buffer warnings for this file.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunsafe-buffer-usage"

#include "media/rockchip/rk_mpp_codec.h"
#include "media/h265/h265_format.h"
#include "media/rockchip/i420_dma.h"
#include "media/rockchip/nv12_dma.h"

#include <unistd.h>
#include <cstdlib>
#include <cstring>
#include <map>
#include <optional>
#include <vector>

#include "api/scoped_refptr.h"
#include "api/video/encoded_image.h"
#include "api/video/i420_buffer.h"
#include "api/video/nv12_buffer.h"
#include "api/video/video_frame.h"
#include "api/video_codecs/video_codec.h"
#include "modules/video_coding/codecs/h264/include/h264.h"
#include "modules/video_coding/codecs/interface/common_constants.h"
#include "modules/video_coding/include/video_codec_interface.h"
#include "modules/video_coding/include/video_error_codes.h"
#include "rtc_base/logging.h"
#include "rtc_base/time_utils.h"

// ── Real MPP headers from SDK ─────────────────────────
extern "C" {
#include "mpp_buffer.h"
#include "mpp_err.h"
#include "mpp_frame.h"
#include "mpp_meta.h"
#include "mpp_packet.h"
#include "rk_mpi.h"
#include "rk_mpi_cmd.h"
#include "rk_venc_cfg.h"
#include "rk_venc_cmd.h"
}


// ── Runtime MPP loading via dlsym (provided by rk_mpp_stubs.cc) ──
bool MppLibLoad();

static bool MppLoad() {
  return MppLibLoad();
}



#define ALIGN(x,a) (((x)+(a)-1)&~((a)-1))
#define MAX_RETRY 30

// MPP command values from rk_mpi_cmd.h — verified by official mpi_enc_test

namespace webrtc {

namespace {
bool UseMppI420() {
  static const bool enabled = [] {
    const char* env = std::getenv("WEBRTC_MPP_I420");
    return env && std::strcmp(env, "0") != 0;
  }();
  return enabled;
}
}  // namespace

// ── Static decoded hook ───────────────────────────────────────
DecodedImageCallback* MppH264Decoder::decoded_hook_ = nullptr;

void MppH264Decoder::SetDecodedHook(DecodedImageCallback* hook) {
  decoded_hook_ = hook;
}

// ── SDP format / adapter helpers ──────────────────────────────

std::vector<SdpVideoFormat> MppH264EncoderTemplateAdapter::SupportedFormats() {
  return {CreateH264Format(H264Profile::kProfileBaseline, H264Level::kLevel3_1, "1"),
          CreateH264Format(H264Profile::kProfileConstrainedBaseline, H264Level::kLevel3_1, "1")};
}

std::vector<SdpVideoFormat> MppH264DecoderTemplateAdapter::SupportedFormats() {
  return {CreateH264Format(H264Profile::kProfileBaseline, H264Level::kLevel3_1, "1"),
          CreateH264Format(H264Profile::kProfileConstrainedBaseline, H264Level::kLevel3_1, "1")};
}

std::unique_ptr<VideoEncoder> MppH264EncoderTemplateAdapter::CreateEncoder(
    const Environment&, const SdpVideoFormat&) {
  RTC_LOG(LS_INFO) << "MppH264EncoderTemplateAdapter::CreateEncoder";
  if (!MppLoad()) { RTC_LOG(LS_INFO) << "  CreateEncoder: MppLoad failed"; return nullptr; }
  RTC_LOG(LS_INFO) << "  CreateEncoder: OK";
  return std::make_unique<MppH264Encoder>();
}

std::unique_ptr<VideoDecoder> MppH264DecoderTemplateAdapter::CreateDecoder(
    const Environment&, const SdpVideoFormat&) {
  RTC_LOG(LS_INFO) << "MppH264DecoderTemplateAdapter::CreateDecoder";
  if (!MppLoad()) { RTC_LOG(LS_INFO) << "  CreateDecoder: MppLoad failed"; return nullptr; }
  RTC_LOG(LS_INFO) << "  CreateDecoder: OK";
  return std::make_unique<MppH264Decoder>();
}

namespace {
std::vector<SdpVideoFormat> MppH265Formats() {
  // 与 PC 共用同一组 H265 SDP 格式（186 在前）：工厂按
  // name+parameters 精确匹配，reoffer 时 answer level 取 min(local, offer)，
  // 两端列表必须完全一致，否则接收端会退回 NullVideoDecoder。
  return webrtc_media::H265SdpFormats();
}
}  // namespace

std::vector<SdpVideoFormat> MppH265EncoderTemplateAdapter::SupportedFormats() {
  return MppH265Formats();
}

std::vector<SdpVideoFormat> MppH265DecoderTemplateAdapter::SupportedFormats() {
  return MppH265Formats();
}

std::unique_ptr<VideoEncoder> MppH265EncoderTemplateAdapter::CreateEncoder(
    const Environment&, const SdpVideoFormat&) {
  RTC_LOG(LS_INFO) << "MppH265EncoderTemplateAdapter::CreateEncoder";
  if (!MppLoad()) return nullptr;
  return std::make_unique<MppH264Encoder>(MppVideoCodec::kH265);
}

std::unique_ptr<VideoDecoder> MppH265DecoderTemplateAdapter::CreateDecoder(
    const Environment&, const SdpVideoFormat&) {
  RTC_LOG(LS_INFO) << "MppH265DecoderTemplateAdapter::CreateDecoder";
  if (!MppLoad()) return nullptr;
  return std::make_unique<MppH264Decoder>(MppVideoCodec::kH265);
}

// ── MppH264Encoder ────────────────────────────────────────────

struct MppH264Encoder::Impl {
  MppVideoCodec codec = MppVideoCodec::kH264;
  MppCtx ctx = nullptr;
  MppApi* mpi = nullptr;
  MppBufferGroup buf_grp = nullptr;
  MppBuffer frm_buf = nullptr;
  MppBuffer import_buf_ = nullptr;  // DMA-BUF import for zero-copy input
  int imported_fd_ = -1;
  MppBuffer pkt_buf = nullptr;
  EncodedImageCallback* callback = nullptr;
  VideoCodec codec_config = {};
  size_t frame_size = 0;
  int w = 0, h = 0, hor_stride = 0, ver_stride = 0;
  bool ready = false;
  bool needs_reinit = false;  // defer reinit to Encode() for dynamic resolution
  std::vector<uint8_t> sps_pps_;
  std::map<int, MppBuffer> import_cache_;
  uint64_t rate_frames_ = 0;
  int64_t rate_start_ms_ = 0;
  int64_t last_rates_ms_ = 0;
  int last_rc_bps_ = -1;
  int last_rc_fps_ = -1;
  // 编码输出诊断（每秒汇总；默认只在日志里，不影响码流）。
  int target_bps_ = 0;
  int64_t stat_start_ms_ = 0;
  uint64_t stat_frames_ = 0;
  uint64_t stat_bytes_ = 0;
  uint64_t stat_key_frames_ = 0;
  uint64_t stat_key_bytes_ = 0;
  uint64_t max_frame_bytes_ = 0;
  uint64_t max_key_bytes_ = 0;
  int64_t stat_encode_us_ = 0;
  int64_t max_encode_us_ = 0;

  void ReportEncodeStats(size_t len, bool key, int64_t encode_us) {
    const int64_t now_ms = webrtc::TimeMillis();
    if (stat_start_ms_ == 0) stat_start_ms_ = now_ms;
    ++stat_frames_;
    stat_bytes_ += len;
    stat_encode_us_ += encode_us;
    if (encode_us > max_encode_us_) max_encode_us_ = encode_us;
    if (len > max_frame_bytes_) max_frame_bytes_ = len;
    if (key) {
      ++stat_key_frames_;
      stat_key_bytes_ += len;
      if (len > max_key_bytes_) max_key_bytes_ = len;
      RTC_LOG(LS_INFO) << "MppEncoder keyframe len=" << len
                       << " key_total=" << stat_key_frames_;
    }
    const int64_t elapsed = now_ms - stat_start_ms_;
    if (elapsed < 1000) return;
    const double sec = elapsed / 1000.0;
    RTC_LOG(LS_INFO)
        << "MppEncoder out fps=" << stat_frames_ / sec
        << " kbps=" << stat_bytes_ * 8 / 1000.0 / sec
        << " key=" << stat_key_frames_
        << " key_kbps=" << stat_key_bytes_ * 8 / 1000.0 / sec
        << " max_frame=" << max_frame_bytes_
        << " max_key=" << max_key_bytes_
        << " enc_avg_us="
        << (stat_frames_ ? stat_encode_us_ / stat_frames_ : 0)
        << " enc_max_us=" << max_encode_us_
        << " target_kbps=" << target_bps_ / 1000;
    stat_start_ms_ = now_ms;
    stat_frames_ = 0;
    stat_bytes_ = 0;
    stat_key_frames_ = 0;
    stat_key_bytes_ = 0;
    max_frame_bytes_ = 0;
    max_key_bytes_ = 0;
    stat_encode_us_ = 0;
    max_encode_us_ = 0;
  }

  ~Impl() { RTC_LOG(LS_INFO) << "~Impl() enc"; Release(); }

  void Release() {
//    RTC_LOG(LS_INFO) << "  Release: start ready=" << ready;
    ready = false;
    frm_buf = nullptr;
    import_buf_ = nullptr;
    imported_fd_ = -1;
    for (auto& kv : import_cache_) {
      if (kv.second) mpp_buffer_put(kv.second);
    }
    import_cache_.clear();
    pkt_buf = nullptr;
    if (ctx && mpi) {
//      RTC_LOG(LS_INFO) << "  Release: calling reset...";
      mpi->reset(ctx);
//      RTC_LOG(LS_INFO) << "  Release: reset done";
    }
    if (buf_grp) {
//      RTC_LOG(LS_INFO) << "  Release: buf_grp_put...";
      mpp_buffer_group_put(buf_grp);
      buf_grp = nullptr;
//      RTC_LOG(LS_INFO) << "  Release: buf_grp_put done";
    }
    if (ctx) {
//      RTC_LOG(LS_INFO) << "  Release: mpp_destroy...";
      mpp_destroy(ctx);
      ctx = nullptr;
//      RTC_LOG(LS_INFO) << "  Release: mpp_destroy done";
    }
//    RTC_LOG(LS_INFO) << "  Release: done";
  }

  bool InitEncoder() {
    Release();  // free previous resources on reconfig
    if (!MppLibLoad()) { RTC_LOG(LS_ERROR) << "MppLibLoad failed"; return false; }
    RTC_LOG(LS_INFO) << "MPP InitEncoder start";
    MPP_RET ret;

    w = codec_config.width;
    h = codec_config.height;
    hor_stride = ALIGN(w, 8);
    ver_stride = ALIGN(h, 16);
    frame_size = hor_stride * ver_stride * 3 / 2;
//    RTC_LOG(LS_INFO) << "  frame " << w << "x" << h << " stride=" << hor_stride
//                     << "x" << ver_stride << " size=" << frame_size;

    // Step 1: Create MPP context
//    RTC_LOG(LS_INFO) << "  [1/5] mpp_create...";
    ret = mpp_create(&ctx, &mpi);
//    RTC_LOG(LS_INFO) << "  mpp_create ret=" << ret << " ctx=" << (void*)ctx << " mpi=" << (void*)mpi;
    if (ret != MPP_OK) { RTC_LOG(LS_ERROR) << "mpp_create enc failed"; return false; }

    // Step 2: Init encoder
    const MppCodingType coding = codec == MppVideoCodec::kH265
                                     ? MPP_VIDEO_CodingHEVC
                                     : MPP_VIDEO_CodingAVC;
    ret = mpp_init(ctx, MPP_CTX_ENC, coding);
//    RTC_LOG(LS_INFO) << "  mpp_init ret=" << ret;
    if (ret != MPP_OK) { RTC_LOG(LS_ERROR) << "mpp_init enc failed"; return false; }

    // Step 3: Buffer group AFTER init (rk_h264_test order)
//    RTC_LOG(LS_INFO) << "  [3/5] buffer group DRM...";
    ret = mpp_buffer_group_get(&buf_grp, MPP_BUFFER_TYPE_DRM,
                               MPP_BUFFER_INTERNAL, MODULE_TAG, __func__);
//    RTC_LOG(LS_INFO) << "  buf_grp DRM ret=" << ret << " grp=" << (void*)buf_grp;
    if (ret) {
//      RTC_LOG(LS_INFO) << "  buf_grp try ION...";
      ret = mpp_buffer_group_get(&buf_grp, MPP_BUFFER_TYPE_ION,
                                 MPP_BUFFER_INTERNAL, MODULE_TAG, __func__);
//      RTC_LOG(LS_INFO) << "  buf_grp ION ret=" << ret << " grp=" << (void*)buf_grp;
    }
    if (!buf_grp) { RTC_LOG(LS_ERROR) << "buffer group failed"; return false; }
    mpp_buffer_group_limit_config(buf_grp, frame_size, 4);

//    RTC_LOG(LS_INFO) << "  getting frame buffer size=" << frame_size;
    ret = mpp_buffer_get_with_tag(buf_grp, &frm_buf, frame_size, MODULE_TAG, __func__);
//    RTC_LOG(LS_INFO) << "  frm_buf ret=" << ret << " buf=" << (void*)frm_buf;
    if (ret) { RTC_LOG(LS_ERROR) << "frm_buf failed"; return false; }

    // Output packet buffer (official mpi_enc_test pattern)
    ret = mpp_buffer_get_with_tag(buf_grp, &pkt_buf, frame_size, MODULE_TAG, __func__);
//    RTC_LOG(LS_INFO) << "  pkt_buf ret=" << ret << " buf=" << (void*)pkt_buf;
    if (ret) { RTC_LOG(LS_ERROR) << "pkt_buf failed"; return false; }

    // Step 4: Try encoder with defaults only — ENC_SET_CFG returns -2
    // on the board's older library. Set minimal config and move on.
//    RTC_LOG(LS_INFO) << "  [4/4] minimal config, skipping ENC_SET_CFG...";
    {
      MppEncCfg cfg = nullptr;
      mpp_enc_cfg_init(&cfg);
      mpp_enc_cfg_set_s32(cfg, "prep:width", w);
      mpp_enc_cfg_set_s32(cfg, "prep:height", h);
      mpp_enc_cfg_set_s32(cfg, "prep:hor_stride", hor_stride);
      mpp_enc_cfg_set_s32(cfg, "prep:ver_stride", ver_stride);
      mpp_enc_cfg_set_s32(cfg, "prep:format", MPP_FMT_YUV420SP);
      int bps = codec_config.maxBitrate * 1000;
      if (bps <= 0) bps = 300000;
      target_bps_ = bps;
      const int set_mode = mpp_enc_cfg_set_s32(cfg, "rc:mode", 1);
      const int set_target =
          mpp_enc_cfg_set_s32(cfg, "rc:bps_target", bps);
      const int set_max =
          mpp_enc_cfg_set_s32(cfg, "rc:bps_max", bps * 12 / 10);
      const int set_min =
          mpp_enc_cfg_set_s32(cfg, "rc:bps_min", bps / 2);
      const int set_gop = mpp_enc_cfg_set_s32(cfg, "rc:gop", 60);
      const int fps = codec_config.maxFramerate > 0
                          ? codec_config.maxFramerate
                          : 30;
      mpp_enc_cfg_set_s32(cfg, "rc:fps_in_flex", 0);
      mpp_enc_cfg_set_s32(cfg, "rc:fps_in_num", fps);
      mpp_enc_cfg_set_s32(cfg, "rc:fps_in_denom", 1);
      mpp_enc_cfg_set_s32(cfg, "rc:fps_out_num", fps);
      mpp_enc_cfg_set_s32(cfg, "rc:fps_out_denom", 1);
      // 与官方 mpi_rc2_test 对齐：必须给出 QP 范围，否则 MPP 默认画质
      // 过高，rc:bps_target 压不住实际输出。
      if (codec == MppVideoCodec::kH265) {
        mpp_enc_cfg_set_s32(cfg, "h265:qp_init", 26);
        mpp_enc_cfg_set_s32(cfg, "h265:qp_max", 51);
        mpp_enc_cfg_set_s32(cfg, "h265:qp_min", 10);
        mpp_enc_cfg_set_s32(cfg, "h265:qp_max_i", 46);
        mpp_enc_cfg_set_s32(cfg, "h265:qp_min_i", 18);
      } else {
        mpp_enc_cfg_set_s32(cfg, "h264:profile", 100);
        mpp_enc_cfg_set_s32(cfg, "h264:level", 40);
        mpp_enc_cfg_set_s32(cfg, "h264:cabac_en", 1);
        mpp_enc_cfg_set_s32(cfg, "h264:cabac_idc", 0);
        mpp_enc_cfg_set_s32(cfg, "h264:trans8x8", 1);
        mpp_enc_cfg_set_s32(cfg, "h264:qp_init", 26);
        mpp_enc_cfg_set_s32(cfg, "h264:qp_max", 51);
        mpp_enc_cfg_set_s32(cfg, "h264:qp_min", 10);
        mpp_enc_cfg_set_s32(cfg, "h264:qp_max_i", 46);
        mpp_enc_cfg_set_s32(cfg, "h264:qp_min_i", 18);
      }
      // 与官方 sample 对齐：默认不在码率溢出时丢帧。
      mpp_enc_cfg_set_u32(cfg, "rc:drop_mode", 0);
      mpp_enc_cfg_set_u32(cfg, "rc:drop_thd", 20);
      mpp_enc_cfg_set_u32(cfg, "rc:drop_gap", 1);
      mpp_enc_cfg_set_u32(cfg, "rc:debreath_en", 0);
      mpp_enc_cfg_set_s32(cfg, "codec:type", coding);
      const MPP_RET cfg_ret = mpi->control(ctx, MPP_ENC_SET_CFG, cfg);
      mpp_enc_cfg_deinit(cfg);
      RTC_LOG(LS_INFO) << "MPP ENC_SET_CFG ret=" << cfg_ret
                       << " set_ret mode/target/max/min/gop="
                       << set_mode << "/" << set_target << "/" << set_max
                       << "/" << set_min << "/" << set_gop
                       << " target_bps=" << bps << " fps=" << fps;
    }

    ready = true;
    RTC_LOG(LS_INFO) << "MPP encoder ready " << w << "x" << h
                     << " SPS/PPS=" << sps_pps_.size() << "B";
    return true;
  }

  int32_t EncodeOne(const VideoFrame& frame,
                    const std::vector<VideoFrameType>* frame_types) {
//    RTC_LOG(LS_INFO) << "  EncodeOne: start";
    // Only encode frames matching the configured resolution.
    // Quality scaler may downscale frames that MPP can't handle at
    // current bitrate; skip them rather than reconfiguring.
    int fw = frame.width(), fh = frame.height();
    if (fw != w || fh != h) {
      static std::atomic<uint64_t> skip_n{0};
      const uint64_t n = skip_n.fetch_add(1) + 1;
      if (n == 1 || n % 30 == 0) {
        RTC_LOG(LS_INFO) << "MppEncoder skip size " << fw << "x" << fh
                         << " configured " << w << "x" << h << " n=" << n;
      }
      return WEBRTC_VIDEO_CODEC_OK;
    }
    {
      const int64_t now_ms = webrtc::TimeMillis();
      ++rate_frames_;
      if (rate_start_ms_ == 0) {
        rate_start_ms_ = now_ms;
      } else if (now_ms - rate_start_ms_ >= 1000) {
        RTC_LOG(LS_INFO) << "MppEncoder input fps="
                         << rate_frames_ * 1000.0 / (now_ms - rate_start_ms_);
        rate_frames_ = 0;
        rate_start_ms_ = now_ms;
      }
    }
    int ys = w * h, uvs = ys / 4;
//    RTC_LOG(LS_INFO) << "  EncodeOne: get buf ptr...";
    uint8_t* dst = (uint8_t*)mpp_buffer_get_ptr_with_caller(frm_buf, __func__);
//    RTC_LOG(LS_INFO) << "  EncodeOne: buf ptr=" << (void*)dst << " ys=" << ys;

    // Init MPP frame before data copy so import path can set buffer
//    RTC_LOG(LS_INFO) << "  EncodeOne: frame init...";
    MppFrame frm = nullptr;
    mpp_frame_init(&frm);
    mpp_frame_set_width(frm, w);
    mpp_frame_set_height(frm, h);
    mpp_frame_set_hor_stride(frm, hor_stride);
    mpp_frame_set_ver_stride(frm, ver_stride);
    const bool use_i420 = UseMppI420();
    mpp_frame_set_fmt(frm, use_i420 ? MPP_FMT_YUV420P : MPP_FMT_YUV420SP);

    auto buf = frame.video_frame_buffer();
    if (buf->type() == webrtc::VideoFrameBuffer::Type::kNV12) {
      auto* nv12_buf = static_cast<const webrtc::NV12BufferInterface*>(buf.get());
      int external_fd = GetNv12DmaBufFd(frame);
      if (external_fd >= 0) {
        // 按 fd 缓存 import 结果：DMA 环有 8 个不同 fd，逐帧 import 会成为瓶颈。
        MppBuffer imported = nullptr;
        auto it = import_cache_.find(external_fd);
        if (it != import_cache_.end()) {
          imported = it->second;
        } else {
          MppBufferInfo info;
          memset(&info, 0, sizeof(info));
          info.type = MPP_BUFFER_TYPE_DRM;
          info.fd = external_fd;
          info.size = frame_size;
          if (mpp_buffer_import_with_tag(nullptr, &info, &imported, MODULE_TAG,
                                         __func__) == MPP_OK) {
            import_cache_[external_fd] = imported;
          } else {
            imported = nullptr;
          }
        }
        if (imported) {
          mpp_frame_set_buffer(frm, imported);
        } else {
//          RTC_LOG(LS_WARNING) << "  DMA-BUF import failed, CPU fallback";
          memcpy(dst, nv12_buf->DataY(), ys);
          memcpy(dst + ys, nv12_buf->DataUV(), uvs * 2);
          mpp_frame_set_buffer(frm, frm_buf);
        }
      } else {
//        RTC_LOG(LS_INFO) << "  EncodeOne: srcY=" << (void*)nv12_buf->DataY() << " srcUV=" << (void*)nv12_buf->DataUV() << " (NV12 path)";
        memcpy(dst, nv12_buf->DataY(), ys);
        memcpy(dst + ys, nv12_buf->DataUV(), uvs * 2);
        mpp_frame_set_buffer(frm, frm_buf);
      }
    } else {
      const int i420_fd = GetI420DmaBufFd(frame);
      if (i420_fd >= 0) {
        if (i420_fd != imported_fd_) {
          if (import_buf_) { mpp_buffer_put(import_buf_); import_buf_ = nullptr; }
          MppBufferInfo info;
          memset(&info, 0, sizeof(info));
          info.type = MPP_BUFFER_TYPE_DRM;
          info.fd = i420_fd;
          info.size = frame_size;
          MPP_RET ret = mpp_buffer_import_with_tag(
              nullptr, &info, &import_buf_, MODULE_TAG, __func__);
          imported_fd_ = (ret == MPP_OK) ? i420_fd : -1;
        }
        if (import_buf_) {
          mpp_frame_set_fmt(frm, MPP_FMT_YUV420P);
          mpp_frame_set_buffer(frm, import_buf_);
          goto frame_ready;
        }
      }
      {
      scoped_refptr<I420BufferInterface> i420 =
          frame.video_frame_buffer()->ToI420();
      if (!i420) { RTC_LOG(LS_ERROR) << "  ToI420 failed"; return WEBRTC_VIDEO_CODEC_ERROR; }
      const bool i420_copy = use_i420 || i420_fd >= 0;
      if (i420_copy) {
        mpp_frame_set_fmt(frm, MPP_FMT_YUV420P);
        // I420 layout: Y plane, then U, then V, all with aligned strides.
        const int ys_aligned = hor_stride * ver_stride;
        const int uv_w = (w + 1) / 2;
        const int uv_h = (h + 1) / 2;
        const int uv_stride = hor_stride / 2;
        uint8_t* dst_y = dst;
        uint8_t* dst_u = dst + ys_aligned;
        uint8_t* dst_v = dst_u + uv_stride * ver_stride / 2;
        for (int y = 0; y < h; ++y) {
          memcpy(dst_y + y * hor_stride, i420->DataY() + y * i420->StrideY(),
                 w);
        }
        for (int y = 0; y < uv_h; ++y) {
          memcpy(dst_u + y * uv_stride, i420->DataU() + y * i420->StrideU(),
                 uv_w);
          memcpy(dst_v + y * uv_stride, i420->DataV() + y * i420->StrideV(),
                 uv_w);
        }
      } else {
        memcpy(dst, i420->DataY(), ys);
        const uint8_t* u = i420->DataU();
        const uint8_t* v = i420->DataV();
        for (int i = 0; i < uvs; i++) {
          dst[ys + i*2]     = u[i];
          dst[ys + i*2 + 1] = v[i];
        }
      }
      mpp_frame_set_buffer(frm, frm_buf);
      }
    }

frame_ready:
    // Force IDR frame when WebRTC requests a keyframe (PLI/FIR)
    if (frame_types) {
      for (auto t : *frame_types) {
        if (t == VideoFrameType::kVideoFrameKey) {
//          RTC_LOG(LS_INFO) << "  EncodeOne: forcing IDR frame";
          mpi->control(ctx, MPP_ENC_SET_IDR_FRAME, nullptr);
          break;
        }
      }
    }

    // Official pattern: pre-allocated packet buffer, attach to frame metadata
    MppPacket pkt = nullptr;
    mpp_packet_init_with_buffer(&pkt, pkt_buf);
    mpp_packet_set_length(pkt, 0);
    MppMeta meta = mpp_frame_get_meta(frm);
    mpp_meta_set_packet(meta, KEY_OUTPUT_PACKET, pkt);

//    RTC_LOG(LS_INFO) << "  EncodeOne: put_frame...";
    const int64_t encode_t0_us = webrtc::TimeMicros();
    mpi->encode_put_frame(ctx, frm);
//    RTC_LOG(LS_INFO) << "  EncodeOne: put_frame done, deinit frame...";
    mpp_frame_deinit(&frm);
//    RTC_LOG(LS_INFO) << "  EncodeOne: get packet loop (MAX_RETRY=" << MAX_RETRY << ")...";

    int tries = 0;
    for (; tries < MAX_RETRY; tries++) {
      MPP_RET ret = mpi->encode_get_packet(ctx, &pkt);
      if (tries == 0) {
//        RTC_LOG(LS_INFO) << "  EncodeOne: 1st get_packet ret=" << ret
//                         << " pkt=" << (void*)pkt
//                         << " len=" << (pkt ? mpp_packet_get_length(pkt) : 0);
      }
      if (ret == MPP_OK && mpp_packet_get_length(pkt) > 0) break;
      usleep(1000);
    }
//    RTC_LOG(LS_INFO) << "  EncodeOne: tries=" << tries
//                     << " pkt=" << (void*)pkt
//                     << " len=" << (pkt ? mpp_packet_get_length(pkt) : 0);
    if (tries >= MAX_RETRY || !pkt) {
      mpp_packet_deinit(&pkt);
//      RTC_LOG(LS_INFO) << "  EncodeOne: no output (dropped)";
      return WEBRTC_VIDEO_CODEC_OK;
    }

    size_t len = mpp_packet_get_length(pkt);
    void*  data = mpp_packet_get_pos(pkt);
    if (!data || !len) {
      mpp_packet_deinit(&pkt);
      return WEBRTC_VIDEO_CODEC_OK;
    }

    EncodedImage img;
    img.SetEncodedData(EncodedImageBuffer::Create((uint8_t*)data, len));
    img.SetRtpTimestamp(frame.rtp_timestamp());
    img.capture_time_ms_ = frame.render_time_ms();

    bool is_key = frame_types &&
        std::find(frame_types->begin(), frame_types->end(),
                  VideoFrameType::kVideoFrameKey) != frame_types->end();
    img._frameType = is_key ? VideoFrameType::kVideoFrameKey
                            : VideoFrameType::kVideoFrameDelta;
    const int64_t encode_us = webrtc::TimeMicros() - encode_t0_us;
    ReportEncodeStats(len, is_key, encode_us);

    {
      uint8_t* d = (uint8_t*)data;
      char hex_buf[64];
      snprintf(hex_buf, sizeof(hex_buf), "%02x %02x %02x %02x %02x %02x %02x %02x",
               d[0], d[1], d[2], d[3], d[4], d[5], d[6], d[7]);
//      RTC_LOG(LS_INFO) << "  EncodeOne: len=" << len << " key=" << (is_key ? 1 : 0) << " hex=[" << hex_buf << "]";
    }

    if (callback) {
//      RTC_LOG(LS_INFO) << "  EncodeOne: calling callback...";
      CodecSpecificInfo codec_specific;
      codec_specific.codecType = codec == MppVideoCodec::kH265
                                     ? kVideoCodecH265
                                     : kVideoCodecH264;
      codec_specific.codecSpecific.H264.packetization_mode = H264PacketizationMode::NonInterleaved;
      codec_specific.codecSpecific.H264.temporal_idx = kNoTemporalIdx;
      codec_specific.codecSpecific.H264.idr_frame = is_key;
      codec_specific.codecSpecific.H264.base_layer_sync = false;
      callback->OnEncodedImage(img, &codec_specific);
//      RTC_LOG(LS_INFO) << "  EncodeOne: callback done";
    }
//    RTC_LOG(LS_INFO) << "  EncodeOne: deinit pkt...";
    mpp_packet_deinit(&pkt);
//    RTC_LOG(LS_INFO) << "  EncodeOne: done, returning OK";
    return WEBRTC_VIDEO_CODEC_OK;
  }
};

MppH264Encoder::MppH264Encoder(MppVideoCodec codec)
    : impl_(std::make_unique<Impl>()) {
  impl_->codec = codec;
}
MppH264Encoder::~MppH264Encoder() = default;

int32_t MppH264Encoder::InitEncode(const VideoCodec* c, const Settings&) {
  impl_->codec_config = *c;
  if (impl_->ready) {
    // Quality scaler changed resolution without Release() first.
    // Defer reinit to next Encode() to avoid nested reinit in callback.
//    RTC_LOG(LS_INFO) << "InitEncode: defer reinit " << c->width << "x" << c->height;
    impl_->needs_reinit = true;
    return WEBRTC_VIDEO_CODEC_OK;
  }
  // Release() was called first (ready=false). Do full reinit now.
  impl_->needs_reinit = false;
  if (!impl_->InitEncoder()) return WEBRTC_VIDEO_CODEC_ERROR;
  return WEBRTC_VIDEO_CODEC_OK;
}

int32_t MppH264Encoder::Encode(const VideoFrame& f,
                               const std::vector<VideoFrameType>* frame_types) {
//  RTC_LOG(LS_INFO) << "Encode called, ready=" << (impl_ && impl_->ready);
  if (impl_ && impl_->needs_reinit) {
//    RTC_LOG(LS_INFO) << "Encode: applying deferred reinit";
    impl_->Release();
    if (!impl_->InitEncoder()) return WEBRTC_VIDEO_CODEC_ERROR;
    impl_->needs_reinit = false;
  }
  int32_t ret = impl_ && impl_->ready ? impl_->EncodeOne(f, frame_types)
                                      : WEBRTC_VIDEO_CODEC_UNINITIALIZED;
//  RTC_LOG(LS_INFO) << "Encode returned " << ret;
  return ret;
}

int32_t MppH264Encoder::RegisterEncodeCompleteCallback(
    EncodedImageCallback* cb) {
  if (impl_) impl_->callback = cb;
  return WEBRTC_VIDEO_CODEC_OK;
}

int32_t MppH264Encoder::Release() {
  RTC_LOG(LS_INFO) << "MppH264Encoder::Release() — deferred";
  if (impl_) { impl_->ready = false; impl_->needs_reinit = true; }
  return WEBRTC_VIDEO_CODEC_OK;
}

void MppH264Encoder::SetRates(const RateControlParameters& p) {
  if (!impl_ || !impl_->ctx || !impl_->mpi) return;
  int bps = p.bitrate.get_sum_kbps() * 1000;
  const int fps = static_cast<int>(p.framerate_fps + 0.5);
  // MPP_ENC_SET_CFG 会触发一次 RC 重配置；目标未变化时不要每秒重发，
  // 否则低目标切换后容易出现一帧/一秒的码率突发并推高 pacer。
  if (bps == impl_->last_rc_bps_ && fps == impl_->last_rc_fps_) return;
  impl_->last_rc_bps_ = bps;
  impl_->last_rc_fps_ = fps;
  impl_->target_bps_ = bps;
  MppEncCfg cfg = nullptr;
  mpp_enc_cfg_init(&cfg);
  const int set_mode = mpp_enc_cfg_set_s32(cfg, "rc:mode", 1);
  const int set_target = mpp_enc_cfg_set_s32(cfg, "rc:bps_target", bps);
  const int set_max = mpp_enc_cfg_set_s32(cfg, "rc:bps_max", bps * 12 / 10);
  const int set_min = mpp_enc_cfg_set_s32(cfg, "rc:bps_min", bps / 2);
  const int set_gop = mpp_enc_cfg_set_s32(cfg, "rc:gop", 60);
  if (fps > 0) {
    mpp_enc_cfg_set_s32(cfg, "rc:fps_in_flex", 0);
    mpp_enc_cfg_set_s32(cfg, "rc:fps_in_num", fps);
    mpp_enc_cfg_set_s32(cfg, "rc:fps_in_denom", 1);
    mpp_enc_cfg_set_s32(cfg, "rc:fps_out_num", fps);
    mpp_enc_cfg_set_s32(cfg, "rc:fps_out_denom", 1);
  }
  if (impl_->codec != MppVideoCodec::kH265) {
    // H264 在动态码率更新时需要重新带 QP；H265 只放在 InitEncoder，
    // 每次 SetRates 重发 QP 会干扰其码控（低 BWE 时输出反而冲高）。
    mpp_enc_cfg_set_s32(cfg, "h264:profile", 100);
    mpp_enc_cfg_set_s32(cfg, "h264:level", 40);
    mpp_enc_cfg_set_s32(cfg, "h264:cabac_en", 1);
    mpp_enc_cfg_set_s32(cfg, "h264:cabac_idc", 0);
    mpp_enc_cfg_set_s32(cfg, "h264:trans8x8", 1);
    mpp_enc_cfg_set_s32(cfg, "h264:qp_init", 26);
    mpp_enc_cfg_set_s32(cfg, "h264:qp_max", 51);
    mpp_enc_cfg_set_s32(cfg, "h264:qp_min", 10);
    mpp_enc_cfg_set_s32(cfg, "h264:qp_max_i", 46);
    mpp_enc_cfg_set_s32(cfg, "h264:qp_min_i", 18);
  }
  const MPP_RET cfg_ret = impl_->mpi->control(impl_->ctx, MPP_ENC_SET_CFG, cfg);
  mpp_enc_cfg_deinit(cfg);
  const int64_t now_ms = webrtc::TimeMillis();
  if (now_ms - impl_->last_rates_ms_ >= 1000) {
    impl_->last_rates_ms_ = now_ms;
    RTC_LOG(LS_INFO) << "MppEncoder SetRates bps=" << bps
                     << " fps=" << p.framerate_fps
                     << " cfg_ret=" << cfg_ret
                     << " set_ret=" << set_mode << "/" << set_target
                     << "/" << set_max << "/" << set_min << "/" << set_gop;
  }
}

VideoEncoder::EncoderInfo MppH264Encoder::GetEncoderInfo() const {
  EncoderInfo i;
  i.implementation_name = "RK3588 MPP H264";
  i.is_hardware_accelerated = true;
  // 编码器可以直接吃 NV12/DMA-BUF：声明 native handle，避免 WebRTC 在
  // 编码前调用 ToI420()（DMA 缓冲的 ToI420 会走 RGA，既慢又违反进程约束）。
  i.supports_native_handle = true;
  // MPP 自带码控；声明可信后 WebRTC 不再用 FrameDropper 预丢帧。
  i.has_trusted_rate_controller = true;
  i.scaling_settings = VideoEncoder::ScalingSettings::kOff;
  // Prevent quality scaler from downscaling below configured resolution.
  // MPP encoder needs reinit on resolution change; keeping it stable
  // avoids the reconfiguration cascade.
  if (impl_) {
    i.scaling_settings.min_pixels_per_frame = impl_->w * impl_->h;
  }
  if (UseMppI420()) {
    i.preferred_pixel_formats = {VideoFrameBuffer::Type::kI420,
                                 VideoFrameBuffer::Type::kNV12};
  } else {
    i.preferred_pixel_formats = {VideoFrameBuffer::Type::kNV12};
  }
  i.resolution_bitrate_limits = {
      VideoEncoder::ResolutionBitrateLimits(640 * 480, 150000, 100000, 2000000)};
  return i;
}

// ── MppH264Decoder ────────────────────────────────────────────

struct MppH264Decoder::Impl {
  MppVideoCodec codec = MppVideoCodec::kH264;
  MppCtx ctx = nullptr;
  MppApi* mpi = nullptr;
  MppBufferGroup frm_grp = nullptr;
  int w = 0, h = 0, hor_stride = 0, ver_stride = 0;
  size_t buf_size = 0;
  bool info_ready = false;
  int last_nv12_fd_ = -1;
  DecodedImageCallback* callback = nullptr;

  ~Impl() { Release(); }

  void Release() {
    info_ready = false;
    if (ctx && mpi) { mpi->reset(ctx); }
    if (frm_grp) { mpp_buffer_group_put(frm_grp); frm_grp = nullptr; }
    if (ctx)      { mpp_destroy(ctx); ctx = nullptr; }
  }

  bool InitDecoder() {
    Release();  // free previous resources on reconfig
    if (!MppLibLoad()) { RTC_LOG(LS_ERROR) << "MppLibLoad failed"; return false; }
    MPP_RET ret;
    ret = mpp_create(&ctx, &mpi);
    if (ret) { RTC_LOG(LS_ERROR) << "mpp_create dec failed"; return false; }
    const MppCodingType coding = codec == MppVideoCodec::kH265
                                     ? MPP_VIDEO_CodingHEVC
                                     : MPP_VIDEO_CodingAVC;
    ret = mpp_init(ctx, MPP_CTX_DEC, coding);
    if (ret) { RTC_LOG(LS_ERROR) << "mpp_init dec failed"; return false; }

    RK_U32 split = 1;
    mpi->control(ctx, MPP_DEC_SET_PARSER_SPLIT_MODE, &split);

    info_ready = false;
    RTC_LOG(LS_INFO) << "MPP decoder ready";
    return true;
  }

  int32_t DecodeOne(const EncodedImage& input_image, int64_t render_time_ms) {
    MPP_RET ret;
    MppPacket packet = nullptr;
    mpp_packet_init(&packet, (void*)input_image.data(), input_image.size());

    int pkt_done = 0;
    for (int tries = 0; tries < MAX_RETRY; tries++) {
      ret = mpi->decode_put_packet(ctx, packet);
      if (ret == MPP_OK) { pkt_done = 1; break; }
      usleep(1000);
    }
    mpp_packet_deinit(&packet);
    if (!pkt_done) return WEBRTC_VIDEO_CODEC_ERROR;

    // Drain ALL available frames from MPP's output queue.
    // MPP decodes in batches — multiple frames may be ready after a
    // few packets. Only taking one per DecodeOne causes bursty output
    // (3-5s smooth, 1s freeze). Loop until no more frames are available.
    int frames_decoded = 0;
    while (true) {
      MppFrame frame = nullptr;
      ret = mpi->decode_get_frame(ctx, &frame);
      if (ret != MPP_OK || !frame) {
        if (frames_decoded == 0) {
          // First attempt returned nothing — try a few more times
          for (int tries = 0; tries < MAX_RETRY && !frame; tries++) {
            usleep(1000);
            ret = mpi->decode_get_frame(ctx, &frame);
            if (ret == MPP_OK && frame) break;
          }
          if (!frame) return WEBRTC_VIDEO_CODEC_OK;
        } else {
          break;  // No more frames in queue, done draining
        }
      }

      if (mpp_frame_get_info_change(frame)) {
        w = mpp_frame_get_width(frame);
        h = mpp_frame_get_height(frame);
        hor_stride = mpp_frame_get_hor_stride(frame);
        ver_stride = mpp_frame_get_ver_stride(frame);
        buf_size = mpp_frame_get_buf_size(frame);

        RTC_LOG(LS_INFO) << "Decoder info change: " << w << "x" << h
                         << " stride=" << hor_stride << "x" << ver_stride
                         << " buf=" << buf_size;

        if (frm_grp) mpp_buffer_group_put(frm_grp);
        ret = mpp_buffer_group_get(&frm_grp, MPP_BUFFER_TYPE_DRM, MPP_BUFFER_INTERNAL, "rk", __func__);
        if (ret)
          ret = mpp_buffer_group_get(&frm_grp, MPP_BUFFER_TYPE_ION, MPP_BUFFER_INTERNAL, "rk", __func__);
        mpp_buffer_group_limit_config(frm_grp, buf_size, 24);

        mpi->control(ctx, MPP_DEC_SET_EXT_BUF_GROUP, frm_grp);
        mpi->control(ctx, MPP_DEC_SET_INFO_CHANGE_READY, NULL);
        info_ready = true;

        mpp_frame_deinit(&frame);
        continue;  // info_change frame, no pixel data
      }

      if (!info_ready) {
        mpp_frame_deinit(&frame);
        continue;
      }

      MppBuffer dec_buf = mpp_frame_get_buffer(frame);
      if (!dec_buf) {
        mpp_frame_deinit(&frame);
        continue;
      }

      // Export MPP dma-buf fd for zero-copy RGA source
      last_nv12_fd_ = mpp_buffer_get_fd(dec_buf);

      uint8_t* src = (uint8_t*)mpp_buffer_get_ptr_with_caller(dec_buf, __func__);
      // v4：NV12 直传，不再 CPU 解交织成 I420。
      scoped_refptr<NV12Buffer> nv12 = NV12Buffer::Create(w, h);
      if (!nv12) {
        mpp_frame_deinit(&frame);
        continue;
      }
      const int uv_h = (h + 1) / 2;
      const size_t y_plane = static_cast<size_t>(hor_stride) * ver_stride;
      for (int row = 0; row < h; ++row) {
        memcpy(nv12->MutableDataY() + static_cast<size_t>(row) * nv12->StrideY(),
               src + static_cast<size_t>(row) * hor_stride, w);
      }
      for (int row = 0; row < uv_h; ++row) {
        memcpy(nv12->MutableDataUV() +
                   static_cast<size_t>(row) * nv12->StrideUV(),
               src + y_plane + static_cast<size_t>(row) * hor_stride, w);
      }

      VideoFrame decoded_frame = VideoFrame::Builder()
          .set_video_frame_buffer(nv12)
          .set_rtp_timestamp(input_image.RtpTimestamp())
          .set_ntp_time_ms(input_image.NtpTimeMs())
          .set_timestamp_us(TimeMicros())
          .build();

      if (callback) {
        // render_time_ms 不是 decode time；交给 generic_decoder 计算。
        callback->Decoded(decoded_frame, std::nullopt, std::nullopt);
      }
      if (MppH264Decoder::decoded_hook_) {
        MppH264Decoder::decoded_hook_->Decoded(decoded_frame, std::nullopt,
                                               std::nullopt);
      }

      mpp_frame_deinit(&frame);
      frames_decoded++;
    }
    return WEBRTC_VIDEO_CODEC_OK;
  }
};

MppH264Decoder::MppH264Decoder(MppVideoCodec codec)
    : impl_(std::make_unique<Impl>()) {
  impl_->codec = codec;
}
MppH264Decoder::~MppH264Decoder() = default;

int MppH264Decoder::GetLastNV12Fd() const {
  return impl_ ? impl_->last_nv12_fd_ : -1;
}

bool MppH264Decoder::Configure(const Settings&) {
  if (!impl_->InitDecoder()) return false;
  return true;
}

int32_t MppH264Decoder::Decode(const EncodedImage& input_image,
                               int64_t render_time_ms) {
  if (!impl_) return WEBRTC_VIDEO_CODEC_UNINITIALIZED;
  return impl_->DecodeOne(input_image, render_time_ms);
}

int32_t MppH264Decoder::RegisterDecodeCompleteCallback(
    DecodedImageCallback* cb) {
  if (impl_) impl_->callback = cb;
  return WEBRTC_VIDEO_CODEC_OK;
}

int32_t MppH264Decoder::Release() {
  if (impl_) impl_->Release();  // clean up MPP resources, keep impl_ alive
  return WEBRTC_VIDEO_CODEC_OK;
}

VideoDecoder::DecoderInfo MppH264Decoder::GetDecoderInfo() const {
  DecoderInfo i;
  i.implementation_name = impl_ && impl_->codec == MppVideoCodec::kH265
                              ? "RK3588 MPP H265"
                              : "RK3588 MPP H264";
  i.is_hardware_accelerated = true;
  return i;
}

}  // namespace webrtc
