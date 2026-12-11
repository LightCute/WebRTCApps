#ifndef APPS_PEERCONNECTION_WEBRTC_CLIENT_WEBRTC_ENGINE_H_
#define APPS_PEERCONNECTION_WEBRTC_CLIENT_WEBRTC_ENGINE_H_

#include <memory>
#include <optional>
#include <atomic>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "api/audio/audio_device.h"
#include "api/audio/audio_processing.h"
#include "api/audio_options.h"
#include "api/data_channel_interface.h"
#include "api/jsep.h"
#include "api/make_ref_counted.h"
#include "api/media_stream_interface.h"
#include "api/peer_connection_interface.h"
#include "api/rtc_error.h"
#include "api/rtp_receiver_interface.h"
#include "api/rtp_sender_interface.h"
#include "api/scoped_refptr.h"
#include "api/set_local_description_observer_interface.h"
#include "api/stats/rtc_stats_collector_callback.h"
#include "api/stats/rtc_stats_report.h"
#include "api/set_remote_description_observer_interface.h"
#include "api/video/video_frame.h"
#include "api/video/video_sink_interface.h"
#include "api/video/video_source_interface.h"
#include "engine_observer.h"
#include "ice_config.h"
#include "media/audio_device.h"
#include "media/audio_device_monitor.h"
#include "media/audio_processing.h"
#include "rtc_base/thread.h"
#include "signaling/ws_signaling_client.h"

namespace webrtc_media {
class ShmVideoChannel;
class ShmVideoSink;
}  // namespace webrtc_media

namespace webrtc_media {
class VideoDeviceMonitor;
}  // namespace webrtc_media

