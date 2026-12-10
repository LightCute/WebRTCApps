#include "engine_controller.h"

#include <functional>
#include <sstream>

#include <json/json.h>

#include "api/data_channel_interface.h"
#include "api/peer_connection_interface.h"
#include "api/units/time_delta.h"
#include "ipc/command_spec.h"
#include "rtc_base/logging.h"
#include "rtc_base/thread.h"
#include "webrtc_engine.h"

EngineController::EngineController(webrtc_engine* engine, UnixSocketServer* server,
                     const std::string& signal_server, int signal_port)
    : engine_(engine),
      server_(server),
      signal_server_(signal_server),
      signal_port_(signal_port) {}

// ===== 启动自动注册 =====

void EngineController::SetAutoRegister(bool enabled, const std::string& name,
                                       int retry_ms) {
  auto_register_enabled_ = enabled;
  auto_register_name_ = name;
  auto_register_retry_ms_ = retry_ms > 0 ? retry_ms : 5000;
}

void EngineController::StartAutoRegister() {
  if (!auto_register_enabled_) return;
  if (auto_register_name_.empty()) {
    RTC_LOG(LS_WARNING)
        << "auto_register: enabled but WEBRTC_REGISTER_NAME is empty, skip";
    return;
  }
  auto_register_running_ = true;
  RTC_LOG(LS_INFO) << "auto_register: start, name=" << auto_register_name_
                   << " retry_ms=" << auto_register_retry_ms_;
  engine_->signaling_thread()->PostTask([this] { AutoRegisterTick(); });
}

void EngineController::StopAutoRegister() { auto_register_running_ = false; }

void EngineController::AutoRegisterTick() {
  if (!auto_register_running_) return;
  webrtc::Thread* st = engine_->signaling_thread();
  if (!st) return;
  if (!engine_->is_signed_in() && !auto_attempt_pending_ &&
      !auto_register_suppressed_) {
    auto_attempt_pending_ = true;
    RTC_LOG(LS_INFO) << "auto_register: connecting " << signal_server_ << ":"
                     << signal_port_ << " name=" << auto_register_name_;
    engine_->ConnectToServer(signal_server_, signal_port_,
                             auto_register_name_);
  }
  st->PostDelayedTask([this] { AutoRegisterTick(); },
                      webrtc::TimeDelta::Millis(auto_register_retry_ms_));
}

namespace {

// 后台进程支持的交互命令（上层连接成功时一次性展示）。
const char* const kCommands[] = {
    "register <name> [ip] [port]", "call <peer_id>",
    "data_channel_msg <text>",     "signal_msg <peer_id> <text>",
    "leave",                       "get_roster",
    "peer_connection_status",      "signal_disconnect",
    "get_stats",                   "quit",
    "set_ice_transports <mode>",   "switch_ice <mode>",
    "reconnect",
    "get_ice_config",
    "video_on",                     "video_off",
    "set_bitrate <kbps>",           "set_framerate <fps>",
    "set_degradation <mode>",       "set_pc_bitrate <min> <start> <max>",
    "set_jitter_min_delay <ms>",    "get_video_status",
    "get_video_devices",            "set_video_device <id>",
    "get_video_device_capabilities <id>",
    "set_video_profile <w> <h> <fps>",
    "set_video_stats <on|off> [interval_ms]", "request_keyframe",
    "get_audio_devices",            "set_audio_device <id>",
    "get_audio_output_devices",     "set_audio_output_device <id|default>",
    "speaker_on",                   "speaker_off",
    "speaker_mute <on|off>",
    "audio_on",                     "audio_off",
    "get_audio_status",             "set_audio_processing <aec|ns|agc> <on|off>",
    "get_audio_config",             "set_audio_config <key> <value>",
    "set_audio_stats <on|off> [interval_ms]",
    "get_video_render [remote|local]",
};

// 单行紧凑 JSON（indentation 置空），保证不破坏 unix socket 的行分帧。
std::string SerializeJson(const Json::Value& v) {
  Json::StreamWriterBuilder b;
  b["indentation"] = "";
  std::unique_ptr<Json::StreamWriter> w(b.newStreamWriter());
  std::ostringstream os;
  w->write(v, &os);
  return os.str();
}

Json::Value Event(const std::string& name) {
  Json::Value v;
  v["event"] = name;
  return v;
}

const char* NsLevelToString(
    webrtc::AudioProcessing::Config::NoiseSuppression::Level level) {
  using Level = webrtc::AudioProcessing::Config::NoiseSuppression::Level;
  switch (level) {
    case Level::kLow: return "low";
    case Level::kModerate: return "moderate";
    case Level::kHigh: return "high";
    case Level::kVeryHigh: return "very_high";
  }
  return "moderate";
}

const char* AgcModeToString(
    webrtc::AudioProcessing::Config::GainController1::Mode mode) {
  using Mode = webrtc::AudioProcessing::Config::GainController1::Mode;
  switch (mode) {
    case Mode::kAdaptiveAnalog: return "adaptive_analog";
    case Mode::kAdaptiveDigital: return "adaptive_digital";
    case Mode::kFixedDigital: return "fixed_digital";
  }
  return "adaptive_analog";
}

const char* ClippingModeToString(
    webrtc::AudioProcessing::Config::GainController1::AnalogGainController::
        ClippingPredictor::Mode mode) {
  using Mode = webrtc::AudioProcessing::Config::GainController1::
      AnalogGainController::ClippingPredictor::Mode;
  switch (mode) {
    case Mode::kClippingEventPrediction: return "clipping_event_prediction";
    case Mode::kAdaptiveStepClippingPeakPrediction:
      return "adaptive_step_clipping_peak_prediction";
    case Mode::kFixedStepClippingPeakPrediction:
      return "fixed_step_clipping_peak_prediction";
  }
  return "clipping_event_prediction";
}

Json::Value ProcessingConfigToJson(
    const webrtc::AudioProcessing::Config& c) {
  Json::Value p;
  Json::Value ec;
  ec["enabled"] = c.echo_canceller.enabled;
  ec["enforce_high_pass_filtering"] =
      c.echo_canceller.enforce_high_pass_filtering;
  ec["export_linear_aec_output"] = c.echo_canceller.export_linear_aec_output;
  p["echo_canceller"] = ec;

  Json::Value ns;
  ns["enabled"] = c.noise_suppression.enabled;
  ns["level"] = NsLevelToString(c.noise_suppression.level);
  ns["analyze_linear_aec_output_when_available"] =
      c.noise_suppression.analyze_linear_aec_output_when_available;
  p["noise_suppression"] = ns;

  Json::Value ts;
  ts["enabled"] = c.transient_suppression.enabled;
  p["transient_suppression"] = ts;

  Json::Value hpf;
  hpf["enabled"] = c.high_pass_filter.enabled;
  hpf["apply_in_full_band"] = c.high_pass_filter.apply_in_full_band;
  p["high_pass_filter"] = hpf;

  const auto& g1 = c.gain_controller1;
  Json::Value agc1;
  agc1["enabled"] = g1.enabled;
  agc1["mode"] = AgcModeToString(g1.mode);
  agc1["target_level_dbfs"] = g1.target_level_dbfs;
  agc1["compression_gain_db"] = g1.compression_gain_db;
  agc1["enable_limiter"] = g1.enable_limiter;
  Json::Value agc;
  agc["enabled"] = g1.analog_gain_controller.enabled;
  agc["startup_min_volume"] = g1.analog_gain_controller.startup_min_volume;
  agc["clipped_level_min"] = g1.analog_gain_controller.clipped_level_min;
  agc["enable_digital_adaptive"] =
      g1.analog_gain_controller.enable_digital_adaptive;
  agc["clipped_level_step"] = g1.analog_gain_controller.clipped_level_step;
  agc["clipped_ratio_threshold"] =
      g1.analog_gain_controller.clipped_ratio_threshold;
  agc["clipped_wait_frames"] = g1.analog_gain_controller.clipped_wait_frames;
  const auto& cp = g1.analog_gain_controller.clipping_predictor;
  Json::Value cpj;
  cpj["enabled"] = cp.enabled;
  cpj["mode"] = ClippingModeToString(cp.mode);
  cpj["window_length"] = cp.window_length;
  cpj["reference_window_length"] = cp.reference_window_length;
  cpj["reference_window_delay"] = cp.reference_window_delay;
  cpj["clipping_threshold"] = cp.clipping_threshold;
  cpj["crest_factor_margin"] = cp.crest_factor_margin;
  cpj["use_predicted_step"] = cp.use_predicted_step;
  agc["clipping_predictor"] = cpj;
  agc1["analog_gain_controller"] = agc;
  p["gain_controller1"] = agc1;

  const auto& g2 = c.gain_controller2;
  Json::Value agc2;
  agc2["enabled"] = g2.enabled;
  Json::Value ivc;
  ivc["enabled"] = g2.input_volume_controller.enabled;
  agc2["input_volume_controller"] = ivc;
  Json::Value ad;
  ad["enabled"] = g2.adaptive_digital.enabled;
  ad["headroom_db"] = g2.adaptive_digital.headroom_db;
  ad["max_gain_db"] = g2.adaptive_digital.max_gain_db;
  ad["initial_gain_db"] = g2.adaptive_digital.initial_gain_db;
  ad["max_gain_change_db_per_second"] =
      g2.adaptive_digital.max_gain_change_db_per_second;
  ad["max_output_noise_level_dbfs"] =
      g2.adaptive_digital.max_output_noise_level_dbfs;
  agc2["adaptive_digital"] = ad;
  Json::Value fd;
  fd["gain_db"] = g2.fixed_digital.gain_db;
  agc2["fixed_digital"] = fd;
  p["gain_controller2"] = agc2;

  Json::Value pre;
  pre["enabled"] = c.pre_amplifier.enabled;
  pre["fixed_gain_factor"] = c.pre_amplifier.fixed_gain_factor;
  p["pre_amplifier"] = pre;

  const auto& cla = c.capture_level_adjustment;
  Json::Value claj;
  claj["enabled"] = cla.enabled;
  claj["pre_gain_factor"] = cla.pre_gain_factor;
  claj["post_gain_factor"] = cla.post_gain_factor;
  Json::Value emu;
  emu["enabled"] = cla.analog_mic_gain_emulation.enabled;
  emu["initial_level"] = cla.analog_mic_gain_emulation.initial_level;
  claj["analog_mic_gain_emulation"] = emu;
  p["capture_level_adjustment"] = claj;
  return p;
}

const char* ModeToString(IceTransportsMode m) {
  switch (m) {
    case IceTransportsMode::kHost: return "host";
    case IceTransportsMode::kSrflx: return "srflx";
    case IceTransportsMode::kRelay: return "relay";
    case IceTransportsMode::kAuto: return "auto";
  }
  return "auto";
}

}  // namespace

