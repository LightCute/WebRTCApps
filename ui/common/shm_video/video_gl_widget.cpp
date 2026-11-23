#include "video_gl_widget.h"

#include <QOpenGLShaderProgram>
#include <QPainter>
#include <QResizeEvent>
#include <QTimer>
#include <QVector2D>

#include <libyuv/convert.h>

#include <dlfcn.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>

namespace {

const char* kVertexSrc = R"(
attribute vec2 a_pos;
uniform vec2 u_scale;
varying vec2 v_uv;
void main() {
  gl_Position = vec4(a_pos * u_scale, 0.0, 1.0);
  v_uv = vec2(a_pos.x * 0.5 + 0.5, 0.5 - a_pos.y * 0.5);
}
)";

const char* kFragmentSrc = R"(
uniform sampler2D u_tex_y;
uniform sampler2D u_tex_u;
uniform sampler2D u_tex_v;
uniform int u_nv12;
uniform int u_ext_rgb;
uniform int u_uv_swap;
varying vec2 v_uv;
void main() {
  if (u_ext_rgb == 1) {
    // EGLImage 是 NV12：驱动采样时已完成 YUV→RGB。
    gl_FragColor = texture2D(u_tex_y, v_uv);
    return;
  }
  float y = texture2D(u_tex_y, v_uv).r;
  float u;
  float v;
  if (u_nv12 == 1) {
    vec2 uv = texture2D(u_tex_u, v_uv).rg;
    if (u_uv_swap == 1) {
      float t = uv.r;
      uv.r = uv.g;
      uv.g = t;
    }
    u = uv.r;
    v = uv.g;
  } else {
    u = texture2D(u_tex_u, v_uv).r;
    v = texture2D(u_tex_v, v_uv).r;
  }
  y = 1.164383 * (y - 0.0625);
  u = u - 0.5;
  v = v - 0.5;
  gl_FragColor = vec4(y + 1.596027 * v,
                      y - 0.391762 * u - 0.812968 * v,
                      y + 2.017232 * u,
                      1.0);
}
)";

const float kQuad[] = {-1.f, -1.f, 1.f, -1.f, -1.f, 1.f, 1.f, 1.f};

}  // namespace

VideoGLWidget::VideoGLWidget(QWidget* parent) : QOpenGLWidget(parent) {
  QSurfaceFormat fmt;
  fmt.setRenderableType(QSurfaceFormat::OpenGL);
  fmt.setVersion(3, 0);
  fmt.setProfile(QSurfaceFormat::CompatibilityProfile);
  fmt.setDepthBufferSize(0);
  fmt.setStencilBufferSize(0);
  fmt.setSamples(0);
  fmt.setSwapInterval(1);
  setFormat(fmt);
  setMinimumSize(320, 240);
  setStyleSheet("QWidget { background:#000; }");
  stale_label_ = new QLabel(this);
  stale_label_->setAlignment(Qt::AlignCenter);
  stale_label_->setStyleSheet(
      "QLabel { color:#fff; font-size:22px; background:rgba(0,0,0,150); }");
  stale_label_->hide();
  waiting_label_ = new QLabel(this);
  waiting_label_->setAlignment(Qt::AlignCenter);
  waiting_label_->setStyleSheet("QLabel { color:#8B98A5; font-size:14px; }");
  waiting_label_->setText(waiting_text_);
}

VideoGLWidget::~VideoGLWidget() {
  makeCurrent();
  for (auto& img : images_) {
    if (img != EGL_NO_IMAGE_KHR && egl_destroy_image_ != nullptr) {
      egl_destroy_image_(egl_display_, img);
      img = EGL_NO_IMAGE_KHR;
    }
  }
  if (program_ != nullptr) {
    delete program_;
    program_ = nullptr;
  }
  if (tex_[0] != 0) {
    glDeleteTextures(3, tex_);
    tex_[0] = tex_[1] = tex_[2] = 0;
  }
  if (vbo_ != 0) {
    glDeleteBuffers(1, &vbo_);
    vbo_ = 0;
  }
  doneCurrent();
}

