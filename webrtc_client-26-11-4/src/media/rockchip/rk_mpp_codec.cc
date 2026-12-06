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
const char* MppCodecName(MppVideoCodec codec) {
  return codec == MppVideoCodec::kH265 ? "H265" : "H264";
}

int MppEnvInt(const char* name, int fallback) {
  const char* env = std::getenv(name);
  if (env == nullptr || *env == '\0') return fallback;
  return std::atoi(env);
}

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
  bool input_logged_ = false;
  // 编码输出诊断（每秒汇总；默认只在日志里，不影响码流）。
  int target_bps_ = 0;
  int64_t stat_start_ms_ = 0;
  uint64_t stat_frames_ = 0;
  uint64_t stat_bytes_ = 0;
  uint64_t stat_key_frames_ = 0;
  uint64_t stat_key_bytes_ = 0;
  uint64_t stat_idr_frames_ = 0;  // 包内真实 IDR/IRAP 数量（只读诊断）
  uint64_t stat_vps_ = 0;
  uint64_t stat_sps_ = 0;
  uint64_t stat_pps_ = 0;
  uint64_t stat_setrates_ = 0;
  uint64_t stat_fps_chg_ = 0;
  int64_t last_nal_log_ms_ = 0;
  int64_t last_cfg_apply_ms_ = 0;
  uint64_t max_frame_bytes_ = 0;
  uint64_t max_key_bytes_ = 0;
  int64_t stat_encode_us_ = 0;
  int64_t max_encode_us_ = 0;
  int64_t stat_qp_sum_ = 0;
  int stat_qp_frames_ = 0;
  int last_rt_bps_ = -1;

  // 扫描编码包里的 Annex-B NAL 类型（只读诊断）。
  struct NalInfo {
    bool idr = false;
    bool vps = false;
    bool sps = false;
    bool pps = false;
    int irap_type = -1;
  };

  NalInfo ScanNals(const uint8_t* p, size_t n) const {
    NalInfo info;
    const bool h265 = codec == MppVideoCodec::kH265;
    for (size_t i = 0; i + 3 < n; ++i) {
      size_t sc = 0;
      if (p[i] == 0 && p[i + 1] == 0) {
        if (p[i + 2] == 1) {
          sc = 3;
        } else if (i + 3 < n && p[i + 2] == 0 && p[i + 3] == 1) {
          sc = 4;
        }
      }
      if (sc == 0) continue;
      const size_t off = i + sc;
      if (off + 2 > n) break;
      if (h265) {
        const int t = (p[off] >> 1) & 0x3F;
        if (t == 32) info.vps = true;
        if (t == 33) info.sps = true;
        if (t == 34) info.pps = true;
        if (t >= 16 && t <= 23) {
          info.idr = true;
          info.irap_type = t;  // 16-18 BLA, 19/20 IDR, 21 CRA
        }
      } else {
        const int t = p[off] & 0x1F;
        if (t == 7) info.sps = true;
        if (t == 8) info.pps = true;
        if (t == 5) {
          info.idr = true;
          info.irap_type = 5;
        }
      }
      i = off;
    }
    return info;
  }

  void ReportEncodeStats(size_t len, bool key, int64_t encode_us, int qp,
                         int rt_bps, bool packet_idr) {
    const int64_t now_ms = webrtc::TimeMillis();
    if (stat_start_ms_ == 0) stat_start_ms_ = now_ms;
    ++stat_frames_;
    if (packet_idr) ++stat_idr_frames_;
    stat_bytes_ += len;
    stat_encode_us_ += encode_us;
    if (qp >= 0) {
      stat_qp_sum_ += qp;
      ++stat_qp_frames_;
    }
    if (rt_bps > 0) last_rt_bps_ = rt_bps;
    if (encode_us > max_encode_us_) max_encode_us_ = encode_us;
    if (len > max_frame_bytes_) max_frame_bytes_ = len;
    if (key) {
      ++stat_key_frames_;
      stat_key_bytes_ += len;
      if (len > max_key_bytes_) max_key_bytes_ = len;
      RTC_LOG(LS_INFO) << "MppEncoder keyframe len=" << len
                       << " key_total=" << stat_key_frames_;
    }
    if (len > 80000 || encode_us > 20000) {
      RTC_LOG(LS_WARNING) << "MppEncoder abnormal frame codec="
                          << MppCodecName(codec) << " " << w << "x" << h
                          << " len=" << len << " key=" << (key ? 1 : 0)
                          << " encode_us=" << encode_us
                          << " target_kbps=" << target_bps_ / 1000;
    }
    const int64_t elapsed = now_ms - stat_start_ms_;
    if (elapsed < 1000) return;
    const double sec = elapsed / 1000.0;
    RTC_LOG(LS_INFO)
        << "MppEncoder out codec=" << MppCodecName(codec)
        << " " << w << "x" << h
        << " fps=" << stat_frames_ / sec
        << " kbps=" << stat_bytes_ * 8 / 1000.0 / sec
        << " key=" << stat_key_frames_
        << " idr=" << stat_idr_frames_
        << " vps/sps/pps=" << stat_vps_ << "/" << stat_sps_ << "/"
        << stat_pps_
        << " setrates=" << stat_setrates_
        << " fps_chg=" << stat_fps_chg_
        << " key_kbps=" << stat_key_bytes_ * 8 / 1000.0 / sec
        << " max_frame=" << max_frame_bytes_
        << " max_key=" << max_key_bytes_
        << " enc_avg_us="
        << (stat_frames_ ? stat_encode_us_ / stat_frames_ : 0)
        << " enc_max_us=" << max_encode_us_
        << " target_kbps=" << target_bps_ / 1000
        << " qp_avg="
        << (stat_qp_frames_ ? stat_qp_sum_ / stat_qp_frames_ : -1)
        << " rt_bps=" << last_rt_bps_;
    stat_start_ms_ = now_ms;
    stat_frames_ = 0;
    stat_bytes_ = 0;
    stat_key_frames_ = 0;
    stat_key_bytes_ = 0;
    stat_idr_frames_ = 0;
    stat_vps_ = 0;
    stat_sps_ = 0;
    stat_pps_ = 0;
    stat_setrates_ = 0;
    stat_fps_chg_ = 0;
    max_frame_bytes_ = 0;
    max_key_bytes_ = 0;
    stat_encode_us_ = 0;
    max_encode_us_ = 0;
    stat_qp_sum_ = 0;
    stat_qp_frames_ = 0;
    last_rt_bps_ = -1;
  }

  void LogRcCfg(const char* stage) {
    if (mpi == nullptr || ctx == nullptr) return;
    MppEncCfg cfg = nullptr;
    if (mpp_enc_cfg_init(&cfg) != MPP_OK) return;
    const MPP_RET ret = mpi->control(ctx, MPP_ENC_GET_CFG, cfg);
    RK_S32 mode = -1, target = -1, max = -1, min = -1;
    RK_S32 fps_in = -1, fps_out = -1, qp_init = -1, qp_max = -1;
    RK_S32 qp_min = -1, max_reenc = -1, stats_time = -1;
    RK_S32 gop = -1, const_intra = -1, scene_mode = -1, super_mode = -1;
    RK_S32 max_i_prop = -1, min_i_prop = -1;
    mpp_enc_cfg_get_s32(cfg, "rc:mode", &mode);
    mpp_enc_cfg_get_s32(cfg, "rc:bps_target", &target);
    mpp_enc_cfg_get_s32(cfg, "rc:bps_max", &max);
    mpp_enc_cfg_get_s32(cfg, "rc:bps_min", &min);
    mpp_enc_cfg_get_s32(cfg, "rc:fps_in_num", &fps_in);
    mpp_enc_cfg_get_s32(cfg, "rc:fps_out_num", &fps_out);
    mpp_enc_cfg_get_s32(cfg, "h265:qp_init", &qp_init);
    mpp_enc_cfg_get_s32(cfg, "h265:qp_max", &qp_max);
    mpp_enc_cfg_get_s32(cfg, "h265:qp_min", &qp_min);
    mpp_enc_cfg_get_s32(cfg, "rc:max_reenc_times", &max_reenc);
    mpp_enc_cfg_get_s32(cfg, "rc:stats_time", &stats_time);
    mpp_enc_cfg_get_s32(cfg, "rc:gop", &gop);
    mpp_enc_cfg_get_s32(cfg,
        codec == MppVideoCodec::kH265 ? "h265:const_intra" : "h264:const_intra",
        &const_intra);
    mpp_enc_cfg_get_s32(cfg, "tune:scene_mode", &scene_mode);
    mpp_enc_cfg_get_s32(cfg, "rc:super_mode", &super_mode);
    mpp_enc_cfg_get_s32(cfg, "rc:max_i_prop", &max_i_prop);
    mpp_enc_cfg_get_s32(cfg, "rc:min_i_prop", &min_i_prop);
    mpp_enc_cfg_deinit(cfg);
    RTC_LOG(LS_INFO) << "MppEncoder RC readback " << stage << " ret=" << ret
                     << " codec=" << MppCodecName(codec) << " " << w << "x"
                     << h << " mode=" << mode << " target=" << target
                     << " max=" << max << " min=" << min
                     << " fps_in/out=" << fps_in << "/" << fps_out
                     << " qp_init/max/min=" << qp_init << "/" << qp_max
                     << "/" << qp_min
                     << " gop=" << gop
                     << " const_intra=" << const_intra
                     << " scene_mode=" << scene_mode
                     << " super_mode=" << super_mode
                     << " i_prop=" << min_i_prop << "-" << max_i_prop << " max_reenc=" << max_reenc
                     << " stats_time=" << stats_time;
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
    // 与 helper/DMA 输出的 out_stride 对齐，保证 1080p 等尺寸下
    // MPP import 的 hor_stride 和 buffer 实际 stride 一致。
    hor_stride = ALIGN(w, 32);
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
      // 不要在 Init 时直接用 WebRTC 的 maxBitrate（常见 2M/60fps）。
      // MPP 从高 target 向下切到低 target 时 RC 很容易不收敛：
      // QP 停在 init 值、输出仍是 3–5M，pacer 堆积。
      // 初始化用一个较低基线，后续 SetRates 只做小幅上/下调整。
      int bps = 1000000;
      if (const char* env = std::getenv("WEBRTC_MPP_INIT_BPS")) {
        const int v = std::atoi(env);
        if (v > 0) bps = v;
      } else if (codec_config.maxBitrate > 0) {
        bps = std::min(static_cast<int>(codec_config.maxBitrate) * 1000, bps);
      }
      if (bps <= 0) bps = 300000;
      int init_fps = 30;
      if (const char* env = std::getenv("WEBRTC_MPP_INIT_FPS")) {
        const int v = std::atoi(env);
        if (v > 0) init_fps = v;
      }
      target_bps_ = bps;
      const int rc_mode = MppEnvInt("WEBRTC_MPP_RC_MODE", 0);
      const int min_pct = MppEnvInt("WEBRTC_MPP_RC_MIN_PCT", 50);
      const int max_pct = MppEnvInt("WEBRTC_MPP_RC_MAX_PCT", 120);
      const int max_reenc = MppEnvInt("WEBRTC_MPP_MAX_REENC", 0);
      const int stats_time = MppEnvInt("WEBRTC_MPP_STATS_TIME", 0);
      const int drop_mode = MppEnvInt("WEBRTC_MPP_DROP_MODE", 0);
      const int set_mode = mpp_enc_cfg_set_s32(cfg, "rc:mode", rc_mode);
      const int set_target =
          mpp_enc_cfg_set_s32(cfg, "rc:bps_target", bps);
      const int set_max =
          mpp_enc_cfg_set_s32(cfg, "rc:bps_max", bps * max_pct / 100);
      const int set_min =
          mpp_enc_cfg_set_s32(cfg, "rc:bps_min", bps * min_pct / 100);
      const int set_gop =
          mpp_enc_cfg_set_s32(cfg, "rc:gop", MppEnvInt("WEBRTC_MPP_GOP", 60));
      const int min_i_prop = MppEnvInt("WEBRTC_MPP_MIN_I_PROP", -1);
      if (min_i_prop >= 0) {
        mpp_enc_cfg_set_s32(cfg, "rc:min_i_prop", min_i_prop);
      }
      const int max_i_prop = MppEnvInt("WEBRTC_MPP_MAX_I_PROP", -1);
      if (max_i_prop >= 0) {
        mpp_enc_cfg_set_s32(cfg, "rc:max_i_prop", max_i_prop);
      }
      // 诊断/调参：MPP 可能因场景切换等自行插入 IDR。
      const int scene_mode = MppEnvInt("WEBRTC_MPP_SCENE_MODE", -1);
      if (scene_mode >= 0) {
        const int r = mpp_enc_cfg_set_s32(cfg, "tune:scene_mode", scene_mode);
        RTC_LOG(LS_INFO) << "MppEncoder tune:scene_mode=" << scene_mode
                         << " ret=" << r;
      }
      const int super_mode = MppEnvInt("WEBRTC_MPP_SUPER_MODE", -1);
      if (super_mode >= 0) {
        const int r = mpp_enc_cfg_set_s32(cfg, "rc:super_mode", super_mode);
        RTC_LOG(LS_INFO) << "MppEncoder rc:super_mode=" << super_mode
                         << " ret=" << r;
      }
      const int const_intra = MppEnvInt("WEBRTC_MPP_CONST_INTRA", -1);
      if (const_intra >= 0) {
        const char* ci_key = codec == MppVideoCodec::kH265
                                 ? "h265:const_intra"
                                 : "h264:const_intra";
        const int r = mpp_enc_cfg_set_s32(cfg, ci_key, const_intra);
        RTC_LOG(LS_INFO) << "MppEncoder " << ci_key << "=" << const_intra
                         << " ret=" << r;
      }
      mpp_enc_cfg_set_s32(cfg, "rc:max_reenc_times", max_reenc);
      mpp_enc_cfg_set_s32(cfg, "rc:stats_time", stats_time);
      mpp_enc_cfg_set_u32(cfg, "rc:drop_mode", drop_mode);
      const int fps =
          codec_config.maxFramerate > 0
              ? std::min(static_cast<int>(codec_config.maxFramerate), init_fps)
              : init_fps;
      mpp_enc_cfg_set_s32(cfg, "rc:fps_in_flex", 0);
      mpp_enc_cfg_set_s32(cfg, "rc:fps_in_num", fps);
      mpp_enc_cfg_set_s32(cfg, "rc:fps_in_denom", 1);
      mpp_enc_cfg_set_s32(cfg, "rc:fps_out_num", fps);
      mpp_enc_cfg_set_s32(cfg, "rc:fps_out_denom", 1);
      // 与官方 mpi_rc2_test 对齐：必须给出 QP 范围，否则 MPP 默认画质
      // 过高，rc:bps_target 压不住实际输出。
      int qp_ret_init = MPP_NOK, qp_ret_max = MPP_NOK;
      int qp_ret_min = MPP_NOK, qp_ret_max_i = MPP_NOK;
      int qp_ret_min_i = MPP_NOK;
      if (codec == MppVideoCodec::kH265) {
        qp_ret_init = mpp_enc_cfg_set_s32(cfg, "h265:qp_init", 26);
        qp_ret_max = mpp_enc_cfg_set_s32(cfg, "h265:qp_max", 51);
        qp_ret_min = mpp_enc_cfg_set_s32(cfg, "h265:qp_min", 10);
        qp_ret_max_i = mpp_enc_cfg_set_s32(cfg, "h265:qp_max_i", 46);
        qp_ret_min_i = mpp_enc_cfg_set_s32(cfg, "h265:qp_min_i", 18);
      } else {
        mpp_enc_cfg_set_s32(cfg, "h264:profile", 100);
        mpp_enc_cfg_set_s32(cfg, "h264:level", 40);
        mpp_enc_cfg_set_s32(cfg, "h264:cabac_en", 1);
        mpp_enc_cfg_set_s32(cfg, "h264:cabac_idc", 0);
        mpp_enc_cfg_set_s32(cfg, "h264:trans8x8", 1);
        qp_ret_init = mpp_enc_cfg_set_s32(cfg, "h264:qp_init", 26);
        qp_ret_max = mpp_enc_cfg_set_s32(cfg, "h264:qp_max", 51);
        qp_ret_min = mpp_enc_cfg_set_s32(cfg, "h264:qp_min", 10);
        qp_ret_max_i = mpp_enc_cfg_set_s32(cfg, "h264:qp_max_i", 46);
        qp_ret_min_i = mpp_enc_cfg_set_s32(cfg, "h264:qp_min_i", 18);
      }
      // 与官方 sample 对齐：默认不在码率溢出时丢帧。
      mpp_enc_cfg_set_u32(cfg, "rc:drop_mode", drop_mode);
      mpp_enc_cfg_set_u32(cfg, "rc:drop_thd", 20);
      mpp_enc_cfg_set_u32(cfg, "rc:drop_gap", 1);
      mpp_enc_cfg_set_u32(cfg, "rc:debreath_en", 0);
      mpp_enc_cfg_set_s32(cfg, "codec:type", coding);
      const MPP_RET cfg_ret = mpi->control(ctx, MPP_ENC_SET_CFG, cfg);
      mpp_enc_cfg_deinit(cfg);
      RTC_LOG(LS_INFO) << "MPP ENC_SET_CFG ret=" << cfg_ret
                       << " codec=" << MppCodecName(codec)
                       << " " << w << "x" << h
                       << " set_ret mode/target/max/min/gop="
                       << set_mode << "/" << set_target << "/" << set_max
                       << "/" << set_min << "/" << set_gop
                       << " qp_set_ret init/max/min/max_i/min_i="
                       << qp_ret_init << "/" << qp_ret_max << "/"
                       << qp_ret_min << "/" << qp_ret_max_i << "/"
                       << qp_ret_min_i
                       << " target_bps=" << bps << " fps=" << fps;
      LogRcCfg("init");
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
    const int aligned_y = hor_stride * ver_stride;
    const int uv_h = (h + 1) / 2;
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
      if (!input_logged_) {
        input_logged_ = true;
        RTC_LOG(LS_INFO) << "MppEncoder input NV12 " << w << "x" << h
                         << " fd=" << external_fd
                         << " StrideY=" << nv12_buf->StrideY()
                         << " StrideUV=" << nv12_buf->StrideUV()
                         << " hor=" << hor_stride
                         << " ver=" << ver_stride;
        if (external_fd >= 0 &&
            (nv12_buf->StrideY() != hor_stride ||
             nv12_buf->StrideUV() != hor_stride)) {
          RTC_LOG(LS_WARNING) << "MppEncoder DMA stride mismatch buf="
                              << nv12_buf->StrideY() << "/"
                              << nv12_buf->StrideUV()
                              << " mpp=" << hor_stride;
        }
      }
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
          RTC_LOG(LS_WARNING) << "MppEncoder DMA-BUF import failed, CPU fallback";
          for (int row = 0; row < h; ++row) {
            memcpy(dst + static_cast<size_t>(row) * hor_stride,
                   nv12_buf->DataY() +
                       static_cast<size_t>(row) * nv12_buf->StrideY(),
                   w);
          }
          for (int row = 0; row < uv_h; ++row) {
            memcpy(dst + aligned_y + static_cast<size_t>(row) * hor_stride,
                   nv12_buf->DataUV() +
                       static_cast<size_t>(row) * nv12_buf->StrideUV(),
                   w);
          }
          mpp_frame_set_buffer(frm, frm_buf);
        }
      } else {
        for (int row = 0; row < h; ++row) {
          memcpy(dst + static_cast<size_t>(row) * hor_stride,
                 nv12_buf->DataY() +
                     static_cast<size_t>(row) * nv12_buf->StrideY(),
                 w);
        }
        for (int row = 0; row < uv_h; ++row) {
          memcpy(dst + aligned_y + static_cast<size_t>(row) * hor_stride,
                 nv12_buf->DataUV() +
                     static_cast<size_t>(row) * nv12_buf->StrideUV(),
                 w);
        }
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
    int qp = -1;
    int rt_bps = -1;
    MppMeta pmeta = mpp_packet_get_meta(pkt);
    if (pmeta != nullptr) {
      RK_S32 q = -1;
      RK_S32 b = -1;
      if (mpp_meta_get_s32(pmeta, KEY_ENC_AVERAGE_QP, &q) == MPP_OK) qp = q;
      if (mpp_meta_get_s32(pmeta, KEY_ENC_BPS_RT, &b) == MPP_OK) rt_bps = b;
    }
    const uint8_t* pkt_data = static_cast<const uint8_t*>(data);
    const NalInfo nal = ScanNals(pkt_data, len);
    if (nal.vps) ++stat_vps_;
    if (nal.sps) ++stat_sps_;
    if (nal.pps) ++stat_pps_;
    if (nal.idr) {
      const int64_t nal_now = webrtc::TimeMillis();
      if (nal_now - last_nal_log_ms_ >= 1000) {
        last_nal_log_ms_ = nal_now;
        char hx[3 * 32 + 1] = {};
        const size_t hn = len < 32 ? len : 32;
        for (size_t k = 0; k < hn; ++k) {
          snprintf(hx + k * 3, 4, "%02x ", pkt_data[k]);
        }
        RTC_LOG(LS_INFO) << "MppEncoder idr packet len=" << len
                         << " nal_type=" << nal.irap_type << " head=" << hx;
      }
    }
    ReportEncodeStats(len, is_key, encode_us, qp, rt_bps, nal.idr);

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
  if (MppEnvInt("WEBRTC_MPP_IGNORE_RATES", 0) > 0) return;
  int bps = p.bitrate.get_sum_kbps() * 1000;
  const int fps = static_cast<int>(p.framerate_fps + 0.5);
  // MPP_ENC_SET_CFG 会触发一次 RC 重配置；目标未变化时不要每秒重发，
  // 否则低目标切换后容易出现一帧/一秒的码率突发并推高 pacer。
  if (bps == impl_->last_rc_bps_ && fps == impl_->last_rc_fps_) return;
  const int deadband = MppEnvInt("WEBRTC_MPP_RC_DEADBAND", 0);
  if (deadband > 0 && impl_->last_rc_bps_ > 0 &&
      std::abs(bps - impl_->last_rc_bps_) * 100 <=
          impl_->last_rc_bps_ * deadband) {
    return;
  }
  // 合并高频码率更新：每次 SET_CFG 都可能强制 IDR，限制下发间隔。
  const int min_interval_ms =
      MppEnvInt("WEBRTC_MPP_RATES_MIN_INTERVAL_MS", 0);
  if (min_interval_ms > 0) {
    const int64_t now = webrtc::TimeMillis();
    if (impl_->last_cfg_apply_ms_ > 0 &&
        now - impl_->last_cfg_apply_ms_ < min_interval_ms) {
      return;
    }
    impl_->last_cfg_apply_ms_ = now;
  }
  const int old_bps = impl_->last_rc_bps_;
  const int old_fps = impl_->last_rc_fps_;
  ++impl_->stat_setrates_;
  if (fps != old_fps) ++impl_->stat_fps_chg_;
  impl_->last_rc_bps_ = bps;
  impl_->last_rc_fps_ = fps;
  impl_->target_bps_ = bps;
  MppEncCfg cfg = nullptr;
  mpp_enc_cfg_init(&cfg);
  const int rc_mode = MppEnvInt("WEBRTC_MPP_RC_MODE", 0);
  const int min_pct = MppEnvInt("WEBRTC_MPP_RC_MIN_PCT", 50);
  const int max_pct = MppEnvInt("WEBRTC_MPP_RC_MAX_PCT", 120);
  const int max_reenc = MppEnvInt("WEBRTC_MPP_MAX_REENC", 0);
  const int stats_time = MppEnvInt("WEBRTC_MPP_STATS_TIME", 0);
  const int drop_mode = MppEnvInt("WEBRTC_MPP_DROP_MODE", 0);
  // 默认只更新码率，不带 mode/gop/fps 等键。
  // 板卡这版 MPP 在带这些键的 SET_CFG 上会强制 IDR（实测 idr 与
  // SetRates 1:1），WebRTC 高频下发码率时会造成 IDR 风暴；
  // mode/gop/fps 在 InitEncoder 里配置一次即可。
  const bool bps_only = MppEnvInt("WEBRTC_MPP_RATES_BPS_ONLY", 1) > 0;
  int set_mode = -1;
  int set_gop = -1;
  const int set_target = mpp_enc_cfg_set_s32(cfg, "rc:bps_target", bps);
  const int set_max =
      mpp_enc_cfg_set_s32(cfg, "rc:bps_max", bps * max_pct / 100);
  const int set_min =
      mpp_enc_cfg_set_s32(cfg, "rc:bps_min", bps * min_pct / 100);
  if (!bps_only) {
    set_mode = mpp_enc_cfg_set_s32(cfg, "rc:mode", rc_mode);
    set_gop =
        mpp_enc_cfg_set_s32(cfg, "rc:gop", MppEnvInt("WEBRTC_MPP_GOP", 60));
    const int min_i_prop = MppEnvInt("WEBRTC_MPP_MIN_I_PROP", -1);
    if (min_i_prop >= 0) {
      mpp_enc_cfg_set_s32(cfg, "rc:min_i_prop", min_i_prop);
    }
    const int max_i_prop = MppEnvInt("WEBRTC_MPP_MAX_I_PROP", -1);
    if (max_i_prop >= 0) {
      mpp_enc_cfg_set_s32(cfg, "rc:max_i_prop", max_i_prop);
    }
    mpp_enc_cfg_set_s32(cfg, "rc:max_reenc_times", max_reenc);
    mpp_enc_cfg_set_s32(cfg, "rc:stats_time", stats_time);
    mpp_enc_cfg_set_u32(cfg, "rc:drop_mode", drop_mode);
    const bool fixed_fps = MppEnvInt("WEBRTC_MPP_FIXED_FPS", 0) > 0;
    if (fps > 0 && !fixed_fps) {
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
  }
  const MPP_RET cfg_ret = impl_->mpi->control(impl_->ctx, MPP_ENC_SET_CFG, cfg);
  mpp_enc_cfg_deinit(cfg);
  const int64_t now_ms = webrtc::TimeMillis();
  if (now_ms - impl_->last_rates_ms_ >= 1000) {
    impl_->last_rates_ms_ = now_ms;
    RTC_LOG(LS_INFO) << "MppEncoder SetRates codec="
                     << MppCodecName(impl_->codec) << " "
                     << impl_->w << "x" << impl_->h
                     << " bps " << old_bps << "->" << bps
                     << " fps " << old_fps << "->" << p.framerate_fps
                     << " cfg_ret=" << cfg_ret
                     << " set_ret=" << set_mode << "/" << set_target
                     << "/" << set_max << "/" << set_min << "/" << set_gop;
    impl_->LogRcCfg("setrates");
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
