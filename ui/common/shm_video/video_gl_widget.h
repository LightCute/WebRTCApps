#ifndef APPS_UI_COMMON_SHM_VIDEO_VIDEO_GL_WIDGET_H_
#define APPS_UI_COMMON_SHM_VIDEO_VIDEO_GL_WIDGET_H_

#include <QImage>
#include <QLabel>
#include <QOpenGLFunctions>
#include <QOpenGLVertexArrayObject>
#include <QOpenGLWidget>

#include <functional>

#include <EGL/egl.h>
#include <EGL/eglext.h>

#include "video_view.h"

class QOpenGLShaderProgram;

// GPU 渲染控件：YUV 三平面纹理 + 片元着色器转 RGB，GPU 做等比缩放。
// 着色器/上下文失败时退化为 QImage + QPainter 软件绘制。
class VideoGLWidget : public QOpenGLWidget,
                      protected QOpenGLFunctions,
                      public VideoView {
  Q_OBJECT
 public:
  explicit VideoGLWidget(QWidget* parent = nullptr);
  ~VideoGLWidget() override;

  QWidget* asWidget() override { return this; }
  void setFrame(const QImage& frame) override;
  void setFrameData(const VideoFrameData& frame) override;
  void setStats(int width, int height, double source_fps, double display_fps,
                uint64_t skipped, uint64_t drops, uint64_t frames) override;
  void setStale(bool stale, int stale_ms) override;
  void setCompact(bool compact) override;
  void setWaitingText(const QString& text) override;
  void setNoSignalText(const QString& text) override;

  bool glReady() const { return program_ok_; }

 protected:
  void initializeGL() override;
  void resizeGL(int w, int h) override;
  void paintGL() override;

 private:
  bool EnsureProgram();
  void UploadPending();
  bool ImportDmaBuf(const VideoFrameData& frame);
  void DrawFrame();
  void UpdateOverlays();
  void SoftwareFromFrameData(const VideoFrameData& frame);

  QOpenGLShaderProgram* program_ = nullptr;
  GLuint tex_[3] = {0, 0, 0};
  GLuint vbo_ = 0;
  QOpenGLVertexArrayObject vao_;
  int tex_w_[3] = {0, 0, 0};
  int tex_h_[3] = {0, 0, 0};
  bool program_ok_ = false;

  // EGL DMA-BUF 导入（P3a）。失败时自动回退到 glTexSubImage2D 上传。
  EGLDisplay egl_display_ = EGL_NO_DISPLAY;
  EGLDisplay (*egl_get_current_display_)() = nullptr;
  EGLint (*egl_get_error_)() = nullptr;
  __eglMustCastToProperFunctionPointerType (*egl_get_proc_address_)(
      const char*) = nullptr;
  PFNEGLCREATEIMAGEKHRPROC egl_create_image_ = nullptr;
  PFNEGLDESTROYIMAGEKHRPROC egl_destroy_image_ = nullptr;
  void (*gl_image_target_texture_)(unsigned, void*) = nullptr;
  EGLImageKHR images_[3] = {EGL_NO_IMAGE_KHR, EGL_NO_IMAGE_KHR,
                            EGL_NO_IMAGE_KHR};
  bool dma_import_ok_ = false;
  bool dma_import_failed_logged_ = false;
  bool external_rgb_ = false;  // 单张 NV12 EGLImage，采样即 RGB
  bool external_logged_ = false;
  bool uv_swap_ = false;  // GR88 导入时 U/V 在 .g/.r
  bool dma_import_disabled_ = false;
  bool draw_logged_ = false;
  bool upload_logged_ = false;

  VideoFrameData pending_;
  bool has_pending_ = false;
  std::function<void()> pending_release_;
  QImage image_;  // 软件回退 / setFrame
  bool image_mode_ = false;

  QLabel* stale_label_ = nullptr;
  QLabel* waiting_label_ = nullptr;
  bool stale_ = false;
  int stale_ms_ = 0;
  int stale_tick_ = -1;
  bool compact_ = false;
  int stats_w_ = 0;
  int stats_h_ = 0;
  QString waiting_text_ = QStringLiteral("waiting for video...");
  QString no_signal_text_ = QStringLiteral("NO SIGNAL");
};

#endif  // APPS_UI_COMMON_SHM_VIDEO_VIDEO_GL_WIDGET_H_