void VideoGLWidget::initializeGL() {
  initializeOpenGLFunctions();
  glDisable(GL_DEPTH_TEST);
  glGenTextures(3, tex_);
  glGenBuffers(1, &vbo_);
  glBindBuffer(GL_ARRAY_BUFFER, vbo_);
  glBufferData(GL_ARRAY_BUFFER, sizeof(kQuad), kQuad, GL_STATIC_DRAW);
  vao_.create();
  if (vao_.isCreated()) {
    vao_.bind();
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
    vao_.release();
  }
  for (GLuint t : tex_) {
    glBindTexture(GL_TEXTURE_2D, t);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  }
  // 通过 dlopen 取 EGL 函数，避免把 libEGL 塞进 DT_NEEDED（会干扰 Qt 的
  // wayland-egl 初始化）。
  void* egl_lib = dlopen("libEGL.so.1", RTLD_NOW | RTLD_GLOBAL);
  if (egl_lib != nullptr) {
    egl_get_current_display_ =
        reinterpret_cast<EGLDisplay (*)()>(dlsym(egl_lib, "eglGetCurrentDisplay"));
    egl_get_error_ = reinterpret_cast<EGLint (*)()>(dlsym(egl_lib, "eglGetError"));
    egl_get_proc_address_ =
        reinterpret_cast<__eglMustCastToProperFunctionPointerType (*)(
            const char*)>(dlsym(egl_lib, "eglGetProcAddress"));
  }
  if (egl_get_current_display_ != nullptr) {
    egl_display_ = egl_get_current_display_();
  }
  if (egl_display_ != EGL_NO_DISPLAY && egl_get_proc_address_ != nullptr) {
    egl_create_image_ = reinterpret_cast<PFNEGLCREATEIMAGEKHRPROC>(
        egl_get_proc_address_("eglCreateImageKHR"));
    egl_destroy_image_ = reinterpret_cast<PFNEGLDESTROYIMAGEKHRPROC>(
        egl_get_proc_address_("eglDestroyImageKHR"));
    gl_image_target_texture_ = reinterpret_cast<void (*)(unsigned, void*)>(
        egl_get_proc_address_("glEGLImageTargetTexture2DOES"));
  }
  program_ok_ = EnsureProgram();
  if (!program_ok_) {
    fprintf(stderr, "VideoGLWidget: shader init failed, software fallback\n");
  } else {
    fprintf(stderr, "VideoGLWidget: GL renderer %s\n",
            reinterpret_cast<const char*>(glGetString(GL_RENDERER)));
  }
}

bool VideoGLWidget::EnsureProgram() {
  program_ = new QOpenGLShaderProgram(this);
  if (!program_->addShaderFromSourceCode(QOpenGLShader::Vertex, kVertexSrc) ||
      !program_->addShaderFromSourceCode(QOpenGLShader::Fragment,
                                         kFragmentSrc)) {
    fprintf(stderr, "VideoGLWidget: shader compile error: %s\n",
            program_->log().toUtf8().constData());
    delete program_;
    program_ = nullptr;
    return false;
  }
  program_->bindAttributeLocation("a_pos", 0);
  if (!program_->link()) {
    fprintf(stderr, "VideoGLWidget: shader error: %s\n",
            program_->log().toUtf8().constData());
    delete program_;
    program_ = nullptr;
    return false;
  }
  return true;
}

void VideoGLWidget::setFrame(const QImage& frame) {
  image_ = frame;
  image_mode_ = true;
  waiting_label_->hide();
  update();
}

