#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <string>
#include <sys/stat.h>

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

  webrtc_engine engine;
  engine.SetShmName(shm_name);
  engine.SetLocalShmName(shm_name_local);
  if (!engine.Start()) {
    RTC_LOG(LS_ERROR) << "engine Start failed";
    return 1;
  }
  engine.ConfigureIce(ice_cfg);

  UnixSocketServer server(socket_path);
  EngineController controller(&engine, &server, signal_server, signal_port);
  engine.RegisterObserver(&controller);
  server.AddObserver(&controller);

  server.Start();
  RTC_LOG(LS_INFO) << "unix socket: " << socket_path
                   << ", signal server: " << signal_server << ":"
                   << signal_port;

  server.Wait();  // 阻塞直到 quit 命令

  server.Stop();
  engine.Stop();
  return 0;
}
