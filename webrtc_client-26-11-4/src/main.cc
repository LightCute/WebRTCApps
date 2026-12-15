#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <memory>
#include <csignal>
#include <string>
#include <sys/stat.h>

#include "audio_tap.h"
#include "engine_controller.h"
#include "ice_config.h"
#include "rtc_base/logging.h"
#include "rtc_log_sink.h"
#include "ipc/unix_socket_server.h"
#include "webrtc_engine.h"

using namespace webrtc;

namespace {

std::string ParseStrFlag(int argc, char* argv[], const char* name,
                         const std::string& def) {
  std::string prefix = std::string("--") + name + "=";
  std::string bare = std::string("--") + name;
  for (int i = 1; i < argc; i++) {
    std::string a = argv[i];
    if (a.rfind(prefix, 0) == 0) {
      return a.substr(prefix.size());
    }
    if (a == bare && i + 1 < argc) {
      return argv[i + 1];
    }
  }
  return def;
}

int ParseIntFlag(int argc, char* argv[], const char* name, int def) {
  return std::atoi(ParseStrFlag(argc, argv, name, std::to_string(def)).c_str());
}

// 布尔开关：--flag 或 --flag=0/1/true/false；缺省 false。
// 用 ParseStrFlag 会误吞后面的 --xxx 参数，所以单独实现。
bool HasFlag(int argc, char* argv[], const char* name) {
  const std::string bare = std::string("--") + name;
  const std::string prefix = bare + "=";
  for (int i = 1; i < argc; i++) {
    const std::string a = argv[i];
    if (a == bare) return true;
    if (a.rfind(prefix, 0) == 0) {
      const std::string v = a.substr(prefix.size());
      return !(v.empty() || v == "0" || v == "false" || v == "no");
    }
  }
  return false;
}

std::string MakeLogFilePath(const std::string& log_dir) {
  mkdir(log_dir.c_str(), 0755);
  std::time_t now = std::time(nullptr);
  std::tm tm_now{};
  localtime_r(&now, &tm_now);
  char ts[32];
  std::strftime(ts, sizeof(ts), "%Y%m%d_%H%M%S", &tm_now);
  return log_dir + "/webrtc_engine_" + ts + ".log";
}

}  // namespace

