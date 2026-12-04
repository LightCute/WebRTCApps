#ifndef APPS_PEERCONNECTION_WEBRTC_CLIENT_ENGINE_OBSERVER_H_
#define APPS_PEERCONNECTION_WEBRTC_CLIENT_ENGINE_OBSERVER_H_

#include <cstdint>
#include <string>
#include <vector>

#include "api/data_channel_interface.h"
#include "api/peer_connection_interface.h"
#include "media/audio_device.h"
#include "media/audio_processing.h"
#include "media/video_device.h"
#include "signaling/ws_signaling_client.h"

// 引擎采集的运行时状态快照：DataChannel 同步信息 + PeerConnection GetStats。
// 「采集不到」时字段为空/0（空 state 或全 0 表示对应对象尚未建立）。
struct EngineStats {
  // ===== DataChannel 信息（来自 DataChannelInterface 的同步 getter）=====
  struct DataChannelInfo {
    std::string state;  // 通道状态：connecting(连接中)/open(可用)/closing(关闭中)/closed(已关闭)
    std::string label;  // 通道标签（本客户端创建时固定为 "chat"）
    std::string protocol;  // 子协议名（DataChannelInit.protocol，默认空）
    bool reliable = false;  // 是否可靠传输（SCTP 带重传，默认 true）
    bool ordered = false;   // 是否保证有序交付（默认 true）
    int id = -1;            // SCTP 流 id（-1 表示带内协商中，尚未确定）
    uint32_t messages_sent = 0;      // 已发送的应用层消息条数
    uint64_t bytes_sent = 0;         // 已发送的应用层字节数（不含 SCTP/DTLS 头）
    uint32_t messages_received = 0;  // 已接收的应用层消息条数
    uint64_t bytes_received = 0;     // 已接收的应用层字节数
    uint64_t buffered_amount = 0;    // 已排队但还没发完的字节数（SCTP 发送队列积压，拥塞指标：持续增长说明发送快于链路消化）
  };

  // ===== 传输层信息（来自 GetStats 的 RTCTransportStats：SCTP/DTLS/ICE 总账）=====
  struct TransportInfo {
    uint64_t bytes_sent = 0;      // 传输层已发字节（含 SCTP 封装 + DTLS 加密头，故 > data_channel.bytes_sent）
    uint64_t packets_sent = 0;    // 传输层已发包数
    uint64_t bytes_received = 0;  // 传输层已收字节
    uint64_t packets_received = 0;  // 传输层已收包数
    std::string dtls_state;       // DTLS 握手状态：new/connecting/connected/closed/failed
    std::string ice_state;        // ICE 状态：new/checking/connected/completed/disconnected/failed/closed
    std::string ice_role;         // ICE 角色：controlling(主动方)/controlled(被动方)
    std::string selected_candidate_pair_id;  // 当前选中候选对的 id（关联 candidate_pair）
  };

  // ===== 单个 ICE 候选地址（本端/对端的网络端点，来自 RTCIceCandidateStats）=====
  struct CandidateInfo {
    std::string ip;             // 该候选的 IP 地址
    int port = 0;               // 该候选的端口号
    std::string protocol;       // 传输协议：udp / tcp
    std::string candidate_type; // 候选类型：host(直连本机地址) / srflx(STUN 反射地址) / relay(TURN 中继地址) / prflx(对端反射地址)
    bool selected = false;      // 是否被选中作为实际传输路径（对应 candidate_pair 的 local/remote）
  };

