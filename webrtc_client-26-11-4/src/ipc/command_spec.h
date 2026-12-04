// command_spec.h
// 命令参数表的唯一来源：后端（JSON 入口）与 UI（命令注册表/编码器）共同 include。
// header-only，避免 UI 链接后端目标文件。
#ifndef APPS_PEERCONNECTION_WEBRTC_CLIENT_COMMAND_SPEC_H_
#define APPS_PEERCONNECTION_WEBRTC_CLIENT_COMMAND_SPEC_H_

#include <string>
#include <vector>

enum class ParamType { kString, kInt, kOnOff, kEnum };

struct ParamSpec {
  const char* key;
  ParamType type;
  bool required;
  const char* const* enum_values;  // kEnum 用，nullptr 结尾；其它类型为 nullptr
};

struct CommandSpec {
  const char* name;
  std::vector<ParamSpec> params;  // 顺序即 argv 位置顺序
};

inline const char* const kIceModes[] = {"auto", "host", "srflx", "relay",
                                        nullptr};
inline const char* const kVideoChannels[] = {"remote", "local", nullptr};
inline const char* const kAudioFlags[] = {"aec", "ns", "agc", nullptr};

// 43 条命令；23 条带参数，顺序即 argv 位置顺序。
inline const std::vector<CommandSpec>& CommandTable() {
  static const std::vector<CommandSpec> kTable = {
      {"register",
       {{"name", ParamType::kString, true, nullptr},
        {"server", ParamType::kString, false, nullptr},
        {"port", ParamType::kInt, false, nullptr}}},
      {"call", {{"peer_id", ParamType::kInt, true, nullptr}}},
      {"data_channel_msg", {{"text", ParamType::kString, true, nullptr}}},
      {"signal_msg",
       {{"peer_id", ParamType::kInt, true, nullptr},
        {"text", ParamType::kString, true, nullptr}}},
      {"leave", {}},
      {"get_roster", {}},
      {"peer_connection_status", {}},
      {"signal_disconnect", {}},
      {"get_stats", {}},
      {"quit", {}},
      {"set_ice_transports",
       {{"mode", ParamType::kEnum, true, kIceModes}}},
      {"switch_ice", {{"mode", ParamType::kEnum, true, kIceModes}}},
      {"reconnect", {}},
      {"get_ice_config", {}},
      {"video_on", {}},
      {"video_off", {}},
      {"set_bitrate", {{"kbps", ParamType::kInt, true, nullptr}}},
      {"set_framerate", {{"fps", ParamType::kInt, true, nullptr}}},
      {"set_degradation", {{"mode", ParamType::kString, true, nullptr}}},
      {"set_pc_bitrate",
       {{"min_kbps", ParamType::kInt, true, nullptr},
        {"start_kbps", ParamType::kInt, true, nullptr},
        {"max_kbps", ParamType::kInt, true, nullptr}}},
      {"set_jitter_min_delay",
       {{"delay_ms", ParamType::kInt, true, nullptr}}},
      {"get_video_status", {}},
      {"get_video_devices", {}},
      {"set_video_device", {{"id", ParamType::kString, true, nullptr}}},
      {"get_video_device_capabilities",
       {{"id", ParamType::kString, true, nullptr}}},
      {"set_video_profile",
       {{"width", ParamType::kInt, true, nullptr},
        {"height", ParamType::kInt, true, nullptr},
        {"fps", ParamType::kInt, true, nullptr}}},
      {"set_video_stats",
       {{"enabled", ParamType::kOnOff, true, nullptr},
        {"interval_ms", ParamType::kInt, false, nullptr}}},
      {"request_keyframe", {}},
      {"get_audio_devices", {}},
      {"set_audio_device", {{"id", ParamType::kString, true, nullptr}}},
      {"get_audio_output_devices", {}},
      {"set_audio_output_device",
       {{"id", ParamType::kString, true, nullptr}}},
      {"speaker_on", {}},
      {"speaker_off", {}},
      {"speaker_mute", {{"muted", ParamType::kOnOff, true, nullptr}}},
      {"audio_on", {}},
      {"audio_off", {}},
      {"get_audio_status", {}},
      {"set_audio_processing",
       {{"flag", ParamType::kEnum, true, kAudioFlags},
        {"enabled", ParamType::kOnOff, true, nullptr}}},
      {"get_audio_config", {}},
      {"set_audio_config",
       {{"key", ParamType::kString, true, nullptr},
        {"value", ParamType::kString, true, nullptr}}},
      {"set_audio_stats",
       {{"enabled", ParamType::kOnOff, true, nullptr},
        {"interval_ms", ParamType::kInt, false, nullptr}}},
      {"get_video_render",
       {{"channel", ParamType::kEnum, false, kVideoChannels}}},
  };
  return kTable;
}

#endif  // APPS_PEERCONNECTION_WEBRTC_CLIENT_COMMAND_SPEC_H_
