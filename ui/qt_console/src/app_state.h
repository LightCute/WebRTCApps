#ifndef QT_CONSOLE_APP_STATE_H_
#define QT_CONSOLE_APP_STATE_H_

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

struct PeerInfo {
  int id = 0;
  QString name;
  QString state;
};

struct VideoDeviceInfo {
  QString id;
  QString name;
  bool synthetic = false;
  int defaultWidth = 0;
  int defaultHeight = 0;
  int defaultFps = 0;
};

struct SdpInfo {
  QString type;
  QString sdp;
  qint64 atMs = 0;
};

struct CandidateInfo {
  QString candidate;
  QString mid;
  int index = 0;
  qint64 atMs = 0;
};

struct AudioDeviceInfo {
  QString id;
  QString name;
  bool available = true;
  QString availability = QStringLiteral("unknown");  // yes/no/unknown
  int hardwareSampleRate = 0;
  int hardwareChannels = 0;
  bool isDefault = false;
};

struct VideoCapabilityEntry {
  QString format;
  int width = 0;
  int height = 0;
  int fps = 0;
  bool selectable = false;
};

// 一次性 get_stats 的结构化快照（按方向拆分）。
struct SnapshotVideoInbound {
  bool present = false;
  QString codec;
  int width = 0;
  int height = 0;
  int fps = 0;
  int framesDecoded = 0;
  int framesDropped = 0;
  int packetsReceived = 0;
  qint64 bytesReceived = 0;
  int packetsLost = 0;
  double jitterMs = 0;
};

struct SnapshotVideoOutbound {
  bool present = false;
  QString codec;
  int packetsSent = 0;
  qint64 bytesSent = 0;
  double targetBitrateBps = 0;
  int framesEncoded = 0;
  int fps = 0;
  QString qualityLimitation;
};

struct SnapshotAudioInbound {
  bool present = false;
  QString codec;
  int packetsReceived = 0;
  qint64 bytesReceived = 0;
  int packetsLost = 0;
  double jitterMs = 0;
  double audioLevel = 0;
};

struct SnapshotAudioOutbound {
  bool present = false;
  QString codec;
  int packetsSent = 0;
  qint64 bytesSent = 0;
  double targetBitrateBps = 0;
};

struct SnapshotRemoteInbound {
  bool present = false;
  double rttMs = 0;
  double fractionLost = 0;
  double jitterMs = 0;
};

struct RenderInfo {
  bool present = false;
  QString name;
  QString format;
  int width = 0;
  int height = 0;
  int slotSize = 0;
  int slotCount = 0;
  bool ready = false;
  QString mode = QStringLiteral("shm");
  QString dmaSocket;
};

struct VideoProfileOption {
  int width = 0;
  int height = 0;
  int fps = 0;
};

struct VideoStatsData {
  int width = 0;
  int height = 0;
  int fps = 0;
  int targetBitrateBps = 0;
  int bytesSent = 0;
  int packetsSent = 0;
  int packetsLost = 0;
  int jitterMs = 0;
  int rttMs = 0;
  int availableOutgoingBps = 0;
  QString qualityLimitation;
  int framesEncoded = 0;
  int keyFramesEncoded = 0;
  int pliCount = 0;
  int nackCount = 0;
};

struct MessageEntry {
  QString kind;  // dc / signal
  int from = 0;
  QString text;
  qint64 atMs = 0;
};

struct AudioStatsData {
  bool enabled = false;
  bool inCall = false;
  QString recvCodec;
  QString sendCodec;
  int recvPackets = 0;
  int recvBytes = 0;
  int recvLost = 0;
  int recvJitterMs = 0;
  double recvLevel = 0;
  int sendPackets = 0;
  int sendBytes = 0;
  int sendTargetBitrate = 0;
  int remoteRttMs = 0;
  double remoteFractionLost = 0;
  double residualEchoLikelihood = 0;
  double echoReturnLossDb = 0;
  double apmDelayMedianMs = 0;
  int playoutUnderruns = 0;
  int playoutDelayMs = 0;
  bool playoutPlaying = false;
  QString playoutDevice;
};