  // ===== 候选对信息（来自 GetStats 的 RTCIceCandidatePairStats：实际承载数据的那条网络路径）=====
  struct CandidatePairInfo {
    std::string state;          // 候选对状态：frozen/waiting/in-progress/succeeded/failed
    bool nominated = false;     // 是否被提名（即被选中用于实际传输）
    bool writable = false;      // 是否可写（连通性检查通过、当前能发包）
    uint64_t packets_sent = 0;      // 该路径已发包数
    uint64_t packets_received = 0;  // 该路径已收包数
    uint64_t bytes_sent = 0;        // 该路径已发字节
    uint64_t bytes_received = 0;    // 该路径已收字节
    double current_round_trip_time = 0.0;  // 当前 RTT（秒）——通信延迟的核心指标；刚建立时可能为 0，需一次测量后才有值
    double total_round_trip_time = 0.0;    // 累计 RTT 总和（秒）
    double available_outgoing_bitrate = 0.0;  // 可用上行带宽估计（bps）；仅当有音视频 RTP track 时非 0，纯 DataChannel 恒为 0
    double available_incoming_bitrate = 0.0;  // 可用下行带宽估计（bps）；同上
    CandidateInfo local_candidate;   // 本端地址（ip/port/protocol/type）
    CandidateInfo remote_candidate;  // 对端地址（ip/port/protocol/type）
  };

  // ===== 音视频 RTP 流统计（字段预留：当前无音视频 track，恒为空/0；接入音视频后由 StatsCollector 填充）=====

  // 本端「接收」的一路媒体流（来自 GetStats 的 RTCInboundRtpStreamStats）。
  struct InboundRtpInfo {
    std::string kind;    // 媒体类型：audio / video
    std::string codec;   // 编解码器（由 codec_id 解析成 mime_type，如 video/VP8、audio/opus）
    uint32_t ssrc = 0;   // RTP 同步源标识
    uint32_t packets_received = 0;  // 已接收 RTP 包数
    uint64_t bytes_received = 0;    // 已接收字节数
    int32_t packets_lost = 0;       // 累计丢包数（RFC 3550，可为负表示重复/乱序修正）
    double jitter = 0.0;            // 抖动（秒）——音频卡顿/爆音的核心指标
    double frames_per_second = 0.0; // 视频帧率（仅视频）
    uint32_t frame_width = 0;       // 视频宽度（仅视频）
    uint32_t frame_height = 0;      // 视频高度（仅视频）
    uint32_t frames_decoded = 0;    // 已解码帧数（仅视频）
    uint32_t frames_dropped = 0;    // 已丢弃帧数（解码端扛不住的信号，仅视频）
    double audio_level = 0.0;       // 接收音频电平（仅音频）
    // 传输/抖动/解码诊断（仅视频；累计值，测试侧做差分）。
    uint32_t frames_received = 0;         // 已收完整帧数
    uint32_t key_frames_decoded = 0;      // 已解码关键帧数
    double jitter_buffer_delay_ms = 0.0;  // 累计 jitter buffer 停留时间
    uint64_t jitter_buffer_emitted_count = 0;  // jitter buffer 输出帧数
    double total_decode_time_ms = 0.0;    // 累计解码耗时
    double total_processing_delay_ms = 0.0;  // 累计处理延迟（含 jitter buffer）
    uint32_t freeze_count = 0;            // 播放冻结次数
    double total_freezes_duration_ms = 0.0;
    uint32_t nack_count = 0;              // 本端发出的 NACK 数
    uint32_t pli_count = 0;               // 本端发出的 PLI 数
    uint32_t fir_count = 0;               // 本端发出的 FIR 数
    uint64_t retransmitted_packets_received = 0;  // 收到的 RTX 包数
    uint64_t jitter_buffer_flushes = 0;
    uint64_t packets_discarded = 0;
    std::string decoder_implementation;
  };

  // 本端「发送」的一路媒体流（来自 RTCInboundRtpStreamStats）。
  struct OutboundRtpInfo {
    std::string kind;    // 媒体类型：audio / video
    std::string codec;   // 编解码器（mime_type）
    uint32_t ssrc = 0;   // RTP 同步源标识
    uint32_t packets_sent = 0;      // 已发送 RTP 包数
    uint64_t bytes_sent = 0;        // 已发送字节数
    double target_bitrate = 0.0;    // 目标码率（bps，视频编码目标）
    uint32_t frames_encoded = 0;    // 已编码帧数（仅视频）
    double frames_per_second = 0.0; // 编码帧率（仅视频）
    uint32_t frame_width = 0;       // 发送视频宽度（仅视频）
    uint32_t frame_height = 0;      // 发送视频高度（仅视频）
    std::string quality_limitation_reason;  // 视频质量受限原因：none/cpu/bandwidth/other（空=不适用）
    // 发送/重传诊断（仅视频；累计值）。
    uint32_t frames_sent = 0;
    double total_encode_time_ms = 0.0;
    double total_packet_send_delay_ms = 0.0;
    uint64_t retransmitted_packets_sent = 0;
    uint32_t fir_count = 0;
    uint32_t pli_count = 0;
  };