void VideoGLWidget::SoftwareFromFrameData(const VideoFrameData& frame) {
  if (frame.width <= 0 || frame.height <= 0) return;
  const int w = frame.width;
  const int h = frame.height;
  const int cw = (w + 1) / 2;
  const int ch = (h + 1) / 2;
  QImage image(w, h, QImage::Format_ARGB32);
  if (frame.planes[0] != nullptr) {
    if (frame.format == VideoFrameData::Format::kNV12) {
      libyuv::NV12ToARGB(frame.planes[0], frame.strides[0], frame.planes[1],
                         frame.strides[1], image.bits(), w * 4, w, h);
    } else {
      libyuv::I420ToARGB(frame.planes[0], frame.strides[0], frame.planes[1],
                         frame.strides[1], frame.planes[2], frame.strides[2],
                         image.bits(), w * 4, w, h);
    }
  } else {
    if (!frame.data) return;
    const auto& buf = *frame.data;
    if (frame.format == VideoFrameData::Format::kNV12) {
      if (buf.size() < static_cast<size_t>(w) * h * 3 / 2) return;
      libyuv::NV12ToARGB(buf.data(), w, buf.data() + static_cast<size_t>(w) * h,
                         w, image.bits(), w * 4, w, h);
    } else {
      if (buf.size() < static_cast<size_t>(w) * h + 2ull * cw * ch) return;
      const uint8_t* y = buf.data();
      const uint8_t* u = y + static_cast<size_t>(w) * h;
      const uint8_t* v = u + static_cast<size_t>(cw) * ch;
      libyuv::I420ToARGB(y, w, u, cw, v, cw, image.bits(), w * 4, w, h);
    }
  }
  image_ = image;
  image_mode_ = true;
}

void VideoGLWidget::setFrameData(const VideoFrameData& frame) {
  if (!program_ok_) {
    SoftwareFromFrameData(frame);
    if (frame.release) frame.release();
    update();
    return;
  }
  // 上一帧还没上传：丢弃新帧并立即 ack，保证 producer 不会等死。
  if (has_pending_) {
    if (frame.release) frame.release();
    return;
  }
  pending_ = frame;
  has_pending_ = true;
  image_mode_ = false;
  waiting_label_->hide();
  update();
}

void VideoGLWidget::setStats(int width, int height, double, double, uint64_t,
                             uint64_t, uint64_t) {
  stats_w_ = width;
  stats_h_ = height;
}

void VideoGLWidget::setStale(bool stale, int stale_ms) {
  const int tick = stale ? stale_ms / 1000 : 0;
  if (stale == stale_ && tick == stale_tick_) return;
  stale_ = stale;
  stale_ms_ = stale ? stale_ms : 0;
  stale_tick_ = tick;
  UpdateOverlays();
}

void VideoGLWidget::setCompact(bool compact) { compact_ = compact; }

void VideoGLWidget::setWaitingText(const QString& text) {
  waiting_text_ = text;
  waiting_label_->setText(text);
}

void VideoGLWidget::setNoSignalText(const QString& text) {
  no_signal_text_ = text;
}

void VideoGLWidget::UpdateOverlays() {
  if (stale_) {
    stale_label_->setText(QStringLiteral("%1\n%2 s")
                              .arg(no_signal_text_)
                              .arg(stale_ms_ / 1000.0, 0, 'f', 1));
    stale_label_->setGeometry(rect());
    stale_label_->show();
    stale_label_->raise();
  } else {
    stale_label_->hide();
  }
  const bool wait = image_.isNull() && !has_pending_;
  waiting_label_->setVisible(wait && !stale_);
  waiting_label_->setGeometry(rect());
  if (wait) waiting_label_->raise();
}

void VideoGLWidget::resizeGL(int, int) { UpdateOverlays(); }