// ===== UnixSocketObserver（io 线程，快速返回）=====

void EngineController::OnClientConnected(int client_id) {
  // 握手只发给新连接的客户端；其余事件统一广播（见 Send）。
  Json::Value v = Event("ipc.connected");
  Json::Value cmds(Json::arrayValue);
  for (const char* c : kCommands) {
    cmds.append(c);
  }
  v["commands"] = cmds;
  v["json"] = true;
  v["protocol"] = 2;
  server_->SendToClient(client_id, SerializeJson(v));
}

void EngineController::OnLineReceived(int client_id, const std::string& line) {
  // 任意客户端都可发命令；回复统一广播给所有客户端。
  webrtc::Thread* st = engine_->signaling_thread();
  if (st) {
    // 命令在 io 线程，投递到 signaling 线程执行，避免阻塞 io 线程。
    std::function<void()> fn = [this, line, client_id] {
      HandleLine(line, client_id);
    };
    st->PostTask(std::move(fn));
  }
}

void EngineController::OnClientDisconnected(int client_id) {
  // 无需维护单客户端状态：事件走广播。
}

// ===== EngineObserver（signaling 线程）=====

void EngineController::OnSignalSignedIn(int my_id) {
  auto_attempt_pending_ = false;
  auto_register_suppressed_ = false;
  Json::Value v = Event("signal_client.signed_in");
  v["id"] = my_id;
  Send(SerializeJson(v));
}

void EngineController::OnSignalDisconnected() {
  auto_attempt_pending_ = false;
  Send(SerializeJson(Event("signal_client.disconnected")));
}

void EngineController::OnSignalRoster(const std::vector<PeerInfo>& peers) {
  peers_ = peers;
  Json::Value v = Event("signal_client.roster");
  Json::Value arr(Json::arrayValue);
  for (const auto& p : peers) {
    Json::Value e;
    e["id"] = p.id;
    e["name"] = p.name;
    e["state"] = p.state;  // "idle" | "busy"
    arr.append(e);
  }
  v["peers"] = arr;
  Send(SerializeJson(v));
}

void EngineController::OnSignalCall(int from) {
  Json::Value v = Event("signal_client.incoming_call");
  v["from"] = from;
  Send(SerializeJson(v));
}

void EngineController::OnSignalMessage(int from, const std::string& text) {
  Json::Value v = Event("signal_client.message");
  v["from"] = from;
  v["text"] = text;
  Send(SerializeJson(v));
}

void EngineController::OnCallEnded(int from) {
  Json::Value v = Event("signal_client.call_ended");
  v["from"] = from;
  Send(SerializeJson(v));
}

void EngineController::OnSignalError(const std::string& code,
                                     const std::string& msg) {
  // 连接失败 / 注册被拒：清除进行中标记，下一轮 tick 再试。
  // name_taken 时服务器保持连接，下一轮 ConnectToServer 会先关旧连接。
  auto_attempt_pending_ = false;
  Json::Value v = Event("signal_client.error");
  v["code"] = code;
  v["msg"] = msg;
  Send(SerializeJson(v));
}

void EngineController::OnEngineError(const std::string& code,
                                     const std::string& msg) {
  Json::Value v = Event("engine.error");
  v["code"] = code;
  v["msg"] = msg;
  Send(SerializeJson(v));
}

void EngineController::OnLocalSdp(const std::string& type, const std::string& sdp) {
  Json::Value v = Event("signal_client.local_sdp");
  v["type"] = type;
  v["sdp"] = sdp;  // jsoncpp 自动转义换行，保持单行
  Send(SerializeJson(v));
}

void EngineController::OnRemoteSdp(const std::string& type, const std::string& sdp) {
  Json::Value v = Event("signal_client.remote_sdp");
  v["type"] = type;
  v["sdp"] = sdp;
  Send(SerializeJson(v));
}

void EngineController::OnLocalCandidate(const std::string& candidate,
                                 const std::string& sdp_mid,
                                 int sdp_mline_index) {
  Json::Value v = Event("signal_client.local_candidate");
  v["candidate"] = candidate;
  v["mid"] = sdp_mid;
  v["index"] = sdp_mline_index;
  Send(SerializeJson(v));
}

void EngineController::OnRemoteCandidate(const std::string& candidate,
                                  const std::string& sdp_mid,
                                  int sdp_mline_index) {
  Json::Value v = Event("signal_client.remote_candidate");
  v["candidate"] = candidate;
  v["mid"] = sdp_mid;
  v["index"] = sdp_mline_index;
  Send(SerializeJson(v));
}

void EngineController::OnPeerConnectionStateChange(
    webrtc::PeerConnectionInterface::PeerConnectionState state) {
  Json::Value v = Event("peer_connection.state");
  v["state"] = std::string(webrtc::PeerConnectionInterface::AsString(state));
  Send(SerializeJson(v));
}

void EngineController::OnDataChannelStateChange(
    webrtc::DataChannelInterface::DataState state) {
  Json::Value v = Event("data_channel.state");
  v["state"] =
      std::string(webrtc::DataChannelInterface::DataStateString(state));
  Send(SerializeJson(v));
}

void EngineController::OnDataChannelMessage(const std::string& message) {
  Json::Value v = Event("data_channel_msg");
  v["text"] = message;
  Send(SerializeJson(v));
}