// 最近一次命令/错误的结果，供 UI 黑盒统一断言“某个控件是否成功”。
struct ActionInfo {
  QString command;
  bool ok = true;
  QString code;
  QString channel;
  qint64 atMs = 0;
};

// ===== 机器人串口控制（PC 键盘 → 板卡串口）=====
struct RobotInfo {
  bool enabled = false;
  int speedPercent = 30;
  QStringList keys;
  int lastSeq = 0;
  int sent = 0;
  int ack = 0;
  bool acked = false;
  bool serialOpen = false;
  QString serialPath;
  QString serialError;
  QString lastError;
};

// ===== 远端设备控制（PC controller / 板卡 agent）=====
struct RemoteDeviceInfo {
  QString id;
  QString name;
  bool synthetic = false;
  int width = 0;
  int height = 0;
  int fps = 0;
};

struct RemoteAudioDevice {
  QString id;
  QString name;
  QString availability = QStringLiteral("unknown");
  int hardwareSampleRate = 0;
  int hardwareChannels = 0;
  bool isDefault = false;
};

struct RemoteStatusInfo {
  bool videoEnabled = false;
  QString videoDeviceId;
  QString videoDeviceName;
  int width = 0;
  int height = 0;
  int fps = 0;
  bool audioEnabled = false;
  QString audioInId;
  QString audioInName;
  QString audioOutId;
  QString audioOutName;
  int bitrateKbps = 0;
  int encodeFps = 0;
  QString degradation;
  int speakerVolume = 0;
  bool speakerMuted = false;
  bool micMuted = false;
  bool speakerEnabled = true;
  bool aec = true;
  bool ns = true;
  bool agc = true;
};

struct RemoteInfo {
  bool supportedKnown = false;
  bool supported = false;
  // 对端允许开关（hello 回执里的 allowed）。
  bool permitted = true;
  bool present = false;
  QString reason;
  RemoteStatusInfo status;
  QVector<RemoteDeviceInfo> videoDevices;
  QHash<QString, QVector<VideoProfileOption>> capsById;
  QVector<VideoProfileOption> profiles;
  QString profilesDeviceId;
  QVector<RemoteAudioDevice> audioIn;
  QVector<RemoteAudioDevice> audioOut;
  bool lastOk = true;
  QString lastCmd;
  QString lastCode;
  QString lastMsg;
  // 本机 agent 状态（板卡）。
  bool agentEnabled = false;
  bool agentAllowed = true;
};

struct AppStateData {
  // 连接 / 信令
  bool socketConnected = false;
  bool jsonSupported = false;
  // 首次 peer_connection_status 已到达（用于给“注册”按钮放行）。
  bool statusReceived = false;
  bool signedIn = false;
  int myId = 0;
  QString server;
  QString name;
  QVector<PeerInfo> roster;
  // UI 与后端 IPC 的链路状态：connected / syncing / retrying / disconnected。
  QString backendLink = QStringLiteral("disconnected");
  int reconnectAttempt = 0;
  int reconnectInMs = 0;
  // ipc.connected 上报的后端命令清单（诊断页接口自检）。
  QStringList availableCommands;
  // 各域一次性参数的最近更新时间（毫秒）。
  qint64 connectionParamsAtMs = 0;
  qint64 videoParamsAtMs = 0;
  qint64 audioParamsAtMs = 0;
  SdpInfo lastLocalSdp;
  SdpInfo lastRemoteSdp;
  QVector<CandidateInfo> recentLocalCandidates;
  QVector<CandidateInfo> recentRemoteCandidates;

  // 通话
  bool inCall = false;
  int peerId = 0;
  QString pcState;
  bool dcOpen = false;
  // IPC 断开时保留最后已知通话，但标记“状态未知”。
  bool callUnknown = false;