  // 对端「报告回来」的接收质量（来自 RTCRemoteInboundRtpStreamStats：我们发的流在对方那边的表现）。
  struct RemoteInboundRtpInfo {
    std::string kind;    // 媒体类型：audio / video
    uint32_t ssrc = 0;   // RTP 同步源标识
    double round_trip_time = 0.0;   // RTP 层 RTT（秒）
    double fraction_lost = 0.0;     // 丢包率（0~1，如 0.03 表示 3%）
    double jitter = 0.0;            // 抖动（秒）
  };

  DataChannelInfo data_channel;        // 数据通道快照
  TransportInfo transport;             // 传输层快照
  CandidatePairInfo candidate_pair;    // 活跃候选对（RTT + 两端地址）
  std::vector<CandidateInfo> local_candidates;   // 全部本端候选（selected 标记被选中者）
  std::vector<CandidateInfo> remote_candidates;  // 全部对端候选（selected 标记被选中者）
  std::vector<InboundRtpInfo> inbound_rtp;          // 接收的媒体流（0~N 路，音频/视频各一路）
  std::vector<OutboundRtpInfo> outbound_rtp;        // 发送的媒体流（0~N 路）
  std::vector<RemoteInboundRtpInfo> remote_inbound_rtp;  // 对端反馈（每路发送流对应一条）
  uint32_t data_channels_opened = 0;   // 累计打开过的 DataChannel 数量
  uint32_t data_channels_closed = 0;   // 累计关闭过的 DataChannel 数量
};

// 视频实时统计（set_video_stats 开启后周期上报）。
struct VideoStats {
  int width = 0;                        // 实际发送分辨率
  int height = 0;
  double fps = 0.0;                     // 实际编码帧率
  double target_bitrate = 0.0;          // 目标码率（bps）
  uint64_t bytes_sent = 0;              // 已发字节
  uint32_t packets_sent = 0;            // 已发包数
  int32_t packets_lost = 0;             // 对端报告回来的丢包数
  double jitter_ms = 0.0;               // 对端报告的抖动
  double rtt_ms = 0.0;                  // 当前候选对 RTT
  double available_outgoing_bitrate = 0.0;  // 带宽估计
  std::string quality_limitation;       // none / cpu / bandwidth / other
  uint32_t frames_encoded = 0;          // 已编码帧数
  uint32_t key_frames_encoded = 0;      // 已编码关键帧数
  uint32_t pli_count = 0;               // 对端请求关键帧次数（PLI）
  uint32_t nack_count = 0;              // 对端 NACK 次数

  // 接收侧（远端视频）诊断；累计值，测试脚本按周期差分。
  int recv_width = 0;
  int recv_height = 0;
  double recv_fps = 0.0;
  double recv_jitter_ms = 0.0;
  double recv_jitter_buffer_delay_ms = 0.0;
  uint64_t recv_jitter_buffer_emitted_count = 0;
  double recv_total_decode_time_ms = 0.0;
  double recv_total_processing_delay_ms = 0.0;
  uint32_t recv_frames_decoded = 0;
  uint32_t recv_frames_dropped = 0;
  uint32_t recv_freeze_count = 0;
  uint32_t recv_nack_count = 0;
  uint32_t recv_pli_count = 0;
  uint64_t recv_retransmitted_packets = 0;
};