void EngineController::OnStats(const EngineStats& stats) {
  Json::Value v = Event("stats");

  Json::Value dc;
  dc["state"] = stats.data_channel.state;
  dc["label"] = stats.data_channel.label;
  dc["protocol"] = stats.data_channel.protocol;
  dc["reliable"] = stats.data_channel.reliable;
  dc["ordered"] = stats.data_channel.ordered;
  dc["id"] = stats.data_channel.id;
  dc["messages_sent"] = static_cast<Json::UInt>(stats.data_channel.messages_sent);
  dc["bytes_sent"] = static_cast<Json::UInt64>(stats.data_channel.bytes_sent);
  dc["messages_received"] =
      static_cast<Json::UInt>(stats.data_channel.messages_received);
  dc["bytes_received"] =
      static_cast<Json::UInt64>(stats.data_channel.bytes_received);
  dc["buffered_amount"] =
      static_cast<Json::UInt64>(stats.data_channel.buffered_amount);
  v["data_channel"] = dc;

  Json::Value tr;
  tr["bytes_sent"] = static_cast<Json::UInt64>(stats.transport.bytes_sent);
  tr["packets_sent"] = static_cast<Json::UInt64>(stats.transport.packets_sent);
  tr["bytes_received"] =
      static_cast<Json::UInt64>(stats.transport.bytes_received);
  tr["packets_received"] =
      static_cast<Json::UInt64>(stats.transport.packets_received);
  tr["dtls_state"] = stats.transport.dtls_state;
  tr["ice_state"] = stats.transport.ice_state;
  tr["ice_role"] = stats.transport.ice_role;
  tr["selected_candidate_pair_id"] = stats.transport.selected_candidate_pair_id;
  v["transport"] = tr;

  Json::Value cp;
  cp["state"] = stats.candidate_pair.state;
  cp["nominated"] = stats.candidate_pair.nominated;
  cp["writable"] = stats.candidate_pair.writable;
  cp["packets_sent"] =
      static_cast<Json::UInt64>(stats.candidate_pair.packets_sent);
  cp["packets_received"] =
      static_cast<Json::UInt64>(stats.candidate_pair.packets_received);
  cp["bytes_sent"] = static_cast<Json::UInt64>(stats.candidate_pair.bytes_sent);
  cp["bytes_received"] =
      static_cast<Json::UInt64>(stats.candidate_pair.bytes_received);
  cp["current_round_trip_time"] = stats.candidate_pair.current_round_trip_time;
  cp["total_round_trip_time"] = stats.candidate_pair.total_round_trip_time;
  cp["available_outgoing_bitrate"] =
      stats.candidate_pair.available_outgoing_bitrate;
  cp["available_incoming_bitrate"] =
      stats.candidate_pair.available_incoming_bitrate;

  Json::Value lc;
  lc["ip"] = stats.candidate_pair.local_candidate.ip;
  lc["port"] = stats.candidate_pair.local_candidate.port;
  lc["protocol"] = stats.candidate_pair.local_candidate.protocol;
  lc["candidate_type"] = stats.candidate_pair.local_candidate.candidate_type;
  cp["local_candidate"] = lc;

  Json::Value rc;
  rc["ip"] = stats.candidate_pair.remote_candidate.ip;
  rc["port"] = stats.candidate_pair.remote_candidate.port;
  rc["protocol"] = stats.candidate_pair.remote_candidate.protocol;
  rc["candidate_type"] = stats.candidate_pair.remote_candidate.candidate_type;
  cp["remote_candidate"] = rc;

  v["candidate_pair"] = cp;

  Json::Value lcs(Json::arrayValue);
  for (const auto& c : stats.local_candidates) {
    Json::Value e;
    e["ip"] = c.ip;
    e["port"] = c.port;
    e["protocol"] = c.protocol;
    e["candidate_type"] = c.candidate_type;
    e["selected"] = c.selected;
    lcs.append(e);
  }
  v["local_candidates"] = lcs;

  Json::Value rcs(Json::arrayValue);
  for (const auto& c : stats.remote_candidates) {
    Json::Value e;
    e["ip"] = c.ip;
    e["port"] = c.port;
    e["protocol"] = c.protocol;
    e["candidate_type"] = c.candidate_type;
    e["selected"] = c.selected;
    rcs.append(e);
  }
  v["remote_candidates"] = rcs;

  v["data_channels_opened"] = stats.data_channels_opened;
  v["data_channels_closed"] = stats.data_channels_closed;

  Json::Value in(Json::arrayValue);
  for (const auto& s : stats.inbound_rtp) {
    Json::Value e;
    e["kind"] = s.kind;
    e["codec"] = s.codec;
    e["ssrc"] = static_cast<Json::UInt>(s.ssrc);
    e["packets_received"] = static_cast<Json::UInt>(s.packets_received);
    e["bytes_received"] = static_cast<Json::UInt64>(s.bytes_received);
    e["packets_lost"] = static_cast<Json::Int>(s.packets_lost);
    e["jitter"] = s.jitter;
    e["jitter_ms"] = s.jitter * 1000.0;
    e["frames_per_second"] = s.frames_per_second;
    e["frame_width"] = static_cast<Json::UInt>(s.frame_width);
    e["frame_height"] = static_cast<Json::UInt>(s.frame_height);
    e["frames_decoded"] = static_cast<Json::UInt>(s.frames_decoded);
    e["frames_dropped"] = static_cast<Json::UInt>(s.frames_dropped);
    e["audio_level"] = s.audio_level;
    e["frames_received"] = static_cast<Json::UInt>(s.frames_received);
    e["key_frames_decoded"] = static_cast<Json::UInt>(s.key_frames_decoded);
    e["jitter_buffer_delay_ms"] = s.jitter_buffer_delay_ms;
    e["jitter_buffer_emitted_count"] =
        static_cast<Json::UInt64>(s.jitter_buffer_emitted_count);
    e["total_decode_time_ms"] = s.total_decode_time_ms;
    e["total_processing_delay_ms"] = s.total_processing_delay_ms;
    e["freeze_count"] = static_cast<Json::UInt>(s.freeze_count);
    e["total_freezes_duration_ms"] = s.total_freezes_duration_ms;
    e["nack_count"] = static_cast<Json::UInt>(s.nack_count);
    e["pli_count"] = static_cast<Json::UInt>(s.pli_count);
    e["fir_count"] = static_cast<Json::UInt>(s.fir_count);
    e["retransmitted_packets_received"] =
        static_cast<Json::UInt64>(s.retransmitted_packets_received);
    e["jitter_buffer_flushes"] =
        static_cast<Json::UInt64>(s.jitter_buffer_flushes);
    e["packets_discarded"] = static_cast<Json::UInt64>(s.packets_discarded);
    e["decoder_implementation"] = s.decoder_implementation;
    in.append(e);
  }
  v["inbound_rtp"] = in;

  Json::Value out(Json::arrayValue);
  for (const auto& s : stats.outbound_rtp) {
    Json::Value e;
    e["kind"] = s.kind;
    e["codec"] = s.codec;
    e["ssrc"] = static_cast<Json::UInt>(s.ssrc);
    e["packets_sent"] = static_cast<Json::UInt>(s.packets_sent);
    e["bytes_sent"] = static_cast<Json::UInt64>(s.bytes_sent);
    e["target_bitrate"] = s.target_bitrate;
    e["frames_encoded"] = static_cast<Json::UInt>(s.frames_encoded);
    e["frames_per_second"] = s.frames_per_second;
    e["frame_width"] = static_cast<Json::UInt>(s.frame_width);
    e["frame_height"] = static_cast<Json::UInt>(s.frame_height);
    e["quality_limitation_reason"] = s.quality_limitation_reason;
    e["frames_sent"] = static_cast<Json::UInt>(s.frames_sent);
    e["total_encode_time_ms"] = s.total_encode_time_ms;
    e["total_packet_send_delay_ms"] = s.total_packet_send_delay_ms;
    e["retransmitted_packets_sent"] =
        static_cast<Json::UInt64>(s.retransmitted_packets_sent);
    e["fir_count"] = static_cast<Json::UInt>(s.fir_count);
    e["pli_count"] = static_cast<Json::UInt>(s.pli_count);
    out.append(e);
  }
  v["outbound_rtp"] = out;

  Json::Value rin(Json::arrayValue);
  for (const auto& s : stats.remote_inbound_rtp) {
    Json::Value e;
    e["kind"] = s.kind;
    e["ssrc"] = static_cast<Json::UInt>(s.ssrc);
    e["round_trip_time"] = s.round_trip_time;
    e["fraction_lost"] = s.fraction_lost;
    e["jitter"] = s.jitter;
    rin.append(e);
  }
  v["remote_inbound_rtp"] = rin;

  Send(SerializeJson(v));
}

