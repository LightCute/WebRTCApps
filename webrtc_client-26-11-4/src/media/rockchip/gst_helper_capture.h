#ifndef APPS_WEBRTC_CLIENT_MEDIA_ROCKCHIP_GST_HELPER_CAPTURE_H_
#define APPS_WEBRTC_CLIENT_MEDIA_ROCKCHIP_GST_HELPER_CAPTURE_H_

#include <atomic>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "media/gst_dma_ack.h"
#include "media/gst_helper_protocol.h"
#include "media/video_device.h"
#include "test/test_video_capturer.h"

namespace webrtc_media {

// Reads NV16 frames produced by mjpeg_gst_helper.py from a POSIX SHM ring,
// converts them to NV12, and delivers VideoFrames to the normal broadcaster.
class HelperVideoCapturer : public webrtc::test::TestVideoCapturer {
 public:
  // Returns nullptr when the device has no MJPG format, the helper script is
  // missing, or the device index cannot be resolved.
  static std::unique_ptr<HelperVideoCapturer> Create(const VideoDeviceInfo& dev);

  ~HelperVideoCapturer() override;

  void Start() override;
  void Stop() override;
  int GetFrameWidth() const override;
  int GetFrameHeight() const override;
  const std::string& dma_socket() const { return dma_socket_; }
  bool use_dma() const { return use_dma_; }

 private:
  HelperVideoCapturer(const VideoDeviceInfo& dev, int v4l2_index);

  bool SpawnHelper();
  bool OpenShm();
  bool ConnectDma();
  void CloseDma();
  void CloseShm();
  void KillHelper();
  void ReaderLoop();
  void CountFrame();

  VideoDeviceInfo dev_;
  std::string device_path_;
  std::string shm_name_;
  std::string helper_path_;
  std::string dma_socket_;
  std::vector<int> dma_fds_;
  int dma_stride_ = 0;
  int dma_ver_stride_ = 0;
  int dma_client_fd_ = -1;
  DmaAckBlock* dma_ack_ = nullptr;
  int dma_ack_fd_ = -1;
  int dma_consumer_id_ = -1;
  bool use_dma_ = false;

  int width_ = 0;
  int height_ = 0;
  int fps_ = 30;

  int shm_fd_ = -1;
  uint8_t* shm_ = nullptr;
  size_t shm_size_ = 0;
  uint32_t slot_count_ = 0;
  uint32_t slot_size_ = 0;

  pid_t helper_pid_ = -1;
  bool helper_exited_ = false;
  std::atomic<bool> stop_{false};
  std::thread reader_;
  uint64_t rate_frames_ = 0;
  int64_t rate_start_ms_ = 0;
};

}  // namespace webrtc_media

#endif  // APPS_WEBRTC_CLIENT_MEDIA_ROCKCHIP_GST_HELPER_CAPTURE_H_