// WebRTC 客户端核心类：
// 三线程 + 信令客户端 + PeerConnectionFactory/PeerConnection/DataChannel +
// offer/answer 流程。自身实现三个长生命周期观察者接口，避免全局变量。
class webrtc_engine : public SignalingClientObserver,
                      public webrtc::PeerConnectionObserver,
                      public webrtc::DataChannelObserver {
 public:
  webrtc_engine();
  ~webrtc_engine();

  webrtc_engine(const webrtc_engine&) = delete;
  webrtc_engine& operator=(const webrtc_engine&) = delete;

  bool Start();
  void Stop();

  bool is_running() const { return signaling_thread_ != nullptr; }
  webrtc::Thread* signaling_thread() const { return signaling_thread_.get(); }
  webrtc::Thread* worker_thread() const { return worker_thread_.get(); }
  webrtc::Thread* network_thread() const { return network_thread_.get(); }

  void ConnectToServer(const std::string& server, int port,
                       const std::string& client_name);
  void DisconnectFromServer();
  // 软断开信令服务器（保留 io 线程，可再次 ConnectToServer 重连）。
  void DisconnectSignal();
  void RegisterObserver(EngineObserver* observer);
  // 配置 ICE（STUN/TURN + 传输模式），须在首次 call 前调用。
  void ConfigureIce(const IceConfig& cfg);
  // 远端音频 tap（PCM 统计/ASR 用）；sink 由调用方持有，须在引擎 Stop 后释放。
  void SetRemoteAudioTap(webrtc::AudioTrackSinkInterface* sink);
  // 运行时切换 ICE 模式（空闲时用，下次 call 生效；只改 mode，server 沿用）。
  void SetIceTransports(const std::string& mode);
  // 通话中切换本端 ICE 模式 + 重建 PC 重新连接（通知对端 switch_ice，
  // 由 offerer 重建后重新 offer；对端 mode 不变）。
  void SwitchIce(const std::string& mode);
  // 通话中手动触发 ICE 重启（复用旧候选，不重建 PC、不改 mode）。
  void Reconnect();
  // 开/关本地视频（唯一入口）：
  // - 空闲：开/关摄像头采集 + local 预览，并设定下次通话是否带视频；
  // - 通话中：开/关采集/预览 + AddTrack/RemoveTrack + 重新 offer/answer。
  // video_off 一定释放 video_source_（停止采集）。
  void VideoOn();
  void VideoOff();
  // 视频参数控制（通话中，SetParameters 动态改，不重协商）。
  void SetBitrate(int max_kbps);
  void SetFramerate(int fps);
  void SetDegradation(const std::string& mode);
  // 传输层实验参数（通话中）：
  // - SetPcBitrate 约束本端发送方向 BWE 的 min/start/max，-1 = 不设置；
  // - SetJitterBufferMinimumDelay 设置本端远端视频接收器的最小缓冲延迟，
  //   -1 = 恢复默认，0..5000ms。
  bool SetPcBitrate(int min_kbps, int start_kbps, int max_kbps);
  bool SetJitterBufferMinimumDelay(int delay_ms);
  // 回读当前视频参数（供前端回显）。
  void GetVideoStatus();
  // 视频设备：枚举 / 选择（空闲记住、通话中立即切换，不重协商）。
  void GetVideoDevices();
  bool SetVideoDevice(const std::string& id);  // false = 设备不存在
  // 采集能力查询（格式 → 尺寸 → 帧率）；false = 设备不存在。
  bool GetVideoDeviceCapabilities(const std::string& id);
  // 设置采集档位（分辨率 + 帧率）；空闲记住、通话中立即切换。
  // false = 该设备不支持此档位（不做任何更改）。
  bool SetVideoProfile(int width, int height, int fps);
  // 周期性视频统计上报开关（interval_ms 默认 2000，clamp 到 [500,10000]）。
  void SetVideoStats(bool enabled, int interval_ms);
  // 音频：录音设备枚举 / 选择（空闲记住，下次开音频生效）。
  void GetAudioDevices();
  bool SetAudioDevice(const std::string& name);  // false = 设备不存在
  // 音频：播放设备枚举 / 选择（default = 系统默认；运行中切换失败回滚）。
  void GetAudioOutputDevices();
  bool SetAudioOutputDevice(const std::string& id);  // false = 设备不存在/切换失败
  // 扬声器：软静音（playout 继续） / 硬停 playout（StopPlayout）。
  bool SetSpeakerMute(bool muted);
  bool SetSpeakerEnabled(bool enabled);
  // 通话中开/关本端音频轨（AddTrack/RemoveTrack + 重新 offer/answer）。
  void AudioOn();
  void AudioOff();
  // 回读音频状态（设备 / 开关 / AEC-NS-AGC）。
  void GetAudioStatus();
  // 运行时切换音频处理开关（flag = aec / ns / agc），不重协商（旧接口）。
  bool SetAudioProcessing(const std::string& flag, bool on);
  // 读取 / 修改完整音频配置（dotted key，见 media/audio_processing.h）。
  void GetAudioConfig();
  bool SetAudioConfig(const std::string& key, const std::string& value,
                      std::string* error);
  // 周期性音频统计上报开关（interval_ms 默认 2000，clamp 到 [500,10000]）。
  void SetAudioStats(bool enabled, int interval_ms);
  // 强制请求一个关键帧（I 帧）；false = 当前没有视频发送者。
  bool RequestKeyFrame();
  // SHM 视频渲染：段名由 main 传入；为空时引擎用随机名。
  void SetShmName(const std::string& name);       // remote 通道
  void SetLocalShmName(const std::string& name);  // local 通道
  // 查询 SHM 渲染信息（channel = "remote"（默认）或 "local"）；
  // 段尚未创建返回 false。
  bool GetVideoRender(const std::string& channel = "remote");
  bool video_enabled() const { return video_enabled_; }
  // 当前 ICE 配置（供前端回显）。
  const IceConfig& ice_config() const { return ice_config_; }

  bool is_signed_in() const { return signed_in_; }
  int my_id() const { return my_id_; }
  const std::string& client_name() const {
    return signaling_client_.client_name();
  }
  bool callback_on_signaling_thread() const {
    return callback_on_signaling_thread_;
  }

  // 测试专用：注入一个失败事件（不改变真实状态）。
  // 仅由隐藏命令 __test_fault 调用，用于覆盖协议失败事件。
  void InjectTestFault(const std::string& code);

  bool InitializePeerConnectionFactory();
  bool CreatePeerConnection();
  bool CreateDataChannel();

  bool is_peer_connection_created() const { return peer_connection_ != nullptr; }
  bool is_data_channel_created() const { return data_channel_ != nullptr; }

  // 呼叫：主叫侧发起（建 PC/DC + CreateOffer）。
  void StartCall(int peer_id);
  // 挂断当前通话（发 leave，服务器通知双方清理）。
  void Leave();
  // 主动查询在线列表。
  void GetRoster();
  // 请求采集运行时状态（DataChannel 同步信息 + PeerConnection GetStats），
  // 结果经 EngineObserver::OnStats 回调上抛。
  void RequestStats();
  // 通过 DataChannel 发消息。
  bool SendDataChannelMessage(const std::string& message);
  // 通过信令服务器转发文本消息（无需通话，双方在线即可）。
  bool SendSignalMessage(int peer_id, const std::string& text);

  // 通话状态（供上层/测试）。
  bool is_connected() const { return is_connected_; }
  bool is_data_channel_open() const { return data_channel_open_; }
  const std::string& last_received_message() const {
    return last_received_message_;
  }
  int peer_id() const { return peer_id_; }

  // SignalingClientObserver
  void OnSignalSignedIn(int my_id) override;
  void OnSignalDisconnected() override;
  void OnSignalRoster(const std::vector<PeerInfo>& peers) override;
  void OnSignalCall(int from, const std::string& sdp) override;
  void OnSignalAnswer(int from, const std::string& sdp) override;
  void OnSignalCandidate(int from, const std::string& candidate,
                   const std::string& sdp_mid, int sdp_mline_index) override;
  void OnSignalLeave(int from) override;
  void OnSignalPeerGone(int from) override;
  void OnSignalMessage(int from, const std::string& text) override;
  void OnSignalError(const std::string& code, const std::string& msg) override;
  void OnSignalSwitchIce(int from) override;
  void OnSignalReconnect(int from) override;
  void OnSignalReoffer(int from, const std::string& sdp) override;

  // PeerConnectionObserver
  void OnSignalingChange(
      webrtc::PeerConnectionInterface::SignalingState new_state) override;
  void OnDataChannel(
      webrtc::scoped_refptr<webrtc::DataChannelInterface> data_channel) override;
  void OnAddTrack(
      webrtc::scoped_refptr<webrtc::RtpReceiverInterface> receiver,
      const std::vector<webrtc::scoped_refptr<webrtc::MediaStreamInterface>>&
          streams) override;
  void OnRemoveTrack(
      webrtc::scoped_refptr<webrtc::RtpReceiverInterface> receiver) override;
  void OnIceGatheringChange(
      webrtc::PeerConnectionInterface::IceGatheringState new_state) override;
  void OnIceConnectionChange(
      webrtc::PeerConnectionInterface::IceConnectionState new_state) override;
  void OnIceCandidate(const webrtc::IceCandidate* candidate) override;
  void OnConnectionChange(
      webrtc::PeerConnectionInterface::PeerConnectionState state) override;

  // DataChannelObserver
  void OnStateChange() override;
  void OnMessage(const webrtc::DataBuffer& buffer) override;

 private:
  // CreateOffer/CreateAnswer 回调（长期持有，CreateOffer/CreateAnswer 收裸指针）
  class CreateSdpObserver : public webrtc::CreateSessionDescriptionObserver {
   public:
    explicit CreateSdpObserver(webrtc_engine* engine) : engine_(engine) {}
    void OnSuccess(webrtc::SessionDescriptionInterface* desc) override;
    void OnFailure(webrtc::RTCError error) override;

   private:
    webrtc_engine* engine_;
  };

  // SetLocalDescription 回调（每次新建）
  class SetLocalObserver
      : public webrtc::SetLocalDescriptionObserverInterface {
   public:
    explicit SetLocalObserver(webrtc_engine* engine) : engine_(engine) {}
    void OnSetLocalDescriptionComplete(webrtc::RTCError error) override;

   private:
    webrtc_engine* engine_;
  };

  // SetRemoteDescription 回调（每次新建；is_offer 区分收的是 offer 还是 answer）
  class SetRemoteObserver
      : public webrtc::SetRemoteDescriptionObserverInterface {
   public:
    SetRemoteObserver(webrtc_engine* engine, bool is_offer)
        : engine_(engine), is_offer_(is_offer) {}
    void OnSetRemoteDescriptionComplete(webrtc::RTCError error) override;

   private:
    webrtc_engine* engine_;
    bool is_offer_;
  };

  // 周期性视频统计回调：只挑视频相关字段，上报后预约下一次采集。
  class VideoStatsCollector : public webrtc::RTCStatsCollectorCallback {
   public:
    explicit VideoStatsCollector(webrtc_engine* engine) : engine_(engine) {}
    void OnStatsDelivered(
        const webrtc::scoped_refptr<const webrtc::RTCStatsReport>& report)
        override;

   private:
    webrtc_engine* engine_;
  };

  // 周期性音频统计回调：只挑音频 RTP + APM 回声诊断字段。
  class AudioStatsCollector : public webrtc::RTCStatsCollectorCallback {
   public:
    explicit AudioStatsCollector(webrtc_engine* engine) : engine_(engine) {}
    void OnStatsDelivered(
        const webrtc::scoped_refptr<const webrtc::RTCStatsReport>& report)
        override;

   private:
    webrtc_engine* engine_;
  };

  // GetStats 回调：携带已采集的 DataChannel 快照，收到 RTCStatsReport 后补齐
  // transport/candidate-pair/pc 信息并上抛。
  class StatsCollector : public webrtc::RTCStatsCollectorCallback {
   public:
    StatsCollector(webrtc_engine* engine, EngineStats stats);
    void OnStatsDelivered(
        const webrtc::scoped_refptr<const webrtc::RTCStatsReport>& report)
        override;

   private:
    webrtc_engine* engine_;
    EngineStats stats_;
  };

  // 以下方法都必须在 signaling 线程执行（由外层 BlockingCall / 信令回调保证）。
  bool InitializePeerConnectionFactoryImpl();
  bool CreatePeerConnectionImpl();
  bool CreateDataChannelImpl();
  void StartCallImpl(int peer_id);
  bool SendDataChannelMessageImpl(const std::string& message);
  void CreateOffer();
  void CreateAnswer();
  // 在 SDP 协商前把视频 transceiver 的 Absolute Capture Time 扩展打开，
  // 供 PC 侧恢复每帧采集 NTP（不依赖 RTCP SR）。
  void EnableAbsoluteCaptureTimeForVideo();
  void CreateOfferIceRestart();   // 同 PC 上 ICE 重启（复用旧候选，新 ufrag）
  void ReconnectImpl();           // reconnect 命令的 signaling 线程实现
  void ReleasePeerConnection();   // 只拆 PC/DC，保留 factory 与通话身份
  void RebuildAndOffer();         // 释放旧 PC 后按本端 mode 重建并发起新 offer（命令方对称）
  void SetRemoteOffer(const std::string& sdp);
  void SetRemoteAnswer(const std::string& sdp);
  void AddRemoteCandidate(const std::string& candidate,
                          const std::string& sdp_mid, int sdp_mline_index);
  void ClosePeerConnection();
  void RequestStatsImpl();
  void CollectDataChannelStatsImpl(EngineStats::DataChannelInfo* out);
  // 视频：摄像头生命周期 + SHM 预览。
  bool EnsureEnvironment();   // 只创建 Environment（不需要 PC factory）
  bool EnsureVideoSource();   // 按 pending 设备/档位创建 video_source_
  bool StartCamera();         // EnsureEnvironment + EnsureVideoSource + local 预览
  void StopCamera();          // 停 local 预览 + 释放 video_source_（停止采集）
  void EnsureLocalPreview();  // 创建 local channel/sink 并挂到 video_source_
  void VideoOnImpl();
  void VideoOffImpl();
  void SetBitrateImpl(int max_kbps);
  void SetFramerateImpl(int fps);
  void SetDegradationImpl(const std::string& mode);
  bool SetPcBitrateImpl(int min_kbps, int start_kbps, int max_kbps);
  bool SetJitterBufferMinimumDelayImpl(int delay_ms);
  void GetVideoStatusImpl();
  void GetVideoDevicesImpl();
  bool SetVideoDeviceImpl(const std::string& id);
  // 在 [ice_config_.min_port, max_port] 内轮换端口窗口（每次建 PC 换一组），
  // 避免 TURN 分配在上一通失败后仍占用同一本地 5-tuple 导致重呼 437。
  void ApplyIcePortWindow();
  void SetVideoStatsImpl(bool enabled, int interval_ms);
  void ScheduleVideoStats();
  void CollectVideoStats();
  bool RequestKeyFrameImpl();
  bool GetVideoDeviceCapabilitiesImpl(const std::string& id);
  bool SetVideoProfileImpl(int width, int height, int fps);
  // 热插拔：设备集合变化（监听线程 marshal 到 signaling 线程）。
  void OnVideoDevicesChangedImpl(
      const std::vector<webrtc_media::VideoDeviceInfo>& devices);
  void TriggerRenegotiation();      // 命令方直接 CreateOffer（对称重协商）
  void CreateVideoTrack();          // 懒创建合成源 + VideoTrack
  bool AddVideoTrackToPc();         // AddTrack 到当前 PC（返回成败）
  bool RemoveVideoTrackFromPc();    // RemoveTrack + 释放 track/sender（返回成败）
  bool ApplyRtpParameters();        // 用当前 video_params_ 调 video_sender_->SetParameters
  // 音频（第一期：采集上行 + 设备选择 + 音频处理开关）
  // 设备查询/选择可能发生在首次通话之前：按需初始化 factory（含 ADM）。
  bool EnsureAudioReady();
  void GetAudioDevicesImpl();
  bool SetAudioDeviceImpl(const std::string& name);
  void GetAudioOutputDevicesImpl();
  bool SetAudioOutputDeviceImpl(const std::string& id);
  bool SetSpeakerMuteImpl(bool muted);
  bool SetSpeakerEnabledImpl(bool enabled);
  void ApplySpeakerPlayoutState();  // 新通话/远端音频出现后重新应用硬开关
  void AudioOnImpl();
  void AudioOffImpl();
  void GetAudioStatusImpl();
  bool SetAudioProcessingImpl(const std::string& flag, bool on);
  void GetAudioConfigImpl();
  bool SetAudioConfigImpl(const std::string& key, const std::string& value,
                          std::string* error);
  AudioConfigSnapshot BuildAudioConfigSnapshot() const;
  void SetAudioStatsImpl(bool enabled, int interval_ms);
  void CollectAudioStats();
  void ScheduleAudioStats();
  void MaybeRunPendingSwitch();  // 当前重协商结束后执行延迟的 switch_ice
  // SHM 视频渲染（remote + local 两个通道）
  struct ShmRenderState {
    std::string name_hint;
    std::string name;
    std::unique_ptr<webrtc_media::ShmVideoChannel> channel;
    std::unique_ptr<webrtc_media::ShmVideoSink> sink;
    std::vector<std::unique_ptr<webrtc_media::ShmVideoSink>> retired_sinks;
    bool sink_active = false;
    bool ready = false;
    uint32_t width = 0;
    uint32_t height = 0;
  };
  ShmRenderState remote_shm_;
  ShmRenderState local_shm_;
  // 本地预览是否已开启。DMA 模式下没有 SHM sink（UI 直读 DMA-BUF），
  // 所以不能再用 local_shm_.sink_active 表示“预览开着”。
  bool local_preview_active_ = false;
  void EnsureShmChannel(ShmRenderState* state, const std::string& channel);
  // 设备/档位切换后 capturer 重建，DMA socket 可能变化；同步本地端点并重发渲染信息。
  void RefreshLocalVideoEndpoint();
  void StartRemoteShmSink(webrtc::VideoTrackInterface* track);
  // detach=false 用于 track/PC 正在销毁的路径（不 RemoveSink，退休 sink）。
  void StopRemoteShmRendering(bool detach, bool emit_event);
  void StopLocalShmRendering(bool emit_event);
  void OnShmFirstFrame(const std::string& channel, uint32_t width,
                       uint32_t height);
  bool GetVideoRenderImpl(const std::string& channel);
  VideoRenderInfo BuildVideoRenderInfo(const ShmRenderState& state,
                                       const std::string& channel) const;
  void CreateAudioTrack();          // 用当前 AudioOptions 建 source + track
  bool AddAudioTrackToPc();         // 应用录音设备 + AddTrack
  bool RemoveAudioTrackFromPc();
  void ApplySelectedAudioDevice();  // worker 线程按名字设置录音设备
  void ReapplyAudioProcessing();    // worker 线程重新应用 APM 配置（音轨重建后）
  void HandleAudioDevicesChanged();  // signaling 线程：热插拔后重新枚举
  void HandleAudioOutputDevicesChanged(
      const std::vector<webrtc_media::AudioDeviceInfo>& devices);
  void CheckAudioOutputDevice(
      const std::vector<webrtc_media::AudioDeviceInfo>& devices);
  void RefreshSpeakerState();       // worker 线程读取扬声器音量/静音
  void RefreshDeviceState();        // worker 线程读取采样率/声道
  void SetSpeakerVolumePercent(int percent);  // worker 线程设置 0..100
  void SetSpeakerMuted(bool muted);           // worker 线程设置静音

  std::unique_ptr<webrtc::Thread> signaling_thread_;
  std::unique_ptr<webrtc::Thread> worker_thread_;
  std::unique_ptr<webrtc::Thread> network_thread_;

  WebSocketSignalingClient signaling_client_;

  std::optional<webrtc::Environment> environment_;  // 供合成视频源取 task_queue_factory

  webrtc::scoped_refptr<webrtc::PeerConnectionFactoryInterface>
      peer_connection_factory_;
  webrtc::scoped_refptr<webrtc::PeerConnectionInterface> peer_connection_;
  webrtc::scoped_refptr<webrtc::DataChannelInterface> data_channel_;
  webrtc::PeerConnectionInterface::RTCConfiguration rtc_configuration_;
  IceConfig ice_config_;  // 当前 ICE 配置（mode 可变，server 固定）
  webrtc::scoped_refptr<CreateSdpObserver> sdp_observer_;

  // 视频
  bool video_enabled_ = false;
  std::string local_dma_socket_;
  std::string local_video_mode_ = "shm";
  bool video_switch_in_progress_ = false;  // video_on/off 重协商进行中
  webrtc::scoped_refptr<webrtc::VideoTrackSourceInterface> video_source_;
  webrtc::scoped_refptr<webrtc::VideoTrackInterface> video_track_;
  webrtc::scoped_refptr<webrtc::RtpSenderInterface> video_sender_;
  std::unique_ptr<webrtc::VideoSinkInterface<webrtc::VideoFrame>> remote_video_sink_;
  // SHM 视频渲染（remote + local）：段生命周期 = 引擎生命周期。
  // remote_shm_ / local_shm_ 见上方定义。
  webrtc::scoped_refptr<webrtc::VideoTrackInterface> remote_video_track_;
  // 当前视频参数（供 get_video_status 回显 + SetParameters 应用）
  int video_width_ = 640;
  int video_height_ = 480;
  int video_fps_ = 30;
  int video_bitrate_kbps_ = 2000;  // 默认编码器最大码率 2000kbps
  std::string video_degradation_ = "balanced";
  int pc_bitrate_min_kbps_ = -1;
  int pc_bitrate_start_kbps_ = -1;
  int pc_bitrate_max_kbps_ = -1;
  int jitter_min_delay_ms_ = -1;
  // 视频设备：pending 用于下次建源，current 反映当前实际设备
  std::string pending_device_id_;
  std::string current_device_id_;
  int ice_port_window_index_ = 0;      // 端口窗口轮换序号
  bool ice_port_window_seeded_ = false;  // 是否已随机初始化起点
  // 采集档位（与上面的编码参数分开）
  int capture_width_ = 640;
  int capture_height_ = 480;
  int capture_fps_ = 30;
  bool capture_profile_explicit_ = false;  // 用户显式设置过档位（建源时不再用设备默认值覆盖）
  // 热插拔监听 + 上次已知设备 id 集合
  std::unique_ptr<webrtc_media::VideoDeviceMonitor> device_monitor_;
  std::vector<std::string> known_device_ids_;
  // 周期性视频统计
  bool video_stats_enabled_ = false;
  int video_stats_interval_ms_ = 2000;

  // 音频（第一期）
  webrtc::scoped_refptr<webrtc::AudioDeviceModule> adm_;
  webrtc::scoped_refptr<webrtc::AudioProcessing> apm_;
  bool audio_enabled_ = false;
  bool audio_switch_in_progress_ = false;
  webrtc::scoped_refptr<webrtc::AudioSourceInterface> audio_source_;
  webrtc::scoped_refptr<webrtc::AudioTrackInterface> audio_track_;
  webrtc::AudioTrackSinkInterface* remote_audio_tap_ = nullptr;
  webrtc::scoped_refptr<webrtc::AudioTrackInterface> remote_audio_sink_track_;
  webrtc::scoped_refptr<webrtc::RtpSenderInterface> audio_sender_;
  std::string audio_device_id_;                       // 选中的稳定 id（Pulse source name / "default"）
  std::string audio_device_name_;                     // 选中的录音设备描述（空=系统默认）
  std::string audio_output_device_id_;                // 播放设备 id（空/"default"=系统默认）
  std::string audio_output_device_name_;
  int audio_output_device_index_ = -1;                // ADM 播放设备索引（回滚用）
  // 完整 APM 配置（含 AGC1/AGC2/前置增益/HPF/瞬态，pipeline 除外）。
  webrtc::AudioProcessing::Config audio_processing_config_;
  // 音频源参数（下次建音轨生效）与尚未生效的 key。
  webrtc_media::AudioSourceOptions audio_source_options_;
  std::vector<std::string> pending_source_options_;
  // 软件静音（AudioFrameProcessor）与扬声器状态缓存。
  bool mic_muted_ = false;
  std::shared_ptr<std::atomic<bool>> mic_muted_flag_;
  bool speaker_volume_available_ = false;
  int speaker_volume_ = 0;
  bool speaker_mute_available_ = false;
  bool speaker_muted_ = false;
  bool speaker_playout_enabled_ = true;  // 硬开关：false = StopPlayout
  int recording_sample_rate_ = 0;
  int playout_sample_rate_ = 0;
  bool stereo_recording_ = false;
  bool stereo_playout_ = false;
  // 音频设备热插拔。
  std::unique_ptr<webrtc_media::AudioDeviceMonitor> audio_device_monitor_;
  std::set<std::string> known_audio_device_ids_;
  bool audio_devices_baseline_initialized_ = false;
  std::set<std::string> known_audio_output_device_ids_;
  bool audio_output_devices_baseline_initialized_ = false;
  // 周期性音频统计。
  bool audio_stats_enabled_ = false;
  int audio_stats_interval_ms_ = 2000;

  bool signed_in_ = false;
  int my_id_ = -1;
  bool callback_on_signaling_thread_ = false;
  std::vector<PeerInfo> peers_;
  EngineObserver* engine_observer_ = nullptr;

  int peer_id_ = -1;            // 当前通话对端 id
  bool is_offerer_ = false;     // 本轮是主叫(true)还是被叫(false)
  bool is_connected_ = false;   // PC 已连通
  bool data_channel_open_ = false;
  bool ice_switch_in_progress_ = false;  // 正在切换 ICE 模式（重建中）
  bool reconnect_in_progress_ = false;   // 正在 ICE 重连（复用旧候选）
  bool renegotiating_ = false;            // 本轮 CreateOffer 是重建 reoffer 而非首次 call
  // 重协商进行中收到的 switch_ice：等当前协商完成后再执行，避免重建 PC
  // 与在途 offer/answer 冲突。
  std::optional<std::string> pending_switch_mode_;
  std::string last_received_message_;
};

#endif  // APPS_PEERCONNECTION_WEBRTC_CLIENT_WEBRTC_ENGINE_H_