void EngineController::OnSignalSwitchIce(int from) {
  Json::Value v = Event("signal_client.switch_ice");
  v["from"] = from;
  Send(SerializeJson(v));
}

void EngineController::OnSignalReconnect(int from) {
  Json::Value v = Event("signal_client.reconnect");
  v["from"] = from;
  Send(SerializeJson(v));
}

void EngineController::OnIceSwitched(bool success) {
  Json::Value v = Event("ice_switched");
  v["result"] = success ? "success" : "failed";
  Send(SerializeJson(v));
}

void EngineController::OnReconnected(bool success) {
  Json::Value v = Event("reconnected");
  v["result"] = success ? "success" : "failed";
  Send(SerializeJson(v));
}

void EngineController::OnVideoStateChanged(bool enabled) {
  Json::Value v = Event("video.state");
  v["enabled"] = enabled;
  Send(SerializeJson(v));
}

void EngineController::OnVideoSwitched(bool enabled, bool success) {
  Json::Value v = Event("video_switched");
  v["enabled"] = enabled;
  v["result"] = success ? "success" : "failed";
  Send(SerializeJson(v));
}

void EngineController::OnAudioStateChanged(bool enabled) {
  Json::Value v = Event("audio.state");
  v["enabled"] = enabled;
  Send(SerializeJson(v));
}

void EngineController::OnAudioSwitched(bool enabled, bool success) {
  Json::Value v = Event("audio_switched");
  v["enabled"] = enabled;
  v["result"] = success ? "success" : "failed";
  Send(SerializeJson(v));
}

void EngineController::OnAudioStatus(const AudioStateSnapshot& state) {
  Json::Value v = Event("audio_status");
  v["enabled"] = state.enabled;
  v["device_id"] = state.device_id;
  v["device_name"] = state.device_name;
  v["in_call"] = state.in_call;
  v["aec"] = state.aec;
  v["ns"] = state.ns;
  v["agc"] = state.agc;
  v["has_device_module"] = state.has_device_module;
  v["output_device_id"] = state.output_device_id;
  v["output_device_name"] = state.output_device_name;
  v["speaker_enabled"] = state.speaker_enabled;
  v["speaker_muted"] = state.speaker_muted;
  Send(SerializeJson(v));
}

Json::Value AudioDevicesToJson(
    const std::vector<webrtc_media::AudioDeviceInfo>& devices) {
  Json::Value arr(Json::arrayValue);
  for (const auto& d : devices) {
    Json::Value e;
    e["index"] = d.index;
    e["name"] = d.name;
    e["id"] = d.id.empty() ? d.name : d.id;  // 稳定 Pulse source name / "default"
    e["available"] = d.available;
    e["hardware_sample_rate"] = d.hardware_sample_rate;
    e["hardware_channels"] = d.hardware_channels;
    e["is_default"] = d.is_default;
    arr.append(e);
  }
  return arr;
}

void EngineController::OnAudioDevices(
    const std::vector<webrtc_media::AudioDeviceInfo>& devices,
    const std::string& current) {
  Json::Value v = Event("audio_devices");
  v["current"] = current;
  v["devices"] = AudioDevicesToJson(devices);
  Send(SerializeJson(v));
}

void EngineController::OnAudioOutputDevices(
    const std::vector<webrtc_media::AudioDeviceInfo>& devices,
    const std::string& current) {
  Json::Value v = Event("audio_output_devices");
  v["current"] = current;
  v["devices"] = AudioDevicesToJson(devices);
  Send(SerializeJson(v));
}

void EngineController::OnAudioOutputDeviceChanged(const std::string& id,
                                                  const std::string& name,
                                                  bool success) {
  Json::Value v = Event("audio_output_device");
  v["id"] = id;
  v["name"] = name;
  v["result"] = success ? "success" : "failed";
  Send(SerializeJson(v));
}

void EngineController::OnSpeakerState(bool enabled, bool muted, bool success) {
  Json::Value v = Event("speaker_state");
  v["enabled"] = enabled;
  v["muted"] = muted;
  v["result"] = success ? "success" : "failed";
  Send(SerializeJson(v));
}

void EngineController::OnAudioOutputDevicesChanged(
    const std::vector<webrtc_media::AudioDeviceInfo>& devices,
    const std::string& current, const std::string& reason) {
  Json::Value v = Event("audio_output_devices_changed");
  v["current"] = current;
  v["reason"] = reason;
  v["devices"] = AudioDevicesToJson(devices);
  Send(SerializeJson(v));
}

void EngineController::OnAudioOutputDeviceLost(const std::string& id) {
  Json::Value v = Event("audio_output_device_lost");
  v["id"] = id;
  Send(SerializeJson(v));
}

void EngineController::OnAudioDevicesChanged(
    const std::vector<webrtc_media::AudioDeviceInfo>& devices,
    const std::string& current, const std::string& reason) {
  Json::Value v = Event("audio_devices_changed");
  v["current"] = current;
  v["reason"] = reason;
  v["devices"] = AudioDevicesToJson(devices);
  Send(SerializeJson(v));
}

void EngineController::OnAudioDeviceLost(const std::string& id) {
  Json::Value v = Event("audio_device_lost");
  v["id"] = id;
  Send(SerializeJson(v));
}

void EngineController::OnAudioStats(const AudioStats& s) {
  Json::Value v = Event("audio_stats");
  v["enabled"] = s.enabled;
  v["in_call"] = s.in_call;

  Json::Value recv;
  recv["codec"] = s.recv_codec;
  recv["packets_received"] = static_cast<Json::UInt>(s.packets_received);
  recv["bytes_received"] = static_cast<Json::UInt64>(s.bytes_received);
  recv["packets_lost"] = s.packets_lost;
  recv["jitter_ms"] = s.jitter_ms;
  recv["audio_level"] = s.audio_level;
  v["recv"] = recv;

  Json::Value send;
  send["codec"] = s.send_codec;
  send["packets_sent"] = static_cast<Json::UInt>(s.packets_sent);
  send["bytes_sent"] = static_cast<Json::UInt64>(s.bytes_sent);
  send["target_bitrate"] = s.target_bitrate;
  v["send"] = send;

  Json::Value remote;
  remote["rtt_ms"] = s.rtt_ms;
  remote["fraction_lost"] = s.fraction_lost;
  v["remote"] = remote;

  Json::Value apm;
  apm["residual_echo_likelihood"] = s.residual_echo_likelihood;
  apm["echo_return_loss"] = s.echo_return_loss;
  apm["delay_median_ms"] = s.delay_median_ms;
  v["apm"] = apm;

  Json::Value playout;
  playout["underruns"] = s.playout_underruns;
  playout["delay_ms"] = s.playout_delay_ms;
  playout["playing"] = s.playout_playing;
  playout["output_device"] = s.output_device;
  v["playout"] = playout;
  Send(SerializeJson(v));
}

void EngineController::OnRemoteAudioStarted() {
  Send(SerializeJson(Event("remote_audio.started")));
}

void EngineController::OnRemoteAudioStopped() {
  Send(SerializeJson(Event("remote_audio.stopped")));
}

