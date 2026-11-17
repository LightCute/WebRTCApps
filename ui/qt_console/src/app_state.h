#ifndef QT_CONSOLE_APP_STATE_H_
#define QT_CONSOLE_APP_STATE_H_

#include <QJsonObject>
#include <QObject>
#include <QString>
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
};

struct AudioDeviceInfo {
  QString id;
  QString name;
  bool available = true;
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

  // 通话
  bool inCall = false;
  int peerId = 0;
  QString pcState;
  bool dcOpen = false;

  // ICE
  QString iceMode;
  QString iceStun;
  QString iceTurn;

  // 视频
  bool videoEnabled = false;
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
  QVector<VideoDeviceInfo> videoDevices;
  QString videoDeviceId;
  QString remoteShm;
  QString localShm;
  bool remoteShmReady = false;
  bool localShmReady = false;

  // 音频
  bool audioEnabled = false;
  QString audioInId;
  QString audioOutId;
  QVector<AudioDeviceInfo> audioInDevices;
  QVector<AudioDeviceInfo> audioOutDevices;
  bool speakerEnabled = true;
  bool speakerMuted = false;
  int speakerVolume = 0;
  bool micMuted = false;
  bool aec = true;
  bool ns = true;
  bool agc = true;

  QString lastError;
};

// 事件归约出的唯一状态。面板只读它，不直接解析事件。
class AppState : public QObject {
  Q_OBJECT

 public:
  explicit AppState(QObject* parent = nullptr);

  const AppStateData& data() const { return data_; }
  void apply(const QJsonObject& event);
  QJsonObject snapshot() const;

 signals:
  void changed();

 private:
  AppStateData data_;
};

#endif  // QT_CONSOLE_APP_STATE_H_
