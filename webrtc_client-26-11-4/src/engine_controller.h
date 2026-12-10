#ifndef APPS_PEERCONNECTION_WEBRTC_CLIENT_ENGINE_CONTROLLER_H_
#define APPS_PEERCONNECTION_WEBRTC_CLIENT_ENGINE_CONTROLLER_H_

#include <atomic>
#include <string>
#include <vector>

#include <json/json.h>

#include "engine_observer.h"
#include "ipc/unix_socket_server.h"

class webrtc_engine;

// 一条命令的请求上下文：区分文本/JSON 通道，记录回执所需的信息。
struct RequestContext {
  bool json = false;
  int client_id = -1;
  Json::Value id;  // 文本通道为 null
  std::string cmd;
  bool rejected = false;
  bool quit = false;
  std::string code, msg;

  void Reject(const std::string& c, const std::string& m) {
    rejected = true;
    code = c;
    msg = m;
  }
};

// 前端与引擎之间的命令/事件分发中枢：把 unix socket 的文本命令转成 webrtc_engine
// 调用，把引擎事件转成 JSON 推回上层。同时实现 UnixSocketObserver 与 EngineObserver。
class EngineController : public UnixSocketObserver, public EngineObserver {
 public:
  EngineController(webrtc_engine* engine, UnixSocketServer* server,
            const std::string& signal_server, int signal_port);

  // 启动自动注册信令：enabled=true 且 name 非空时，signaling 线程每
  // retry_ms 检查一次，未登录且无进行中的尝试就发起注册。
  void SetAutoRegister(bool enabled, const std::string& name, int retry_ms);
  void StartAutoRegister();
  void StopAutoRegister();

  // UnixSocketObserver（io 线程回调，须快速返回）
  void OnClientConnected(int client_id) override;
  void OnLineReceived(int client_id, const std::string& line) override;
  void OnClientDisconnected(int client_id) override;

  // EngineObserver（signaling 线程回调）
  void OnSignalSignedIn(int my_id) override;
  void OnSignalDisconnected() override;
  void OnSignalRoster(const std::vector<PeerInfo>& peers) override;
  void OnSignalCall(int from) override;
  void OnSignalMessage(int from, const std::string& text) override;
  void OnCallEnded(int from) override;
  void OnSignalError(const std::string& code, const std::string& msg) override;
  void OnEngineError(const std::string& code, const std::string& msg) override;
  void OnLocalSdp(const std::string& type, const std::string& sdp) override;
  void OnRemoteSdp(const std::string& type, const std::string& sdp) override;
  void OnLocalCandidate(const std::string& candidate,
                        const std::string& sdp_mid, int sdp_mline_index) override;
  void OnRemoteCandidate(const std::string& candidate,
                         const std::string& sdp_mid, int sdp_mline_index) override;
  void OnPeerConnectionStateChange(
      webrtc::PeerConnectionInterface::PeerConnectionState state) override;
  void OnDataChannelStateChange(
      webrtc::DataChannelInterface::DataState state) override;
  void OnDataChannelMessage(const std::string& message) override;
  void OnStats(const EngineStats& stats) override;
  void OnSignalSwitchIce(int from) override;
  void OnSignalReconnect(int from) override;
  void OnIceSwitched(bool success) override;
  void OnReconnected(bool success) override;
  void OnVideoStateChanged(bool enabled) override;
  void OnVideoSwitched(bool enabled, bool success) override;
  void OnVideoState(const VideoState& state) override;
  void OnVideoStats(const VideoStats& stats) override;
  void OnKeyFrameRequested(bool success) override;
  void OnVideoDevices(const std::vector<webrtc_media::VideoDeviceInfo>& devices,
                      const std::string& current_id) override;
  void OnVideoDeviceChanged(const std::string& id, const std::string& name,
                            bool success) override;
  void OnVideoDeviceCapabilities(
      const std::string& id,
      const std::vector<webrtc_media::VideoFormatCapability>& formats) override;
  void OnVideoProfile(int width, int height, int fps, bool success) override;
  void OnVideoDevicesChanged(
      const std::vector<webrtc_media::VideoDeviceInfo>& devices,
      const std::string& current_id, const std::string& reason) override;
  void OnVideoDeviceLost(const std::string& id) override;
  void OnRemoteVideoStarted() override;
  void OnRemoteVideoStopped() override;
  void OnAudioStateChanged(bool enabled) override;
  void OnAudioSwitched(bool enabled, bool success) override;
  void OnAudioStatus(const AudioStateSnapshot& state) override;
  void OnAudioDevices(
      const std::vector<webrtc_media::AudioDeviceInfo>& devices,
      const std::string& current) override;
  void OnAudioDeviceChanged(const std::string& id, const std::string& name,
                            bool success) override;
  void OnAudioOutputDevices(
      const std::vector<webrtc_media::AudioDeviceInfo>& devices,
      const std::string& current) override;
  void OnAudioOutputDeviceChanged(const std::string& id,
                                  const std::string& name,
                                  bool success) override;
  void OnAudioOutputDevicesChanged(
      const std::vector<webrtc_media::AudioDeviceInfo>& devices,
      const std::string& current, const std::string& reason) override;
  void OnAudioOutputDeviceLost(const std::string& id) override;
  void OnSpeakerState(bool enabled, bool muted, bool success) override;
  void OnAudioProcessingChanged(
      const webrtc_media::AudioProcessingState& state) override;
  void OnAudioConfig(const AudioConfigSnapshot& config) override;
  void OnAudioDevicesChanged(
      const std::vector<webrtc_media::AudioDeviceInfo>& devices,
      const std::string& current, const std::string& reason) override;
  void OnAudioDeviceLost(const std::string& id) override;
  void OnAudioStats(const AudioStats& stats) override;
  void OnRemoteAudioStarted() override;
  void OnRemoteAudioStopped() override;
  void OnVideoRender(const VideoRenderInfo& info) override;
  void OnVideoRenderStopped(const std::string& channel) override;

 private:
  // signaling 线程执行：分流 → 解析成 argv → 统一分发 → 回执。
  void HandleLine(const std::string& line, int client_id);
  void ParseTextArgs(const std::string& line, std::vector<std::string>* args);
  bool ParseJsonRequest(const std::string& line, RequestContext* ctx,
                        std::vector<std::string>* args);
  bool BuildArgs(const struct CommandSpec& spec, const Json::Value& params,
                 std::vector<std::string>* args, std::string* error);
  void Dispatch(const std::vector<std::string>& args, RequestContext& ctx);
  void Reply(const RequestContext& ctx);
  void Send(const std::string& msg);
  void SendError(const std::string& code, const std::string& msg);
  void SendIceConfig();  // 回显当前 ICE 配置

  // 自动注册（signaling 线程内执行）。
  void AutoRegisterTick();

  webrtc_engine* engine_;
  UnixSocketServer* server_;
  std::string signal_server_;
  int signal_port_;
  std::vector<PeerInfo> peers_;

  bool auto_register_enabled_ = false;
  std::string auto_register_name_;
  int auto_register_retry_ms_ = 5000;
  std::atomic<bool> auto_register_running_{false};
  bool auto_attempt_pending_ = false;     // signaling 线程
  bool auto_register_suppressed_ = false; // signaling 线程：手动断开后暂停
};

#endif  // APPS_PEERCONNECTION_WEBRTC_CLIENT_ENGINE_CONTROLLER_H_