void EngineController::OnVideoRender(const VideoRenderInfo& info) {
  Json::Value v = Event("video_render");
  v["channel"] = info.channel;
  v["name"] = info.name;
  v["format"] = info.format;
  v["width"] = static_cast<Json::UInt>(info.width);
  v["height"] = static_cast<Json::UInt>(info.height);
  v["slot_size"] = static_cast<Json::UInt>(info.slot_size);
  v["slots"] = static_cast<Json::UInt>(info.slots);
  v["ready"] = info.ready;
  v["mode"] = info.mode;
  v["dma_socket"] = info.dma_socket;
  Send(SerializeJson(v));
}

void EngineController::OnVideoRenderStopped(const std::string& channel) {
  Json::Value v = Event("video_render_stopped");
  v["channel"] = channel;
  Send(SerializeJson(v));
}

void EngineController::OnAudioDeviceChanged(const std::string& id,
                                            const std::string& name,
                                            bool success) {
  Json::Value v = Event("audio_device");
  v["id"] = id;
  v["name"] = name;
  v["result"] = success ? "success" : "failed";
  Send(SerializeJson(v));
}

void EngineController::OnAudioProcessingChanged(
    const webrtc_media::AudioProcessingState& state) {
  Json::Value v = Event("audio_processing");
  v["aec"] = state.aec;
  v["ns"] = state.ns;
  v["agc"] = state.agc;
  Send(SerializeJson(v));
}

void EngineController::OnAudioConfig(const AudioConfigSnapshot& config) {
  Json::Value v = Event("audio_config");
  v["processing"] = ProcessingConfigToJson(config.processing);

  Json::Value src;
  src["stereo_swapping"] = config.source.stereo_swapping;
  src["jitter_max_packets"] = config.source.jitter_max_packets;
  src["jitter_fast_accelerate"] = config.source.jitter_fast_accelerate;
  src["jitter_min_delay_ms"] = config.source.jitter_min_delay_ms;
  src["init_recording_on_send"] = config.source.init_recording_on_send;
  v["source"] = src;

  Json::Value pending(Json::arrayValue);
  for (const auto& key : config.pending_source) {
    pending.append(key);
  }
  v["pending_source"] = pending;

  Json::Value dev;
  dev["device_id"] = config.device_id;
  dev["device_name"] = config.device_name;
  dev["in_call"] = config.in_call;
  dev["has_device_module"] = config.has_device_module;
  dev["mic_muted"] = config.mic_muted;
  dev["speaker_volume_available"] = config.speaker_volume_available;
  dev["speaker_volume"] = config.speaker_volume;
  dev["speaker_mute_available"] = config.speaker_mute_available;
  dev["speaker_muted"] = config.speaker_muted;
  dev["speaker_enabled"] = config.speaker_enabled;
  dev["recording_sample_rate"] = config.recording_sample_rate;
  dev["playout_sample_rate"] = config.playout_sample_rate;
  dev["stereo_recording"] = config.stereo_recording;
  dev["stereo_playout"] = config.stereo_playout;
  v["device"] = dev;
  Send(SerializeJson(v));
}

void EngineController::OnVideoState(const VideoState& state) {
  Json::Value v = Event("video_params");
  // 开关 / 通话状态
  v["enabled"] = state.enabled;
  v["in_call"] = state.in_call;
  // 当前设备
  v["device_id"] = state.device_id;
  v["device_name"] = state.device_name;
  v["device_synthetic"] = state.device_synthetic;
  // 采集档位 + 实际生效格式
  v["capture_width"] = state.capture_width;
  v["capture_height"] = state.capture_height;
  v["capture_fps"] = state.capture_fps;
  v["capture_format"] = state.capture_format;
  // 编码参数
  v["width"] = state.encode_width;
  v["height"] = state.encode_height;
  v["fps"] = state.encode_fps;
  v["bitrate_kbps"] = state.encode_bitrate_kbps;
  v["degradation"] = state.encode_degradation;
  // 传输层实验参数（-1 = 默认/未设置）。
  v["pc_bitrate_min_kbps"] = state.pc_bitrate_min_kbps;
  v["pc_bitrate_start_kbps"] = state.pc_bitrate_start_kbps;
  v["pc_bitrate_max_kbps"] = state.pc_bitrate_max_kbps;
  v["jitter_min_delay_ms"] = state.jitter_min_delay_ms;
  Send(SerializeJson(v));
}

void EngineController::OnVideoStats(const VideoStats& stats) {
  Json::Value v = Event("video_stats");
  v["width"] = stats.width;
  v["height"] = stats.height;
  v["fps"] = stats.fps;
  v["target_bitrate"] = stats.target_bitrate;
  v["bytes_sent"] = static_cast<Json::UInt64>(stats.bytes_sent);
  v["packets_sent"] = static_cast<Json::UInt>(stats.packets_sent);
  v["packets_lost"] = stats.packets_lost;
  v["jitter_ms"] = stats.jitter_ms;
  v["rtt_ms"] = stats.rtt_ms;
  v["available_outgoing_bitrate"] = stats.available_outgoing_bitrate;
  v["quality_limitation"] = stats.quality_limitation;
  v["frames_encoded"] = static_cast<Json::UInt>(stats.frames_encoded);
  v["key_frames_encoded"] = static_cast<Json::UInt>(stats.key_frames_encoded);
  v["pli_count"] = static_cast<Json::UInt>(stats.pli_count);
  v["nack_count"] = static_cast<Json::UInt>(stats.nack_count);
  // 接收侧（远端视频）诊断；累计值，测试侧做差分。
  v["recv_width"] = stats.recv_width;
  v["recv_height"] = stats.recv_height;
  v["recv_fps"] = stats.recv_fps;
  v["recv_jitter_ms"] = stats.recv_jitter_ms;
  v["recv_jitter_buffer_delay_ms"] = stats.recv_jitter_buffer_delay_ms;
  v["recv_jitter_buffer_emitted_count"] =
      static_cast<Json::UInt64>(stats.recv_jitter_buffer_emitted_count);
  v["recv_total_decode_time_ms"] = stats.recv_total_decode_time_ms;
  v["recv_total_processing_delay_ms"] = stats.recv_total_processing_delay_ms;
  v["recv_frames_decoded"] =
      static_cast<Json::UInt>(stats.recv_frames_decoded);
  v["recv_frames_dropped"] =
      static_cast<Json::UInt>(stats.recv_frames_dropped);
  v["recv_freeze_count"] =
      static_cast<Json::UInt>(stats.recv_freeze_count);
  v["recv_nack_count"] = static_cast<Json::UInt>(stats.recv_nack_count);
  v["recv_pli_count"] = static_cast<Json::UInt>(stats.recv_pli_count);
  v["recv_retransmitted_packets"] =
      static_cast<Json::UInt64>(stats.recv_retransmitted_packets);
  Send(SerializeJson(v));
}

void EngineController::OnKeyFrameRequested(bool success) {
  Json::Value v = Event("keyframe_requested");
  v["result"] = success ? "success" : "failed";
  Send(SerializeJson(v));
}

void EngineController::OnVideoDevices(
    const std::vector<webrtc_media::VideoDeviceInfo>& devices,
    const std::string& current_id) {
  Json::Value v = Event("video_devices");
  v["current"] = current_id;
  Json::Value arr(Json::arrayValue);
  for (const auto& d : devices) {
    Json::Value e;
    e["id"] = d.id;
    e["name"] = d.name;
    e["synthetic"] = d.is_synthetic;
    e["width"] = d.width;
    e["height"] = d.height;
    e["fps"] = d.fps;
    arr.append(e);
  }
  v["devices"] = arr;
  Send(SerializeJson(v));
}

void EngineController::OnVideoDeviceChanged(const std::string& id,
                                            const std::string& name,
                                            bool success) {
  Json::Value v = Event("video_device");
  v["id"] = id;
  v["name"] = name;
  v["result"] = success ? "success" : "failed";
  Send(SerializeJson(v));
}