void VideoGLWidget::UploadPending() {
  VideoFrameData& f = pending_;
  if (f.width <= 0 || f.height <= 0) return;
  const int w = f.width;
  const int h = f.height;
  const int cw = (w + 1) / 2;
  const int ch = (h + 1) / 2;
  // 优先零拷贝 EGL 导入；失败再走 CPU 上传。
  if (f.dma_fds[0] >= 0 && ImportDmaBuf(f)) {
    pending_release_ = std::move(f.release);
    f.release = nullptr;
    return;
  }
  external_rgb_ = false;
  uv_swap_ = false;
  if (qEnvironmentVariableIsSet("WEBRTC_UI_GL_DEBUG") && !upload_logged_) {
    upload_logged_ = true;
    fprintf(stderr,
            "VideoGLWidget: upload fmt=%d %dx%d strides=%d/%d/%d off=%d/%d\n",
            static_cast<int>(f.format), w, h, f.strides[0], f.strides[1],
            f.strides[2], f.plane_offsets[1], f.plane_offsets[2]);
  }
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

  auto upload = [this](int idx, GLint internal, GLenum fmt, int tw, int th,
                       const uint8_t* p, int row_pixels) {
    glBindTexture(GL_TEXTURE_2D, tex_[idx]);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, row_pixels);
    if (tex_w_[idx] != tw || tex_h_[idx] != th) {
      glTexImage2D(GL_TEXTURE_2D, 0, internal, tw, th, 0, fmt, GL_UNSIGNED_BYTE,
                   p);
      tex_w_[idx] = tw;
      tex_h_[idx] = th;
    } else {
      glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, tw, th, fmt, GL_UNSIGNED_BYTE, p);
    }
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
  };

  const uint8_t* y = nullptr;
  const uint8_t* u = nullptr;
  const uint8_t* v = nullptr;
  int sy = w;
  int su = cw;
  int sv = cw;
  if (f.planes[0] != nullptr) {
    y = f.planes[0];
    u = f.planes[1];
    v = f.planes[2];
    sy = f.strides[0];
    su = f.strides[1];
    sv = f.strides[2];
  } else if (f.data) {
    const auto& buf = *f.data;
    if (f.format == VideoFrameData::Format::kNV12) {
      if (buf.size() < static_cast<size_t>(w) * h * 3 / 2) return;
      y = buf.data();
      u = y + static_cast<size_t>(w) * h;
      su = w;  // UV 行字节数 = w（每个色度行 w 字节）
    } else {
      if (buf.size() < static_cast<size_t>(w) * h + 2ull * cw * ch) return;
      y = buf.data();
      u = y + static_cast<size_t>(w) * h;
      v = u + static_cast<size_t>(cw) * ch;
    }
  } else {
    return;
  }

  // GL_R8/GL_RG8 是 Panfrost 原生支持的格式；GL_LUMINANCE* 在 compat 下
  // 会被驱动展开成 RGBA，上传成本明显更高。
  upload(0, GL_R8, GL_RED, w, h, y, sy);
  if (f.format == VideoFrameData::Format::kNV12) {
    upload(1, GL_RG8, GL_RG, cw, ch, u, su / 2);
  } else {
    upload(1, GL_R8, GL_RED, cw, ch, u, su);
    upload(2, GL_R8, GL_RED, cw, ch, v, sv);
  }
  pending_release_ = std::move(f.release);
  f.release = nullptr;
}

