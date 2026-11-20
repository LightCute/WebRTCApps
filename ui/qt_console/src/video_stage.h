#ifndef QT_CONSOLE_VIDEO_STAGE_H_
#define QT_CONSOLE_VIDEO_STAGE_H_

#include <QString>
#include <QWidget>

class QLabel;
class QPushButton;
class QTimer;
class ShmVideoSource;
class VideoWidget;

// 视频舞台：remote 主画面 + local PiP，直接从后端 SHM 段读帧渲染。
// 两个通道各自可开关，默认开启；关闭时不读 SHM。
class VideoStage : public QWidget {
  Q_OBJECT

 public:
  struct ChannelStats {
    bool attached = false;
    int width = 0;
    int height = 0;
    double sourceFps = 0.0;
    double displayFps = 0.0;
    qulonglong skipped = 0;
    qulonglong drops = 0;
    qulonglong frames = 0;
    bool stale = false;
    int staleMs = 0;
  };

  explicit VideoStage(QWidget* parent = nullptr);

  void setRemoteChannel(const QString& shmName, bool ready);
  void clearRemote();
  void setLocalChannel(const QString& shmName, bool ready);
  void clearLocal();

  void setRemoteRenderEnabled(bool on);
  void setLocalRenderEnabled(bool on);
  bool remoteRenderEnabled() const { return remote_on_; }
  bool localRenderEnabled() const { return local_on_; }

  ChannelStats remoteStats() const { return remote_stats_; }
  ChannelStats localStats() const { return local_stats_; }

 signals:
  void copyRequested(const QString& text);

 private:
  void ApplySources();
  void UpdateVisibility();
  void Tick();

  ShmVideoSource* remote_source_ = nullptr;
  ShmVideoSource* local_source_ = nullptr;
  VideoWidget* remote_view_ = nullptr;
  VideoWidget* local_view_ = nullptr;
  QLabel* remote_placeholder_ = nullptr;
  QLabel* local_placeholder_ = nullptr;
  QLabel* remote_name_ = nullptr;
  QLabel* local_name_ = nullptr;
  QPushButton* remote_copy_ = nullptr;
  QPushButton* local_copy_ = nullptr;
  QTimer* tick_timer_ = nullptr;

  QString remote_shm_;
  QString local_shm_;
  QString remote_active_shm_;
  QString local_active_shm_;
  bool remote_ready_ = false;
  bool local_ready_ = false;
  bool remote_on_ = true;
  bool local_on_ = true;
  ChannelStats remote_stats_;
  ChannelStats local_stats_;
};

#endif  // QT_CONSOLE_VIDEO_STAGE_H_
