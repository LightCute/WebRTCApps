#include <QtTest>

#include <fcntl.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstring>
#include <string>

#include "media/shm_video_common.h"
#include "video_stage.h"
#include "video_widget.h"

namespace {

// 测试用 SHM 写端：创建一个符合 ABI v2 的段并按需发布 I420 帧。
class ShmWriter {
 public:
  ~ShmWriter() { Cleanup(); }

  bool Create(const QString& name, int width, int height) {
    name_ = name.toStdString();
    if (name_.empty() || name_[0] != '/') name_ = "/" + name_;
    shm_unlink(name_.c_str());
    fd_ = shm_open(name_.c_str(), O_CREAT | O_RDWR, 0600);
    if (fd_ < 0) return false;
    const size_t size =
        sizeof(webrtc_media::ShmControl) +
        webrtc_media::kShmSlots * webrtc_media::ShmSlotStride(
                                       webrtc_media::kShmSlotDataBytes);
    if (ftruncate(fd_, static_cast<off_t>(size)) != 0) return false;
    base_ = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, 0);
    if (base_ == MAP_FAILED) {
      base_ = nullptr;
      return false;
    }
    std::memset(base_, 0, size);
    control_ = static_cast<webrtc_media::ShmControl*>(base_);
    control_->magic = webrtc_media::kShmMagic;
    control_->version = webrtc_media::kShmVersion;
    control_->control_size = sizeof(webrtc_media::ShmControl);
    control_->slot_data_bytes = webrtc_media::kShmSlotDataBytes;
    control_->slot_count = webrtc_media::kShmSlots;
    control_->slot_header_size = sizeof(webrtc_media::ShmSlotHeader);
    pthread_mutexattr_t attr;
    pthread_mutexattr_init(&attr);
    pthread_mutexattr_setpshared(&attr, PTHREAD_PROCESS_SHARED);
    pthread_mutexattr_setrobust(&attr, PTHREAD_MUTEX_ROBUST);
    for (uint32_t i = 0; i < webrtc_media::kShmSlots; ++i) {
      pthread_mutex_init(&control_->slot_mutexes[i], &attr);
    }
    pthread_mutexattr_destroy(&attr);
    width_ = width;
    height_ = height;
    return true;
  }

  void Publish(uint8_t luma) {
    if (control_ == nullptr) return;
    const uint64_t seq = ++seq_;
    const uint32_t slot = static_cast<uint32_t>(seq % webrtc_media::kShmSlots);
    const size_t off = webrtc_media::ShmSlotOffset(
        control_->control_size, control_->slot_data_bytes, slot);
    auto* header =
        reinterpret_cast<webrtc_media::ShmSlotHeader*>(
            static_cast<uint8_t*>(base_) + off);
    uint8_t* data = static_cast<uint8_t*>(base_) + off +
                    sizeof(webrtc_media::ShmSlotHeader);
    const int half_w = (width_ + 1) / 2;
    const int half_h = (height_ + 1) / 2;
    const size_t y_size = static_cast<size_t>(width_) * height_;
    const size_t uv_size = static_cast<size_t>(half_w) * half_h;
    pthread_mutex_lock(&control_->slot_mutexes[slot]);
    std::memset(data, luma, y_size);
    std::memset(data + y_size, 128, uv_size);
    std::memset(data + y_size + uv_size, 128, uv_size);
    header->head.ntp_time_ms = 0;
    header->head.frame_len = static_cast<uint32_t>(y_size + 2 * uv_size);
    header->head.width = static_cast<uint16_t>(width_);
    header->head.height = static_cast<uint16_t>(height_);
    header->head.format = static_cast<uint8_t>(
        webrtc_media::ShmPixelFormat::kI420);
    header->head.rotation = 0;
    header->head.flags = webrtc_media::kShmFlagNtpUnset;
    header->seq.store(seq);
    pthread_mutex_unlock(&control_->slot_mutexes[slot]);
    control_->latest_slot.store(slot);
    control_->latest_seq.store(seq);
    control_->write_frames.fetch_add(1);
  }

