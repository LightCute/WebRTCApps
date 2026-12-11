#ifndef QT_CONSOLE_VIDEO_STAGE_H_
#define QT_CONSOLE_VIDEO_STAGE_H_

#include <QString>
#include <QWidget>

class QFrame;
class QLabel;
class QLineEdit;
class QPushButton;
class QTimer;
class SubtitleLabel;
class ShmVideoSource;
class DmaBufSource;
class VideoCanvas;

// 视频舞台：主画面铺满 + 另一路作为右下角 PiP，可一键交换主/副。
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
    int frameAgeMs = 0;      // SHM 写端到 UI 的年龄
    int e2eAgeMs = 0;        // ntp 采集到 UI 的端到端年龄
    int captureToRecvMs = 0; // 采集 -> 首包到达
    int jitterMs = 0;        // 末包 -> 解码开始（jitter buffer）
    int decodeMs = 0;        // 解码耗时
    int shmMs = 0;           // 解码完成 -> SHM 写入
    int pipelineMs = 0;      // 首包到达 -> UI
    int uiWaitMs = 0;        // SHM 写入 -> UI
    qulonglong frameId = 0;
    bool connected = true;  // 仅 DMA 源使用
  };

  explicit VideoStage(QWidget* parent = nullptr);
  ~VideoStage() override;

  void setRemoteChannel(const QString& shmName, bool ready,
                        const QString& dmaSocket = QString(),
                        const QString& mode = QString());
  void clearRemote();
  void setLocalChannel(const QString& shmName, bool ready,
                       const QString& dmaSocket = QString(),
                       const QString& mode = QString());
  void clearLocal();

  void setRemoteRenderEnabled(bool on);
  void setLocalRenderEnabled(bool on);
  bool remoteRenderEnabled() const { return remote_on_; }
  bool localRenderEnabled() const { return local_on_; }

  // 当前主画面通道：remote / local（单路可用时自动成为主画面）。
  QString mainChannel() const;
  void swapViews();

  ChannelStats remoteStats() const { return remote_stats_; }
  ChannelStats localStats() const { return local_stats_; }
  QString renderBackend() const {
    return gl_mode_ ? QStringLiteral("opengl") : QStringLiteral("software");
  }

  // 字幕：顶部=对端文本字幕；底部=对端 ASR 识别回显。30 秒自动隐藏。
  void ShowTextCaption(const QString& text);
  void ShowAsrCaption(const QString& text);
  void ClearCaptions();
  QString TextCaption() const { return caption_top_text_; }
  QString AsrCaption() const { return caption_bottom_text_; }

 signals:
  void copyRequested(const QString& text);
  void captionSubmitted(const QString& text);

 protected:
  void resizeEvent(QResizeEvent* event) override;

 private:
  bool EffectiveLocalIsMain() const;
  void ApplySources();
  void UpdateVisibility();
  void UpdateLayout();
  void UpdateOverlayText();
  void Tick();

  ShmVideoSource* remote_source_ = nullptr;
  ShmVideoSource* local_source_ = nullptr;
  DmaBufSource* local_dma_source_ = nullptr;
  DmaBufSource* remote_dma_source_ = nullptr;
  // 单画布：一个视频控件内部维护 local/remote 两个槽位（0/1/2 路自适应）。
  VideoCanvas* canvas_ = nullptr;
  QWidget* canvas_widget_ = nullptr;
  bool gl_mode_ = false;
  bool pip_enabled_ = true;  // WEBRTC_UI_DISABLE_PIP=1 可关闭 PiP（合成问题定位）
  bool has_last_main_ = false;
  bool last_local_main_ = false;
  QLabel* remote_placeholder_ = nullptr;
  QLabel* local_placeholder_ = nullptr;
  QFrame* pip_frame_ = nullptr;
  QLabel* pip_tag_ = nullptr;
  QLabel* status_label_ = nullptr;
  QWidget* controls_ = nullptr;
  QPushButton* swap_button_ = nullptr;
  QPushButton* copy_button_ = nullptr;
  QPushButton* caption_button_ = nullptr;
  QWidget* caption_bar_ = nullptr;
  QLineEdit* caption_edit_ = nullptr;
  SubtitleLabel* caption_top_ = nullptr;
  SubtitleLabel* caption_bottom_ = nullptr;
  QString caption_top_text_;
  QString caption_bottom_text_;
  int caption_top_gen_ = 0;
  int caption_bottom_gen_ = 0;
  QTimer* tick_timer_ = nullptr;

  QString remote_shm_;
  QString local_shm_;
  QString remote_active_shm_;
  QString local_active_shm_;
  QString local_dma_socket_;
  QString local_dma_active_socket_;  // 当前 DmaBufSource 正在连的 socket
  QString remote_dma_socket_;
  QString remote_dma_active_socket_;
  QString local_shm_name_;
  QString remote_shm_name_;
  QString local_mode_ = QStringLiteral("shm");
  bool remote_ready_ = false;
  bool local_ready_ = false;
  bool remote_on_ = true;
  bool local_on_ = true;
  bool local_is_main_ = false;
  ChannelStats remote_stats_;
  ChannelStats local_stats_;
  qint64 last_overlay_ms_ = 0;
  qint64 last_diag_ms_ = 0;
};

#endif  // QT_CONSOLE_VIDEO_STAGE_H_