void EngineController::OnVideoDeviceCapabilities(
    const std::string& id,
    const std::vector<webrtc_media::VideoFormatCapability>& formats) {
  Json::Value v = Event("video_device_capabilities");
  v["id"] = id;
  Json::Value arr(Json::arrayValue);
  for (const auto& fmt : formats) {
    Json::Value f;
    f["pixel_format"] = fmt.pixel_format;
    Json::Value sizes(Json::arrayValue);
    for (const auto& size : fmt.sizes) {
      Json::Value s;
      s["width"] = size.width;
      s["height"] = size.height;
      Json::Value fps(Json::arrayValue);
      for (int f2 : size.fps) {
        fps.append(f2);
      }
      s["fps"] = fps;
      // 只有「该尺寸实际会用的格式」才可选（与 set_video_profile 的校验一致）。
      s["selectable"] =
          (fmt.pixel_format == webrtc_media::EffectivePixelFormat(
                                    formats, size.width, size.height));
      sizes.append(s);
    }
    f["sizes"] = sizes;
    arr.append(f);
  }
  v["formats"] = arr;
  Send(SerializeJson(v));
}

void EngineController::OnVideoProfile(int width, int height, int fps,
                                      bool success) {
  Json::Value v = Event("video_profile");
  v["width"] = width;
  v["height"] = height;
  v["fps"] = fps;
  v["result"] = success ? "success" : "failed";
  Send(SerializeJson(v));
}

void EngineController::OnVideoDevicesChanged(
    const std::vector<webrtc_media::VideoDeviceInfo>& devices,
    const std::string& current_id, const std::string& reason) {
  Json::Value v = Event("video_devices_changed");
  v["current"] = current_id;
  v["reason"] = reason;
  Json::Value arr(Json::arrayValue);
  for (const auto& d : devices) {
    Json::Value e;
    e["id"] = d.id;
    e["name"] = d.name;
    e["synthetic"] = d.is_synthetic;
    e["width"] = d.width;
    e["height"] = d.height;
    e["fps"] = d.fps;
    arr.append(e);
  }
  v["devices"] = arr;
  Send(SerializeJson(v));
}

void EngineController::OnVideoDeviceLost(const std::string& id) {
  Json::Value v = Event("video_device_lost");
  v["id"] = id;
  Send(SerializeJson(v));
}

void EngineController::OnRemoteVideoStarted() {
  Send(SerializeJson(Event("remote_video.started")));
}

void EngineController::OnRemoteVideoStopped() {
  Send(SerializeJson(Event("remote_video.stopped")));
}

// ===== 行解析与命令分发（signaling 线程）=====

void EngineController::HandleLine(const std::string& line, int client_id) {
  RequestContext ctx;
  ctx.client_id = client_id;
  std::vector<std::string> args;
  const size_t first = line.find_first_not_of(" \t\r\n");
  const bool is_json = (first != std::string::npos && line[first] == '{');
  if (is_json) {
    ctx.json = true;
    if (!ParseJsonRequest(line, &ctx, &args)) {
      Reply(ctx);
      return;
    }
    ctx.cmd = args.empty() ? std::string() : args[0];
  } else {
    ParseTextArgs(line, &args);
    if (!args.empty()) ctx.cmd = args[0];
  }
  Dispatch(args, ctx);
  Reply(ctx);
  if (ctx.quit) {
    // 回执先发，再让 main 停引擎（当前在 signaling 线程，不能直接 Stop）。
    server_->RequestShutdown();
  }
}

bool EngineController::ParseJsonRequest(const std::string& line,
                                        RequestContext* ctx,
                                        std::vector<std::string>* args) {
  Json::CharReaderBuilder builder;
  std::unique_ptr<Json::CharReader> reader(builder.newCharReader());
  Json::Value root;
  std::string errors;
  if (!reader->parse(line.data(), line.data() + line.size(), &root, &errors)) {
    ctx->Reject("bad_json", "invalid json");
    return false;
  }
  if (!root.isObject()) {
    ctx->Reject("bad_request", "request must be a JSON object");
    return false;
  }
  if (root.isMember("id")) ctx->id = root["id"];
  if (!root["cmd"].isString() || root["cmd"].asString().empty()) {
    ctx->Reject("bad_request", "cmd must be a non-empty string");
    return false;
  }
  ctx->cmd = root["cmd"].asString();

  const CommandSpec* spec = nullptr;
  for (const auto& s : CommandTable()) {
    if (ctx->cmd == s.name) {
      spec = &s;
      break;
    }
  }
  if (spec == nullptr) {
    ctx->Reject("unknown_command", "unknown command: " + ctx->cmd);
    return false;
  }

  Json::Value params = root["params"];
  if (!params.isNull() && !params.isObject()) {
    ctx->Reject("bad_request", "params must be an object");
    return false;
  }
  if (params.isNull()) params = Json::Value(Json::objectValue);

  args->clear();
  args->push_back(ctx->cmd);
  std::string error;
  if (!BuildArgs(*spec, params, args, &error)) {
    ctx->Reject("bad_request", error);
    return false;
  }
  return true;
}

bool EngineController::BuildArgs(const CommandSpec& spec,
                                 const Json::Value& params,
                                 std::vector<std::string>* args,
                                 std::string* error) {
  for (const auto& p : spec.params) {
    const std::string key = p.key;
    if (!params.isMember(key)) {
      if (p.required) {
        *error = "missing param: " + key;
        return false;
      }
      continue;
    }
    const Json::Value& v = params[key];
    switch (p.type) {
      case ParamType::kString:
        if (!v.isString()) {
          *error = "param '" + key + "' must be a string";
          return false;
        }
        args->push_back(v.asString());
        break;
      case ParamType::kInt:
        if (!v.isInt()) {
          *error = "param '" + key + "' must be an integer";
          return false;
        }
        args->push_back(std::to_string(v.asInt()));
        break;
      case ParamType::kOnOff:
        if (v.isBool()) {
          args->push_back(v.asBool() ? "on" : "off");
        } else if (v.isString() &&
                   (v.asString() == "on" || v.asString() == "off")) {
          args->push_back(v.asString());
        } else {
          *error = "param '" + key + "' must be bool or \"on\"/\"off\"";
          return false;
        }
        break;
      case ParamType::kEnum: {
        if (!v.isString()) {
          *error = "param '" + key + "' must be a string";
          return false;
        }
        bool matched = false;
        for (const char* const* e = p.enum_values; e != nullptr && *e != nullptr;
             ++e) {
          if (v.asString() == *e) {
            matched = true;
            break;
          }
        }
        if (!matched) {
          *error = "param '" + key + "' has invalid value";
          return false;
        }
        args->push_back(v.asString());
        break;
      }
    }
  }

  for (const auto& key : params.getMemberNames()) {
    bool known = false;
    for (const auto& p : spec.params) {
      if (key == p.key) {
        known = true;
        break;
      }
    }
    if (!known) {
      *error = "unknown param: " + key;
      return false;
    }
  }

  // register.port 依赖 register.server，避免可选参数错位。
  if (std::string(spec.name) == "register" && params.isMember("port") &&
      !params.isMember("server")) {
    *error = "param 'port' requires 'server'";
    return false;
  }
  return true;
}

void EngineController::ParseTextArgs(const std::string& line,
                                     std::vector<std::string>* args) {
  args->clear();
  std::istringstream ss(line);
  std::string cmd;
  if (!(ss >> cmd)) return;
  args->push_back(cmd);

  if (cmd == "data_channel_msg") {
    std::string text;
    std::getline(ss, text);
    if (!text.empty() && text[0] == ' ') text = text.substr(1);
    args->push_back(text);
  } else if (cmd == "signal_msg") {
    std::string peer;
    ss >> peer;
    args->push_back(peer);
    std::string text;
    std::getline(ss, text);
    if (!text.empty() && text[0] == ' ') text = text.substr(1);
    args->push_back(text);
  } else if (cmd == "set_audio_device" || cmd == "set_audio_output_device") {
    // PulseAudio 设备名含空格（如 "USB MIC Mono"），取整行并 trim 首尾。
    std::string id;
    std::getline(ss, id);
    const size_t first = id.find_first_not_of(' ');
    if (first == std::string::npos) {
      args->push_back("");
    } else {
      const size_t last = id.find_last_not_of(' ');
      args->push_back(id.substr(first, last - first + 1));
    }
  } else {
    std::string token;
    while (ss >> token) args->push_back(token);
  }
}