  void Cleanup() {
    if (control_ != nullptr) {
      for (uint32_t i = 0; i < webrtc_media::kShmSlots; ++i) {
        pthread_mutex_destroy(&control_->slot_mutexes[i]);
      }
    }
    if (base_ != nullptr) {
      munmap(base_, sizeof(webrtc_media::ShmControl) +
                        webrtc_media::kShmSlots * webrtc_media::ShmSlotStride(
                                                       webrtc_media::kShmSlotDataBytes));
      base_ = nullptr;
      control_ = nullptr;
    }
    if (fd_ >= 0) {
      ::close(fd_);
      fd_ = -1;
    }
    if (!name_.empty()) {
      shm_unlink(name_.c_str());
      name_.clear();
    }
  }

 private:
  std::string name_;
  int fd_ = -1;
  void* base_ = nullptr;
  webrtc_media::ShmControl* control_ = nullptr;
  int width_ = 0;
  int height_ = 0;
  uint64_t seq_ = 0;
};

class CountingVideoWidget : public VideoWidget {
 public:
  using VideoWidget::VideoWidget;
  int paints = 0;

 protected:
  void paintEvent(QPaintEvent* event) override {
    ++paints;
    VideoWidget::paintEvent(event);
  }
};

}  // namespace

class TestVideoRender : public QObject {
  Q_OBJECT
 private slots:
  void rendersLocalFrames();
  void rendersRemoteFrames();
  void togglesStopAndResume();
  void missingSegmentDoesNotCrash();
  void compactStatsDoNotRepaint();
};

void TestVideoRender::rendersLocalFrames() {
  ShmWriter writer;
  QVERIFY(writer.Create(QStringLiteral("/wc_tst_local"), 64, 48));
  VideoStage stage;
  stage.setLocalChannel(QStringLiteral("/wc_tst_local"), true);
  writer.Publish(90);
  QTRY_VERIFY_WITH_TIMEOUT(stage.localStats().frames > 0, 3000);
  QCOMPARE(stage.localStats().width, 64);
  QCOMPARE(stage.localStats().height, 48);
  QVERIFY(stage.remoteStats().frames == 0);
}

void TestVideoRender::rendersRemoteFrames() {
  ShmWriter writer;
  QVERIFY(writer.Create(QStringLiteral("/wc_tst_remote"), 32, 24));
  VideoStage stage;
  stage.setRemoteChannel(QStringLiteral("/wc_tst_remote"), true);
  writer.Publish(120);
  QTRY_VERIFY_WITH_TIMEOUT(stage.remoteStats().frames > 0, 3000);
  QCOMPARE(stage.remoteStats().width, 32);
}

void TestVideoRender::togglesStopAndResume() {
  ShmWriter writer;
  QVERIFY(writer.Create(QStringLiteral("/wc_tst_toggle"), 48, 32));
  VideoStage stage;
  stage.setLocalChannel(QStringLiteral("/wc_tst_toggle"), true);
  writer.Publish(80);
  QTRY_VERIFY_WITH_TIMEOUT(stage.localStats().frames > 0, 3000);

  stage.setLocalRenderEnabled(false);
  const qulonglong frozen = stage.localStats().frames;
  QVERIFY(!stage.localRenderEnabled());
  QTest::qWait(300);
  QCOMPARE(stage.localStats().frames, frozen);
  QVERIFY(!stage.localStats().attached);

  stage.setLocalRenderEnabled(true);
  writer.Publish(90);
  QTRY_VERIFY_WITH_TIMEOUT(stage.localStats().frames > 0, 3000);
}

void TestVideoRender::missingSegmentDoesNotCrash() {
  VideoStage stage;
  stage.setRemoteChannel(QStringLiteral("/wc_tst_absent"), true);
  QTest::qWait(300);
  QVERIFY(!stage.remoteStats().attached);
  QCOMPARE(stage.remoteStats().frames, qulonglong(0));
}

void TestVideoRender::compactStatsDoNotRepaint() {
  CountingVideoWidget widget;
  widget.setCompact(true);
  widget.resize(160, 90);
  widget.show();
  QTest::qWait(100);
  widget.paints = 0;

  // 紧凑模式下 setStats 只存值，不应触发整帧重绘。
  for (int i = 0; i < 5; ++i) {
    widget.setStats(640, 480, 30.0, 30.0, i, 0, i);
    QTest::qWait(20);
  }
  QCOMPARE(widget.paints, 0);

  // 新帧仍然要重绘。
  QImage frame(8, 8, QImage::Format_ARGB32);
  frame.fill(Qt::black);
  widget.setFrame(frame);
  QTest::qWait(100);
  QVERIFY(widget.paints > 0);
}

QTEST_MAIN(TestVideoRender)
#include "tst_video_render.moc"