int main(int argc, char* argv[]) {
  signal(SIGPIPE, SIG_IGN);  // 客户端瞬断写 socket 不应杀进程
  // 配置优先级：命令行 flag > .env 文件 > 默认值。
  std::string env_file = ParseStrFlag(argc, argv, "env_file", ".env");
  auto env = LoadEnvFile(env_file);
  auto Get = [&](const char* key, const std::string& flag_val,
                 const std::string& def) -> std::string {
    if (!flag_val.empty()) return flag_val;
    auto it = env.find(key);
    return (it != env.end() && !it->second.empty()) ? it->second : def;
  };

  std::string socket_path =
      ParseStrFlag(argc, argv, "socket_path", "/tmp/webrtc_engine.sock");
  std::string signal_server =
      Get("WEBRTC_SERVER", ParseStrFlag(argc, argv, "server", ""), "127.0.0.1");
  int signal_port = ParseIntFlag(argc, argv, "port", 0);
  if (signal_port == 0) {
    auto it = env.find("WEBRTC_SERVER_PORT");
    signal_port = (it != env.end()) ? std::atoi(it->second.c_str()) : 8888;
  }
  std::string log_dir =
      ParseStrFlag(argc, argv, "log_dir", "/tmp/webrtc_engine");

  // SHM 渲染段名：
  //   remote --shm_name / WEBRTC_SHM_NAME
  //   local  --shm_name_local / WEBRTC_SHM_LOCAL_NAME
  // 缺省都由 socket_path 的 FNV1a 派生，前缀区分。
  uint32_t name_hash = 2166136261u;
  for (const unsigned char c : socket_path) {
    name_hash ^= c;
    name_hash *= 16777619u;
  }

  std::string shm_name = ParseStrFlag(argc, argv, "shm_name", "");
  if (shm_name.empty()) {
    auto it = env.find("WEBRTC_SHM_NAME");
    if (it != env.end()) {
      shm_name = it->second;
    }
  }
  if (shm_name.empty()) {
    shm_name = "/wc_video_remote_" + std::to_string(name_hash);
  }
  if (shm_name[0] != '/') {
    shm_name = "/" + shm_name;
  }

  std::string shm_name_local =
      ParseStrFlag(argc, argv, "shm_name_local", "");
  if (shm_name_local.empty()) {
    auto it = env.find("WEBRTC_SHM_LOCAL_NAME");
    if (it != env.end()) {
      shm_name_local = it->second;
    }
  }
  if (shm_name_local.empty()) {
    shm_name_local = "/wc_video_local_" + std::to_string(name_hash);
  }
  if (shm_name_local[0] != '/') {
    shm_name_local = "/" + shm_name_local;
  }

  IceConfig ice_cfg;
  ice_cfg.stun_uri =
      Get("WEBRTC_STUN", ParseStrFlag(argc, argv, "stun", ""), "");
  ice_cfg.turn_uri =
      Get("WEBRTC_TURN_SERVER", ParseStrFlag(argc, argv, "turn", ""), "");
  ice_cfg.turn_user =
      Get("WEBRTC_TURN_USER", ParseStrFlag(argc, argv, "turn_user", ""), "");
  ice_cfg.turn_pass =
      Get("WEBRTC_TURN_PASSWORD", ParseStrFlag(argc, argv, "turn_pass", ""), "");
  ice_cfg.mode = ParseIceTransports(Get(
      "ICE_TRANSPORTS", ParseStrFlag(argc, argv, "ice_transports", ""),
      "auto"));
  ice_cfg.min_port = std::atoi(
      Get("WEBRTC_MIN_PORT", ParseStrFlag(argc, argv, "min_port", ""), "0").c_str());
  ice_cfg.max_port = std::atoi(
      Get("WEBRTC_MAX_PORT", ParseStrFlag(argc, argv, "max_port", ""), "0").c_str());

  // 日志：所有 RTC_LOG 统一走 RtcLogSink（时间戳 + file:line + stderr + 文件）。
  RtcLogSink log_sink(MakeLogFilePath(log_dir));
  LogMessage::SetLogToStderr(false);
  LogMessage::AddLogToStream(&log_sink, LS_INFO);

  // 远端音频 tap（ASR 用）：空则不启动。优先 env 文件，其次进程环境变量。
  std::string audio_tap_socket =
      Get("WEBRTC_REMOTE_AUDIO_TAP",
          ParseStrFlag(argc, argv, "remote_audio_tap", ""), "");
  if (audio_tap_socket.empty()) {
    const char* e = std::getenv("WEBRTC_REMOTE_AUDIO_TAP");
    if (e != nullptr) audio_tap_socket = e;
  }
  std::unique_ptr<RemoteAudioTap> audio_tap;
  if (!audio_tap_socket.empty()) {
    audio_tap = std::make_unique<RemoteAudioTap>(audio_tap_socket);
    audio_tap->Start();
    RTC_LOG(LS_INFO) << "remote audio tap: " << audio_tap_socket;
  }

  webrtc_engine engine;
  engine.SetRemoteAudioTap(audio_tap.get());
  engine.SetShmName(shm_name);
  engine.SetLocalShmName(shm_name_local);
  if (!engine.Start()) {
    RTC_LOG(LS_ERROR) << "engine Start failed";
    return 1;
  }
  engine.ConfigureIce(ice_cfg);

  // 自动注册：仅当显式传 --auto_register 时启用（避免测试默认加载 .env
  // 时误连生产信令）；名字/重试间隔来自 .env，可用 flag 覆盖。
  const bool auto_register = HasFlag(argc, argv, "auto_register");
  const std::string register_name =
      Get("WEBRTC_REGISTER_NAME", ParseStrFlag(argc, argv, "register_name", ""),
          "");
  int register_retry_ms = std::atoi(
      Get("WEBRTC_REGISTER_RETRY_MS",
          ParseStrFlag(argc, argv, "register_retry_ms", ""), "5000")
          .c_str());
  if (register_retry_ms < 1000) register_retry_ms = 1000;

  UnixSocketServer server(socket_path);
  EngineController controller(&engine, &server, signal_server, signal_port);
  controller.SetAutoRegister(auto_register, register_name, register_retry_ms);
  engine.RegisterObserver(&controller);
  server.AddObserver(&controller);

  server.Start();
  controller.StartAutoRegister();
  RTC_LOG(LS_INFO) << "unix socket: " << socket_path
                   << ", signal server: " << signal_server << ":"
                   << signal_port;

  server.Wait();  // 阻塞直到 quit 命令

  controller.StopAutoRegister();
  server.Stop();
  engine.Stop();
  return 0;
}