// 视频完整状态快照（get_video_status / 设备或档位变化后回显）。
struct VideoState {
  bool enabled = false;              // 本端视频轨是否开启
  std::string device_id;             // 当前设备 id（空 = 未选择）
  std::string device_name;           // 设备名
  bool device_synthetic = false;     // 是否合成设备
  int capture_width = 0;             // 采集档位（请求值）
  int capture_height = 0;
  int capture_fps = 0;
  std::string capture_format;        // 实际生效的像素格式（MJPG/YUYV/I420）
  bool in_call = false;              // 是否在通话中（有 PC）
  // 编码参数（SetParameters 动态设置）
  int encode_width = 0;
  int encode_height = 0;
  int encode_fps = 0;
  int encode_bitrate_kbps = 0;       // 0 = 不设上限
  std::string encode_degradation;    // maintain_resolution / maintain_framerate / balanced
  // 传输层实验参数（-1 = 未设置/默认）。
  int pc_bitrate_min_kbps = -1;
  int pc_bitrate_start_kbps = -1;
  int pc_bitrate_max_kbps = -1;
  int jitter_min_delay_ms = -1;
};

// 音频完整状态快照（get_audio_status 回显 / 开关后推送）。
struct AudioStateSnapshot {
  bool enabled = false;       // 本端音频轨是否开启
  std::string device_id;      // 选中的录音设备名（空 = 系统默认）
  std::string device_name;    // 同 device_id（Pulse source 名）
  bool in_call = false;       // 是否在通话中（有 PC）
  bool aec = false;           // 回声消除
  bool ns = true;             // 降噪
  bool agc = true;            // 自动增益
  bool has_device_module = false;  // false = 平台 ADM 不可用，已回退 dummy
  std::string output_device_id;    // 播放设备（空/"default"=系统默认）
  std::string output_device_name;
  bool speaker_enabled = true;     // 硬开关：false = StopPlayout
  bool speaker_muted = false;      // 软静音：playout 继续
};

// 周期性音频统计（set_audio_stats 开启后上报）。
struct AudioStats {
  bool enabled = false;
  bool in_call = false;
  // 接收（本端收到的对端音频）
  std::string recv_codec;
  uint32_t packets_received = 0;
  uint64_t bytes_received = 0;
  int32_t packets_lost = 0;
  double jitter_ms = 0.0;
  double audio_level = 0.0;
  // 发送（本端发出的音频）
  std::string send_codec;
  uint32_t packets_sent = 0;
  uint64_t bytes_sent = 0;
  double target_bitrate = 0.0;
  // 对端反馈
  double rtt_ms = 0.0;
  double fraction_lost = 0.0;
  // APM 回声诊断
  double residual_echo_likelihood = 0.0;
  double echo_return_loss = 0.0;
  double delay_median_ms = 0.0;
  // 播放（ADM playout）
  int32_t playout_underruns = 0;
  int playout_delay_ms = 0;
  bool playout_playing = false;  // ADM 硬开关状态
  std::string output_device;     // 空/default = 系统默认
};

// 远端视频 SHM 渲染信息（video_render 事件）。
struct VideoRenderInfo {
  std::string channel = "remote";
  std::string name;         // POSIX shm 名（带前导 '/'）
  std::string format = "I420";
  uint32_t width = 0;       // 首帧前为 0
  uint32_t height = 0;
  uint32_t slot_size = 0;
  uint32_t slots = 0;
  bool ready = false;       // 已收到首帧
  std::string mode = "shm"; // "dmabuf" | "shm"
  std::string dma_socket;   // local helper DMA socket (dmabuf only)
};

// 音频完整配置快照（get_audio_config / set_audio_config 回显）。
struct AudioConfigSnapshot {
  webrtc::AudioProcessing::Config processing;      // APM 全量配置（pipeline 除外）
  webrtc_media::AudioSourceOptions source;         // AudioOptions（下次建音轨生效）
  std::vector<std::string> pending_source;         // 尚未生效的 source key
  std::string device_id;                           // 选中的录音设备（空=系统默认）
  std::string device_name;
  bool in_call = false;
  bool has_device_module = false;
  bool mic_muted = false;                          // 软件静音（RTP 继续，采样清零）
  bool speaker_volume_available = false;
  int speaker_volume = 0;                          // 0..100
  bool speaker_mute_available = false;
  bool speaker_muted = false;
  bool speaker_enabled = true;                     // 硬开关（false=StopPlayout）
  int recording_sample_rate = 0;                   // ADM 实际录音采样率
  int playout_sample_rate = 0;
  bool stereo_recording = false;
  bool stereo_playout = false;
};