void EngineController::Dispatch(const std::vector<std::string>& args,
                                RequestContext& ctx) {
  const std::string cmd = args.empty() ? std::string() : args[0];
  auto arg = [&args](size_t i) -> std::string {
    return i < args.size() ? args[i] : std::string();
  };
  auto arg_int = [&arg](size_t i) -> int {
    int v = 0;
    std::istringstream(arg(i)) >> v;
    return v;
  };

  // 测试专用隐藏命令：注入失败事件（不在 command_spec / 不对外广播）。
  if (cmd == "__test_fault") {
    engine_->InjectTestFault(arg(1));
    return;
  }

  if (cmd == "register") {
    const std::string name = arg(1);
    if (name.empty()) {
      ctx.Reject("usage", "usage: register <name> [ip] [port]");
      return;
    }
    std::string server = signal_server_;
    int port = signal_port_;
    if (!arg(2).empty()) {
      server = arg(2);
      int p = 0;
      if (std::istringstream(arg(3)) >> p) port = p;
    }
    auto_register_suppressed_ = false;  // 手动注册恢复自动重连
    engine_->ConnectToServer(server, port, name);
  } else if (cmd == "signal_disconnect") {
    if (!engine_->is_signed_in()) {
      ctx.Reject("not_signed_in", "not signed in");
      return;
    }
    // 用户主动断开：暂停自动重连，直到手动 register 或重启 daemon。
    auto_register_suppressed_ = true;
    engine_->DisconnectSignal();
  } else if (cmd == "call") {
    const int peer = arg_int(1);
    if (peer <= 0) {
      ctx.Reject("usage", "usage: call <peer_id>");
      return;
    }
    if (!engine_->is_signed_in()) {
      ctx.Reject("not_signed_in", "not signed in");
      return;
    }
    if (engine_->is_connected() || engine_->peer_id() > 0) {
      ctx.Reject("already_in_call", "already in a call");
      return;
    }
    // Layer 1：自呼校验（呼叫自己的 id，不建 PC/SDP）。
    if (peer == engine_->my_id()) {
      ctx.Reject("self_call", "cannot call yourself");
      return;
    }
    // Layer 1：roster 预校验（peers_ 由服务器每次广播刷新），离线和忙线分开。
    bool found = false;
    bool idle = false;
    for (const auto& p : peers_) {
      if (p.id == peer) {
        found = true;
        idle = (p.state == "idle");
        break;
      }
    }
    if (!found) {
      ctx.Reject("peer_offline", "peer is offline");
      return;
    }
    if (!idle) {
      ctx.Reject("peer_busy", "peer is busy");
      return;
    }
    engine_->StartCall(peer);
  } else if (cmd == "data_channel_msg") {
    // 事件 data_channel_msg（带 text）是对端消息上报，与命令方向相反。
    if (!engine_->SendDataChannelMessage(arg(1))) {
      ctx.Reject("data_channel_not_open", "data channel not open");
    }
  } else if (cmd == "signal_msg") {
    const int peer = arg_int(1);
    const std::string text = arg(2);
    if (peer <= 0) {
      ctx.Reject("usage", "usage: signal_msg <peer_id> <text>");
      return;
    }
    if (!engine_->SendSignalMessage(peer, text)) {
      ctx.Reject("signal_send_failed", "failed to send signal message");
    }
  } else if (cmd == "leave") {
    if (!engine_->is_signed_in()) {
      ctx.Reject("not_signed_in", "not signed in");
      return;
    }
    if (engine_->peer_id() <= 0 && !engine_->is_connected()) {
      ctx.Reject("not_in_call", "not in a call");
      return;
    }
    engine_->Leave();
  } else if (cmd == "get_roster") {
    if (!engine_->is_signed_in()) {
      ctx.Reject("not_signed_in", "not signed in");
      return;
    }
    engine_->GetRoster();
  } else if (cmd == "get_stats") {
    engine_->RequestStats();
  } else if (cmd == "peer_connection_status") {
    Json::Value v = Event("peer_connection_status");
    v["signed_in"] = engine_->is_signed_in();
    v["my_id"] = engine_->my_id();
    v["name"] = engine_->client_name();
    v["connected"] = engine_->is_connected();
    v["data_channel_open"] = engine_->is_data_channel_open();
    v["peer_id"] = engine_->peer_id();
    Send(SerializeJson(v));
  } else if (cmd == "set_ice_transports") {
    const std::string mode = arg(1);
    if (mode.empty()) {
      ctx.Reject("usage", "usage: set_ice_transports <mode>");
      return;
    }
    if (engine_->is_connected() || engine_->peer_id() > 0) {
      ctx.Reject("already_in_call", "already in a call");
      return;
    }
    engine_->SetIceTransports(mode);
    SendIceConfig();
  } else if (cmd == "switch_ice") {
    const std::string mode = arg(1);
    if (mode.empty()) {
      ctx.Reject("usage", "usage: switch_ice <mode>");
      return;
    }
    if (!engine_->is_connected() && engine_->peer_id() <= 0) {
      ctx.Reject("not_in_call", "not in a call");
      return;
    }
    engine_->SwitchIce(mode);
    SendIceConfig();
  } else if (cmd == "reconnect") {
    if (!engine_->is_connected() && engine_->peer_id() <= 0) {
      ctx.Reject("not_in_call", "not in a call");
      return;
    }
    engine_->Reconnect();
  } else if (cmd == "video_on") {
    // 空闲：开采集 + local 预览并设定下次 call 带视频；
    // 通话中：开采集/预览 + AddTrack + 重协商。
    engine_->VideoOn();
  } else if (cmd == "video_off") {
    // 空闲：关采集/预览；通话中：RemoveTrack + 关采集/预览 + 重协商。
    engine_->VideoOff();
  } else if (cmd == "set_bitrate") {
    const int kbps = arg_int(1);
    if (kbps <= 0) {
      ctx.Reject("usage", "usage: set_bitrate <kbps>");
      return;
    }
    if (!engine_->is_connected() && engine_->peer_id() <= 0) {
      ctx.Reject("not_in_call", "not in a call");
      return;
    }
    engine_->SetBitrate(kbps);
  } else if (cmd == "set_framerate") {
    const int fps = arg_int(1);
    if (fps <= 0) {
      ctx.Reject("usage", "usage: set_framerate <fps>");
      return;
    }
    if (!engine_->is_connected() && engine_->peer_id() <= 0) {
      ctx.Reject("not_in_call", "not in a call");
      return;
    }
    engine_->SetFramerate(fps);
  } else if (cmd == "set_degradation") {
    const std::string mode = arg(1);
    if (mode.empty()) {
      ctx.Reject("usage", "usage: set_degradation <mode>");
      return;
    }
    if (!engine_->is_connected() && engine_->peer_id() <= 0) {
      ctx.Reject("not_in_call", "not in a call");
      return;
    }
    engine_->SetDegradation(mode);
  } else if (cmd == "set_pc_bitrate") {
    const int min_kbps = arg_int(1);
    const int start_kbps = arg_int(2);
    const int max_kbps = arg_int(3);
    if (min_kbps < -1 || start_kbps < -1 || max_kbps < -1 ||
        (min_kbps == 0 && start_kbps == 0 && max_kbps == 0)) {
      ctx.Reject("usage",
                 "usage: set_pc_bitrate <min_kbps> <start_kbps> <max_kbps>"
                 " (-1 = unset)");
      return;
    }
    if (min_kbps > 0 && start_kbps > 0 && min_kbps > start_kbps) {
      ctx.Reject("usage", "min_kbps must be <= start_kbps");
      return;
    }
    if (start_kbps > 0 && max_kbps > 0 && start_kbps > max_kbps) {
      ctx.Reject("usage", "start_kbps must be <= max_kbps");
      return;
    }
    if (min_kbps > 0 && max_kbps > 0 && min_kbps > max_kbps) {
      ctx.Reject("usage", "min_kbps must be <= max_kbps");
      return;
    }
    if (!engine_->is_connected() && engine_->peer_id() <= 0) {
      ctx.Reject("not_in_call", "not in a call");
      return;
    }
    if (!engine_->SetPcBitrate(min_kbps, start_kbps, max_kbps)) {
      ctx.Reject("invalid_state", "SetBitrate failed");
    }
  } else if (cmd == "set_jitter_min_delay") {
    const int delay_ms = arg_int(1);
    if (delay_ms < -1 || delay_ms > 5000) {
      ctx.Reject("usage",
                 "usage: set_jitter_min_delay <ms> (-1 = default, 0..5000)");
      return;
    }
    if (!engine_->is_connected() && engine_->peer_id() <= 0) {
      ctx.Reject("not_in_call", "not in a call");
      return;
    }
    if (!engine_->SetJitterBufferMinimumDelay(delay_ms)) {
      ctx.Reject("no_remote_video", "no remote video receiver");
    }
  } else if (cmd == "get_video_status") {
    engine_->GetVideoStatus();
  } else if (cmd == "get_video_devices") {
    engine_->GetVideoDevices();
  } else if (cmd == "set_video_device") {
    const std::string id = arg(1);
    if (id.empty()) {
      ctx.Reject("usage", "usage: set_video_device <id>");
      return;
    }
    if (!engine_->SetVideoDevice(id)) {
      ctx.Reject("device_not_found", "video device not found: " + id);
    }
  } else if (cmd == "get_video_device_capabilities") {
    const std::string id = arg(1);
    if (id.empty()) {
      ctx.Reject("usage", "usage: get_video_device_capabilities <id>");
      return;
    }
    if (!engine_->GetVideoDeviceCapabilities(id)) {
      ctx.Reject("device_not_found", "video device not found: " + id);
    }
  } else if (cmd == "set_video_profile") {
    const int w = arg_int(1);
    const int h = arg_int(2);
    const int fps = arg_int(3);
    if (w <= 0 || h <= 0 || fps <= 0) {
      ctx.Reject("usage", "usage: set_video_profile <w> <h> <fps>");
      return;
    }
    if (!engine_->SetVideoProfile(w, h, fps)) {
      ctx.Reject("unsupported_profile",
                 "video device does not support " + std::to_string(w) + "x" +
                     std::to_string(h) + "@" + std::to_string(fps));
    }
  } else if (cmd == "set_video_stats") {
    const std::string mode = arg(1);
    if (mode != "on" && mode != "off") {
      ctx.Reject("usage", "usage: set_video_stats <on|off> [interval_ms]");
      return;
    }
    engine_->SetVideoStats(mode == "on", arg_int(2));
  } else if (cmd == "request_keyframe") {
    if (!engine_->is_connected() && engine_->peer_id() <= 0) {
      ctx.Reject("not_in_call", "not in a call");
      return;
    }
    engine_->RequestKeyFrame();
  } else if (cmd == "get_audio_devices") {
    engine_->GetAudioDevices();
  } else if (cmd == "set_audio_device") {
    const std::string id = arg(1);
    if (id.empty()) {
      ctx.Reject("usage", "usage: set_audio_device <id>");
      return;
    }
    if (!engine_->SetAudioDevice(id)) {
      ctx.Reject("device_not_found", "audio device not found: " + id);
    }
  } else if (cmd == "get_audio_output_devices") {
    engine_->GetAudioOutputDevices();
  } else if (cmd == "set_audio_output_device") {
    const std::string id = arg(1);
    if (id.empty()) {
      ctx.Reject("usage", "usage: set_audio_output_device <id|default>");
      return;
    }
    if (!engine_->SetAudioOutputDevice(id)) {
      ctx.Reject("device_not_found", "audio output device not found: " + id);
    }
  } else if (cmd == "speaker_on") {
    engine_->SetSpeakerEnabled(true);
  } else if (cmd == "speaker_off") {
    engine_->SetSpeakerEnabled(false);
  } else if (cmd == "speaker_mute") {
    const std::string mode = arg(1);
    if (mode != "on" && mode != "off") {
      ctx.Reject("usage", "usage: speaker_mute <on|off>");
      return;
    }
    engine_->SetSpeakerMute(mode == "on");
  } else if (cmd == "audio_on") {
    engine_->AudioOn();
  } else if (cmd == "audio_off") {
    engine_->AudioOff();
  } else if (cmd == "get_audio_status") {
    engine_->GetAudioStatus();
  } else if (cmd == "set_audio_processing") {
    const std::string flag = arg(1);
    const std::string value = arg(2);
    if ((flag != "aec" && flag != "ns" && flag != "agc") ||
        (value != "on" && value != "off")) {
      ctx.Reject("usage",
                 "usage: set_audio_processing <aec|ns|agc> <on|off>");
      return;
    }
    engine_->SetAudioProcessing(flag, value == "on");
  } else if (cmd == "set_audio_stats") {
    const std::string mode = arg(1);
    if (mode != "on" && mode != "off") {
      ctx.Reject("usage", "usage: set_audio_stats <on|off> [interval_ms]");
      return;
    }
    engine_->SetAudioStats(mode == "on", arg_int(2));
  } else if (cmd == "get_video_render") {
    const std::string channel = arg(1).empty() ? "remote" : arg(1);
    if (channel != "remote" && channel != "local") {
      ctx.Reject("usage", "usage: get_video_render [remote|local]");
      return;
    }
    if (!engine_->GetVideoRender(channel)) {
      ctx.Reject("not_in_call", "no " + channel + " video render");
    }
  } else if (cmd == "get_audio_config") {
    engine_->GetAudioConfig();
  } else if (cmd == "set_audio_config") {
    const std::string key = arg(1);
    const std::string value = arg(2);
    if (key.empty() || value.empty()) {
      ctx.Reject("usage", "usage: set_audio_config <key> <value>");
      return;
    }
    std::string error;
    if (!engine_->SetAudioConfig(key, value, &error)) {
      ctx.Reject("usage", error);
    }
  } else if (cmd == "get_ice_config") {
    SendIceConfig();
  } else if (cmd == "quit") {
    // 回执由 HandleLine 先发出，再 RequestShutdown；不能在此停引擎。
    ctx.quit = true;
  } else {
    ctx.Reject("usage", "unknown command: " + cmd);
  }
}