bool VideoGLWidget::ImportDmaBuf(const VideoFrameData& f) {
  if (dma_import_disabled_ || egl_create_image_ == nullptr ||
      gl_image_target_texture_ == nullptr || egl_display_ == EGL_NO_DISPLAY ||
      f.dma_fds[0] < 0) {
    return false;
  }
  // Mesa 要求 plane offset 页对齐；2592×1944 的 UV 偏移不满足时退回上传。
  for (int i = 1; i < 3; ++i) {
    if (f.plane_offsets[i] != 0 && (f.plane_offsets[i] % 4096) != 0) {
      if (!dma_import_failed_logged_) {
        dma_import_failed_logged_ = true;
        fprintf(stderr,
                "VideoGLWidget: plane%d offset %d not page-aligned, upload\n", i,
                f.plane_offsets[i]);
      }
      return false;
    }
  }
#ifndef DRM_FORMAT_R8
#define DRM_FORMAT_R8 0x20203852u   // 'R','8',' ',' '
#endif
#ifndef DRM_FORMAT_RG88
#define DRM_FORMAT_RG88 0x38384752u  // 'R','G','8','8'
#endif
#ifndef DRM_FORMAT_GR88
#define DRM_FORMAT_GR88 0x38385247u  // 'G','R','8','8'
#endif
  for (auto& img : images_) {
    if (img != EGL_NO_IMAGE_KHR) {
      egl_destroy_image_(egl_display_, img);
      img = EGL_NO_IMAGE_KHR;
    }
  }
  external_rgb_ = false;
  auto make = [this](int idx, uint32_t fourcc, int w, int h, int fd,
                     int offset, int pitch) {
    const EGLint attrs[] = {
        EGL_WIDTH,            w,
        EGL_HEIGHT,           h,
        EGL_LINUX_DRM_FOURCC_EXT, static_cast<EGLint>(fourcc),
        EGL_DMA_BUF_PLANE0_FD_EXT,     fd,
        EGL_DMA_BUF_PLANE0_OFFSET_EXT, offset,
        EGL_DMA_BUF_PLANE0_PITCH_EXT,  pitch,
        EGL_NONE};
    EGLImageKHR img = egl_create_image_(
        egl_display_, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT,
        static_cast<EGLClientBuffer>(nullptr), attrs);
    if (img == EGL_NO_IMAGE_KHR) {
      if (egl_get_error_ != nullptr) {
        fprintf(stderr,
                "VideoGLWidget: eglCreateImageKHR plane%d failed err=0x%x "
                "fourcc=0x%x w=%d h=%d pitch=%d off=%d fd=%d\n",
                idx, egl_get_error_(), fourcc, w, h, pitch, offset, fd);
      }
      return false;
    }
    images_[idx] = img;
    glActiveTexture(GL_TEXTURE0 + idx);
    glBindTexture(GL_TEXTURE_2D, tex_[idx]);
    gl_image_target_texture_(GL_TEXTURE_2D, img);
    if (glGetError() != GL_NO_ERROR) {
      egl_destroy_image_(egl_display_, img);
      images_[idx] = EGL_NO_IMAGE_KHR;
      return false;
    }
    return true;
  };
  const int cw = (f.width + 1) / 2;
  const int ch = (f.height + 1) / 2;
  const int stride_y = f.strides[0];
  const int stride_uv = f.strides[1];
  const size_t y_plane = static_cast<size_t>(stride_y) * f.height;
  bool ok = false;
  if (f.format == VideoFrameData::Format::kNV12) {
    ok = make(0, DRM_FORMAT_R8, f.width, f.height, f.dma_fds[0],
              f.plane_offsets[0], stride_y) &&
         make(1, DRM_FORMAT_GR88, cw, ch, f.dma_fds[1], f.plane_offsets[1],
              stride_uv);
    uv_swap_ = false;
  } else {
    uv_swap_ = false;
    ok = make(0, DRM_FORMAT_R8, f.width, f.height, f.dma_fds[0],
              f.plane_offsets[0], stride_y) &&
         make(1, DRM_FORMAT_R8, cw, ch, f.dma_fds[1], f.plane_offsets[1],
              stride_uv) &&
         make(2, DRM_FORMAT_R8, cw, ch, f.dma_fds[2], f.plane_offsets[2],
              stride_uv);
  }
  if (!ok) {
    dma_import_disabled_ = true;
    if (!dma_import_failed_logged_) {
      dma_import_failed_logged_ = true;
      fprintf(stderr,
              "VideoGLWidget: EGL dma-buf import failed, fallback upload\n");
    }
  }
  return ok;
}