// 引擎对外事件接口：上层（IPC/UI）实现，接收信令、SDP/ICE、PeerConnection、
// DataChannel 的状态与消息。所有回调在引擎的 signaling 线程同步触发。
struct EngineObserver {
  virtual ~EngineObserver() = default;

  // signal_client
  virtual void OnSignalSignedIn(int my_id) = 0;
  virtual void OnSignalDisconnected() = 0;
  virtual void OnSignalRoster(const std::vector<PeerInfo>& peers) = 0;
  virtual void OnSignalCall(int from) = 0;
  virtual void OnSignalMessage(int from, const std::string& text) = 0;
  virtual void OnCallEnded(int from) = 0;
  // 信令层错误：信令服务器返回（peer_offline/peer_busy/name_taken）或连接失败，对应 signal_client.error。
  virtual void OnSignalError(const std::string& code, const std::string& msg) = 0;
  // 引擎内部异步失败：factory/PC/DC/SDP/SetLocal/SetRemote 操作失败，对应 engine.error。
  virtual void OnEngineError(const std::string& code, const std::string& msg) = 0;

  // SDP / ICE（透明信令）
  virtual void OnLocalSdp(const std::string& type, const std::string& sdp) = 0;
  virtual void OnRemoteSdp(const std::string& type, const std::string& sdp) = 0;
  virtual void OnLocalCandidate(const std::string& candidate,
                                const std::string& sdp_mid,
                                int sdp_mline_index) = 0;
  virtual void OnRemoteCandidate(const std::string& candidate,
                                 const std::string& sdp_mid,
                                 int sdp_mline_index) = 0;

  // peer_connection
  virtual void OnPeerConnectionStateChange(
      webrtc::PeerConnectionInterface::PeerConnectionState state) = 0;

  // data_channel
  virtual void OnDataChannelStateChange(
      webrtc::DataChannelInterface::DataState state) = 0;
  virtual void OnDataChannelMessage(const std::string& message) = 0;

  // 运行时状态快照（get_stats 命令触发）。
  virtual void OnStats(const EngineStats& stats) = 0;

  // ICE 模式切换相关（默认空实现，避免破坏既有 observer）。
  // 对端发来 switch_ice 请求（本端是被动方，需重建 PC 但 mode 不变）。
  virtual void OnSignalSwitchIce(int from) {}
  // 对端发来 reconnect 请求（本端是被动方，offerer 需发起 ICE 重启）。
  virtual void OnSignalReconnect(int from) {}
  // 模式切换结果（success=true 表示已用新模式重新连通）。
  virtual void OnIceSwitched(bool success) {}
  // ICE 重连结果（success=true 表示复用旧候选重新连通）。
  virtual void OnReconnected(bool success) {}

  // 视频
  // 本端视频开关状态变化（true=已开，false=已关）。
  virtual void OnVideoStateChanged(bool enabled) {}
  // 视频操作完成/失败（video_on/off 及参数设置的 result：success/failed；enabled=当前视频轨状态）。
  virtual void OnVideoSwitched(bool enabled, bool success) {}
  // 完整视频状态（当前设备 + 采集档位 + 生效格式 + 开关状态 + 编码参数）。
  virtual void OnVideoState(const VideoState& state) {}
  // 周期性视频统计（set_video_stats on 后按 interval 推送）。
  virtual void OnVideoStats(const VideoStats& stats) {}
  // 强制关键帧结果（request_keyframe 触发）。
  virtual void OnKeyFrameRequested(bool success) {}
  // 设备列表（get_video_devices 触发）。
  virtual void OnVideoDevices(
      const std::vector<webrtc_media::VideoDeviceInfo>& devices,
      const std::string& current_id) {}
  // 设备切换结果（set_video_device 触发；failed 时仍保留原设备）。
  virtual void OnVideoDeviceChanged(const std::string& id,
                                    const std::string& name, bool success) {}
  // 设备采集能力（get_video_device_capabilities 触发）。
  virtual void OnVideoDeviceCapabilities(
      const std::string& id,
      const std::vector<webrtc_media::VideoFormatCapability>& formats) {}
  // 采集档位设置结果（set_video_profile 触发）。
  virtual void OnVideoProfile(int width, int height, int fps, bool success) {}
  // 热插拔：设备集合变化（reason: device_added / device_removed）。
  virtual void OnVideoDevicesChanged(
      const std::vector<webrtc_media::VideoDeviceInfo>& devices,
      const std::string& current_id, const std::string& reason) {}
  // 当前正在使用的设备被拔出（视频通道已被关闭）。
  virtual void OnVideoDeviceLost(const std::string& id) {}
  // 收到远端视频轨（远端开始发视频）。
  virtual void OnRemoteVideoStarted() {}
  // 远端视频轨移除（远端停止发视频）。
  virtual void OnRemoteVideoStopped() {}

