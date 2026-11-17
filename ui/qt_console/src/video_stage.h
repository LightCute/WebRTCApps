#ifndef QT_CONSOLE_VIDEO_STAGE_H_
#define QT_CONSOLE_VIDEO_STAGE_H_

#include <QImage>
#include <QWidget>

class QLabel;
class QPushButton;

// 视频占位：显示 remote/local SHM 段名，画面仍由 qt_shm_viewer 查看。
class VideoStage : public QWidget {
  Q_OBJECT

 public:
  explicit VideoStage(QWidget* parent = nullptr);

  void setRemoteChannel(const QString& shmName, bool ready);
  void clearRemote();
  void setLocalChannel(const QString& shmName, bool ready);
  void clearLocal();

  // 预留：后续接入 ShmVideoSource 后替换占位画面。
  void setFrame(const QImage& image);

 signals:
  void copyRequested(const QString& text);

 private:
  QLabel* remote_text_ = nullptr;
  QLabel* remote_name_ = nullptr;
  QPushButton* remote_copy_ = nullptr;
  QLabel* local_text_ = nullptr;
  QLabel* local_name_ = nullptr;
  QPushButton* local_copy_ = nullptr;
};

#endif  // QT_CONSOLE_VIDEO_STAGE_H_