void EngineController::Reply(const RequestContext& ctx) {
  if (ctx.json) {
    // JSON 通道：每条命令恰好一条回执，只发给请求方。
    Json::Value v = Event("command.result");
    if (!ctx.id.isNull()) v["id"] = ctx.id;
    if (!ctx.cmd.empty()) v["cmd"] = ctx.cmd;
    v["ok"] = !ctx.rejected;
    if (ctx.rejected) {
      v["code"] = ctx.code;
      v["msg"] = ctx.msg;
    }
    server_->SendToClient(ctx.client_id, SerializeJson(v));
    return;
  }
  // 文本通道：仅在拒绝时回 ipc.error（广播），成功保持静默。
  if (ctx.rejected) {
    SendError(ctx.code, ctx.msg);
  }
}

void EngineController::SendError(const std::string& code, const std::string& msg) {
  Json::Value v = Event("ipc.error");
  v["code"] = code;
  v["msg"] = msg;
  Send(SerializeJson(v));
}

void EngineController::SendIceConfig() {
  const IceConfig& cfg = engine_->ice_config();
  Json::Value v = Event("ice_config");
  v["mode"] = ModeToString(cfg.mode);
  v["stun"] = cfg.stun_uri;
  v["turn"] = cfg.turn_uri;
  v["turn_user"] = cfg.turn_user;
  v["turn_pass"] = cfg.turn_pass;
  Send(SerializeJson(v));
}

void EngineController::Send(const std::string& msg) {
  // 多客户端：所有事件广播给全部已连接客户端。
  server_->Broadcast(msg);
}