  // 音频（第一期：采集上行 + 设备选择 + 音频处理开关）
  // 本端音频开关状态变化（true=已开，false=已关）。
  virtual void OnAudioStateChanged(bool enabled) {}
  // 音频操作完成/失败（audio_on/off 的 result）。
  virtual void OnAudioSwitched(bool enabled, bool success) {}
  // 完整音频状态（get_audio_status 触发）。
  virtual void OnAudioStatus(const AudioStateSnapshot& state) {}
  // 录音设备列表（get_audio_devices 触发）。
  virtual void OnAudioDevices(
      const std::vector<webrtc_media::AudioDeviceInfo>& devices,
      const std::string& current) {}
  // 录音设备切换结果（set_audio_device 触发）。
  virtual void OnAudioDeviceChanged(const std::string& id,
                                    const std::string& name, bool success) {}
  // 播放设备列表（get_audio_output_devices 触发）。
  virtual void OnAudioOutputDevices(
      const std::vector<webrtc_media::AudioDeviceInfo>& devices,
      const std::string& current) {}
  // 播放设备切换结果（set_audio_output_device 触发）。
  virtual void OnAudioOutputDeviceChanged(const std::string& id,
                                          const std::string& name,
                                          bool success) {}
  // 播放设备集合变化（热插拔；reason: device_added/device_removed）。
  virtual void OnAudioOutputDevicesChanged(
      const std::vector<webrtc_media::AudioDeviceInfo>& devices,
      const std::string& current, const std::string& reason) {}
  // 当前播放设备消失（随后会回退 default）。
  virtual void OnAudioOutputDeviceLost(const std::string& id) {}
  // 扬声器状态：enabled=硬开关（playout），muted=软静音。
  virtual void OnSpeakerState(bool enabled, bool muted, bool success) {}
  // 热插拔：设备集合变化（reason: device_added / device_removed）。
  virtual void OnAudioDevicesChanged(
      const std::vector<webrtc_media::AudioDeviceInfo>& devices,
      const std::string& current, const std::string& reason) {}
  // 当前正在使用的录音设备被拔出（音频通道已关闭）。
  virtual void OnAudioDeviceLost(const std::string& id) {}
  // 音频处理开关变化（set_audio_processing 触发）。
  virtual void OnAudioProcessingChanged(
      const webrtc_media::AudioProcessingState& state) {}
  // 完整音频配置（get_audio_config / set_audio_config 触发）。
  virtual void OnAudioConfig(const AudioConfigSnapshot& config) {}
  // 周期性音频统计（set_audio_stats on 后按 interval 推送）。
  virtual void OnAudioStats(const AudioStats& stats) {}
  // 收到远端音频轨 / 远端停止发音频。
  virtual void OnRemoteAudioStarted() {}
  virtual void OnRemoteAudioStopped() {}

  // SHM 视频渲染（remote/local 通道）
  // 远端视频渲染信息（首帧后 / get_video_render）。
  virtual void OnVideoRender(const VideoRenderInfo& info) {}
  // 视频轨移除/停止采集，SHM 写入停止（段保留）。channel = remote/local。
  virtual void OnVideoRenderStopped(const std::string& channel) {}
};

#endif  // APPS_PEERCONNECTION_WEBRTC_CLIENT_ENGINE_OBSERVER_H_