void VideoGLWidget::DrawFrame() {
  const float vw = static_cast<float>(std::max(1, width()));
  const float vh = static_cast<float>(std::max(1, height()));
  float scale_x = 1.f;
  float scale_y = 1.f;
  if (pending_.width > 0 && pending_.height > 0) {
    const float fit = std::min(vw / pending_.width, vh / pending_.height);
    scale_x = pending_.width * fit / vw;
    scale_y = pending_.height * fit / vh;
  }
  program_->bind();
  program_->setUniformValue("u_scale", QVector2D(scale_x, scale_y));
  program_->setUniformValue("u_nv12",
                            pending_.format == VideoFrameData::Format::kNV12
                                ? 1
                                : 0);
  program_->setUniformValue("u_ext_rgb", external_rgb_ ? 1 : 0);
  program_->setUniformValue("u_uv_swap", uv_swap_ ? 1 : 0);
  program_->setUniformValue("u_tex_y", 0);
  program_->setUniformValue("u_tex_u", 1);
  program_->setUniformValue("u_tex_v", 2);
  for (int i = 0; i < 3; ++i) {
    glActiveTexture(GL_TEXTURE0 + i);
    glBindTexture(GL_TEXTURE_2D, tex_[i]);
  }
  const int loc = program_->attributeLocation("a_pos");
  if (loc >= 0) {
    program_->enableAttributeArray(loc);
  }
  if (vao_.isCreated()) {
    vao_.bind();
  } else {
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glEnableVertexAttribArray(loc);
    glVertexAttribPointer(loc, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
  }
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  if (vao_.isCreated()) vao_.release();
  if (!draw_logged_ && qEnvironmentVariableIsSet("WEBRTC_UI_GL_DEBUG")) {
    draw_logged_ = true;
    fprintf(stderr, "VideoGLWidget: draw loc=%d prog=%u err=0x%x\n", loc,
            program_->programId(), glGetError());
  }
  if (loc >= 0) program_->disableAttributeArray(loc);
}

void VideoGLWidget::paintGL() {
  glClearColor(0.f, 0.f, 0.f, 1.f);
  glClear(GL_COLOR_BUFFER_BIT);
  if (program_ok_) {
    if (has_pending_) {
      UploadPending();
      has_pending_ = false;
    }
    if (tex_[0] != 0) DrawFrame();
    if (!external_logged_ && qEnvironmentVariableIsSet("WEBRTC_UI_GL_DEBUG")) {
      external_logged_ = true;
      QTimer::singleShot(200, this, [this] {
        const QImage grab = grabFramebuffer();
        if (grab.isNull()) return;
        uint64_t sr = 0, sg = 0, sb = 0, n = 0;
        for (int y = 0; y < grab.height(); y += 8) {
          for (int x = 0; x < grab.width(); x += 8) {
            const QRgb c = grab.pixel(x, y);
            sr += qRed(c);
            sg += qGreen(c);
            sb += qBlue(c);
            ++n;
          }
        }
        fprintf(stderr,
                "VideoGLWidget[%s]: GL output avg %llu,%llu,%llu (%dx%d)\n",
                qPrintable(objectName()),
                static_cast<unsigned long long>(sr / n),
                static_cast<unsigned long long>(sg / n),
                static_cast<unsigned long long>(sb / n), grab.width(),
                grab.height());
      });
    }
  }
  if (image_mode_ && !image_.isNull()) {
    QPainter painter(this);
    painter.fillRect(rect(), Qt::black);
    const QSize scaled = image_.size().scaled(size(), Qt::KeepAspectRatio);
    const QRect target((width() - scaled.width()) / 2,
                       (height() - scaled.height()) / 2, scaled.width(),
                       scaled.height());
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter.drawImage(target, image_);
  }
  // 帧已经提交给 GPU（或上传完成），可以安全 ack 给 producer。
  if (pending_release_) {
    pending_release_();
    pending_release_ = nullptr;
  }
  UpdateOverlays();
}