  // ICE
  QString iceMode;
  QString iceStun;
  QString iceTurn;
  QString iceTurnUser;

  // 视频
  bool videoEnabled = false;
  QString videoDeviceName;
  bool videoDeviceSynthetic = false;
  int captureWidth = 0;
  int captureHeight = 0;
  int captureFps = 0;
  QString captureFormat;
  int encodeWidth = 0;
  int encodeHeight = 0;
  int encodeFps = 0;
  int bitrateKbps = 0;
  QString degradation;
  // 周期统计只用于展示，不能回写可编辑参数。
  int actualBitrateBps = 0;
  int actualFps = 0;
  VideoStatsData videoStats;
  int videoStatsSeq = 0;
  QVector<VideoDeviceInfo> videoDevices;
  QString videoDeviceId;
  QString capabilitiesDeviceId;
  QVector<VideoProfileOption> videoProfiles;
  QVector<VideoCapabilityEntry> capabilities;
  RenderInfo remoteRender;
  RenderInfo localRender;
  QString keyframeResult;
  QString remoteShm;
  QString localShm;
  bool remoteShmReady = false;
  bool localShmReady = false;

  // 音频
  bool audioEnabled = false;
  QString audioInId;
  QString audioInName;
  QString audioOutId;
  QString audioOutName;
  // 平台 ADM 是否可用；false 表示回退 dummy、无真实采集。
  bool hasDeviceModule = true;
  QVector<AudioDeviceInfo> audioInDevices;
  QVector<AudioDeviceInfo> audioOutDevices;
  bool speakerEnabled = true;
  bool speakerMuted = false;
  int speakerVolume = 0;
  bool speakerVolumeAvailable = true;
  bool speakerMuteAvailable = true;
  bool micMuted = false;
  int recordingSampleRate = 0;
  int playoutSampleRate = 0;
  bool stereoRecording = false;
  bool stereoPlayout = false;
  bool aec = true;
  bool ns = true;
  bool agc = true;
  AudioStatsData audioStats;
  int audioStatsSeq = 0;

  // 诊断用原始快照。
  QJsonObject connStats;
  QJsonObject audioConfigJson;
  QJsonObject capabilitiesJson;

  // get_stats 的一次性结构化快照。
  bool hasStatsSnapshot = false;
  qint64 statsSnapshotAtMs = 0;
  SnapshotVideoInbound videoInbound;
  SnapshotVideoOutbound videoOutbound;
  SnapshotAudioInbound audioInbound;
  SnapshotAudioOutbound audioOutbound;
  SnapshotRemoteInbound videoRemote;
  SnapshotRemoteInbound audioRemote;

  // 收到消息（DC/信令）；发出的消息在命令日志里。
  QVector<MessageEntry> recentMessages;
  MessageEntry lastInbound;

  QString lastError;
  ActionInfo lastAction;
  QVector<ActionInfo> recentActions;  // 最近 20 条，供黑盒回溯

  RemoteInfo remote;
  RobotInfo robot;
};

// 事件归约出的唯一状态。面板只读它，不直接解析事件。
class AppState : public QObject {
  Q_OBJECT

 public:
  explicit AppState(QObject* parent = nullptr);

  const AppStateData& data() const { return data_; }
  void apply(const QJsonObject& event);
  QJsonObject snapshot() const;
  // 主叫方发出 call 后先乐观记录对端；失败回执会清掉。
  void setOutgoingCallPeer(int peer_id);
  // 后端 IPC 链路状态（由 MainWindow 维护），同时驱动连接页状态条。
  void setBackendLink(const QString& link, int attempt = 0, int in_ms = 0);
  // 本机是否启用远端控制 agent（决定诊断页是否显示允许开关）。
  void setRemoteAgentEnabled(bool enabled);

 signals:
  void changed();

 private:
  AppStateData data_;
  // 主叫已发出 call、尚未收到 local_sdp（或失败回执）的窗口。
  bool call_pending_ = false;
};

#endif  // QT_CONSOLE_APP_STATE_H_
