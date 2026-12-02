#include "video_canvas.h"

#include <QOpenGLContext>
#include <QOpenGLFunctions>
#include <QOpenGLShaderProgram>
#include <QOpenGLVertexArrayObject>
#include <QOpenGLWidget>
#include <QPainter>
#include <QResizeEvent>
#include <QSurfaceFormat>
#include <QTimer>
#include <QVector2D>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <dlfcn.h>

#include <libyuv/convert.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <vector>

namespace {

constexpr int kPipMargin = 16;

QRect PipRectFor(const QSize& canvas) {
  int w = std::clamp(static_cast<int>(canvas.width() * 0.26), 200, 400);
  w = std::min(w, std::max(160, canvas.width() - 2 * kPipMargin));
  int h = std::max(90, w * 9 / 16);
  h = std::min(h, std::max(80, canvas.height() - 2 * kPipMargin));
  return QRect(canvas.width() - w - kPipMargin,
               canvas.height() - h - kPipMargin, w, h);
}

QRect FitRect(const QSize& img, const QRect& target) {
  if (img.isEmpty() || target.isEmpty()) return QRect();
  const QSize scaled = img.scaled(target.size(), Qt::KeepAspectRatio);
  return QRect(target.x() + (target.width() - scaled.width()) / 2,
               target.y() + (target.height() - scaled.height()) / 2,
               scaled.width(), scaled.height());
}

bool FrameSize(const VideoFrameData& f, int* w, int* h) {
  if (f.width <= 0 || f.height <= 0) return false;
  *w = f.width;
  *h = f.height;
  return true;
}

// 把 VideoFrameData 转成 QImage（软件画布用）。
bool ToQImage(const VideoFrameData& f, QImage* out) {
  int w = 0, h = 0;
  if (!FrameSize(f, &w, &h)) return false;
  const int cw = (w + 1) / 2;
  const int ch = (h + 1) / 2;
  QImage image(w, h, QImage::Format_ARGB32);
  if (f.planes[0] != nullptr) {
    if (f.format == VideoFrameData::Format::kNV12) {
      libyuv::NV12ToARGB(f.planes[0], f.strides[0], f.planes[1], f.strides[1],
                         image.bits(), w * 4, w, h);
    } else {
      libyuv::I420ToARGB(f.planes[0], f.strides[0], f.planes[1], f.strides[1],
                         f.planes[2], f.strides[2], image.bits(), w * 4, w, h);
    }
  } else if (f.data) {
    const auto& buf = *f.data;
    if (f.format == VideoFrameData::Format::kNV12) {
      if (buf.size() < static_cast<size_t>(w) * h * 3 / 2) return false;
      libyuv::NV12ToARGB(buf.data(), w, buf.data() + static_cast<size_t>(w) * h,
                         w, image.bits(), w * 4, w, h);
    } else {
      if (buf.size() < static_cast<size_t>(w) * h + 2ull * cw * ch) {
        return false;
      }
      const uint8_t* y = buf.data();
      const uint8_t* u = y + static_cast<size_t>(w) * h;
      const uint8_t* v = u + static_cast<size_t>(cw) * ch;
      libyuv::I420ToARGB(y, w, u, cw, v, cw, image.bits(), w * 4, w, h);
    }
  } else {
    return false;
  }
  *out = image;
  return true;
}

void LogImageAvg(const char* who, const QImage& image, bool* logged) {
  if (*logged || image.isNull() ||
      !qEnvironmentVariableIsSet("WEBRTC_UI_GL_DEBUG")) {
    return;
  }
  *logged = true;
  uint64_t sr = 0, sg = 0, sb = 0, n = 0;
  for (int y = 0; y < image.height(); y += 8) {
    for (int x = 0; x < image.width(); x += 8) {
      const QRgb c = image.pixel(x, y);
      sr += qRed(c);
      sg += qGreen(c);
      sb += qBlue(c);
      ++n;
    }
  }
  std::fprintf(stderr, "VideoCanvas[%s]: avg %llu,%llu,%llu (%dx%d)\n", who,
               static_cast<unsigned long long>(sr / n),
               static_cast<unsigned long long>(sg / n),
               static_cast<unsigned long long>(sb / n), image.width(),
               image.height());
}

}  // namespace

// ---------------------------------------------------------------------------
// 软件画布
// ---------------------------------------------------------------------------
class VideoCanvasSW : public QWidget, public VideoCanvas {
 public:
  explicit VideoCanvasSW(QWidget* parent) : QWidget(parent) {
    setMinimumSize(320, 240);
    setAttribute(Qt::WA_OpaquePaintEvent, true);
  }

  QWidget* asWidget() override { return this; }

  void SetFrame(Channel ch, const VideoFrameData& frame) override {
    QImage image;
    if (ToQImage(frame, &image)) {
      frames_[ch] = image;
      if (active_[ch]) LogImageAvg(ch == kLocal ? "local" : "remote", image,
                                   &logged_[ch]);
    }
    if (frame.release) frame.release();
    update();
  }

  void SetActive(Channel ch, bool active) override {
    if (active_[ch] == active) return;
    active_[ch] = active;
    if (!active) frames_[ch] = QImage();
    LogLayout();
    update();
  }

  void SetMainChannel(Channel ch) override { main_ = ch; }

  void SetStale(Channel ch, bool stale, int stale_ms) override {
    stale_[ch] = stale;
    stale_ms_[ch] = stale ? stale_ms : 0;
    update();
  }

  void SetPipEnabled(bool on) override { pip_enabled_ = on; update(); }

  void SetWaitingText(const QString& text) override { waiting_ = text; }

  QRect MainRect() const override { return rect(); }
  QRect PipRect() const override { return PipRectFor(size()); }
  bool PipVisible() const override {
    return pip_enabled_ && active_[kLocal] && active_[kRemote];
  }
  QPoint GlobalOrigin() const override { return mapToGlobal(QPoint(0, 0)); }

 protected:
  void resizeEvent(QResizeEvent* e) override {
    QWidget::resizeEvent(e);
    LogLayout();
  }

  void paintEvent(QPaintEvent*) override {
    QPainter p(this);
    p.fillRect(rect(), Qt::black);
    const Channel main_ch = EffectiveMain();
    const bool any = active_[kLocal] || active_[kRemote];
    if (!any) {
      p.setPen(Qt::gray);
      p.drawText(rect(), Qt::AlignCenter, waiting_);
      return;
    }
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    DrawSlot(p, main_ch, MainRect());
    if (PipVisible()) DrawSlot(p, Other(main_ch), PipRect());
  }

 private:
  Channel EffectiveMain() const {
    if (active_[kLocal] && !active_[kRemote]) return kLocal;
    if (active_[kRemote] && !active_[kLocal]) return kRemote;
    return main_;
  }
  static Channel Other(Channel ch) {
    return ch == kLocal ? kRemote : kLocal;
  }

  void DrawSlot(QPainter& p, Channel ch, const QRect& target) {
    if (!active_[ch] || frames_[ch].isNull()) return;
    const QRect fit = FitRect(frames_[ch].size(), target);
    if (!fit.isEmpty()) p.drawImage(fit, frames_[ch]);
    if (stale_[ch]) {
      p.fillRect(target, QColor(0, 0, 0, 170));
      p.setPen(Qt::white);
      p.drawText(target, Qt::AlignCenter,
                 QStringLiteral("无信号\n%1 s")
                     .arg(stale_ms_[ch] / 1000.0, 0, 'f', 1));
    }
  }

  void LogLayout() {
    if (!qEnvironmentVariableIsSet("WEBRTC_UI_GL_DEBUG")) return;
    const QPoint origin = mapToGlobal(QPoint(0, 0));
    const QRect pip = PipVisible() ? PipRect() : QRect();
    if (last_logged_ && origin == last_origin_ && size() == last_size_ &&
        pip == last_pip_ && pip_enabled_ == last_pip_enabled_) {
      return;
    }
    last_logged_ = true;
    last_origin_ = origin;
    last_size_ = size();
    last_pip_ = pip;
    last_pip_enabled_ = pip_enabled_;
    std::fprintf(stderr,
                 "VideoCanvas[sw]: origin=%d,%d canvas=%dx%d main=%s "
                 "pip=%d,%d,%dx%d pipOn=%d active=%d/%d\n",
                 origin.x(), origin.y(), width(), height(),
                 (active_[kLocal] && !active_[kRemote]) ? "local"
                 : (active_[kRemote] && !active_[kLocal]) ? "remote"
                                                          : "pref",
                 pip.x(), pip.y(), pip.width(), pip.height(), pip_enabled_,
                 active_[kLocal], active_[kRemote]);
  }

  QImage frames_[2];
  bool active_[2] = {false, false};
  bool stale_[2] = {false, false};
  int stale_ms_[2] = {0, 0};
  bool logged_[2] = {false, false};
  Channel main_ = kRemote;
  bool pip_enabled_ = true;
  QString waiting_ = QStringLiteral("等待画面");

  bool last_logged_ = false;
  QPoint last_origin_;
  QSize last_size_;
  QRect last_pip_;
  bool last_pip_enabled_ = true;
};

// ---------------------------------------------------------------------------
// GL 画布
// ---------------------------------------------------------------------------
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

class VideoCanvasGL : public QOpenGLWidget,
                      protected QOpenGLFunctions,
                      public VideoCanvas {
 public:
  explicit VideoCanvasGL(QWidget* parent) : QOpenGLWidget(parent) {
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
  }

  ~VideoCanvasGL() override {
    makeCurrent();
    for (auto& ch_imgs : images_) {
      for (auto& img : ch_imgs) {
        if (img != EGL_NO_IMAGE_KHR && egl_destroy_image_ != nullptr) {
          egl_destroy_image_(egl_display_, img);
          img = EGL_NO_IMAGE_KHR;
        }
      }
    }
    for (auto& set : tex_) {
      if (set[0] != 0) glDeleteTextures(3, set);
    }
    if (vbo_ != 0) glDeleteBuffers(1, &vbo_);
    delete program_;
    doneCurrent();
  }

  QWidget* asWidget() override { return this; }

  void SetFrame(Channel ch, const VideoFrameData& frame) override {
    if (!active_[ch]) {
      if (frame.release) frame.release();
      return;
    }
    if (has_pending_[ch] && pending_[ch].release) {
      pending_[ch].release();
    }
    pending_[ch] = frame;
    pending_format_[ch] = frame.format;
    has_pending_[ch] = true;
    update();
  }

  void SetActive(Channel ch, bool active) override {
    if (active_[ch] == active) return;
    if (!active && has_pending_[ch] && pending_[ch].release) {
      pending_[ch].release();
    }
    active_[ch] = active;
    has_pending_[ch] = false;
    pending_[ch] = VideoFrameData{};
    if (pending_release_[ch]) {
      pending_release_[ch]();
      pending_release_[ch] = nullptr;
    }
    LogLayout();
    update();
  }

  void SetMainChannel(Channel ch) override { main_ = ch; }
  void SetStale(Channel ch, bool stale, int stale_ms) override {
    stale_[ch] = stale;
    stale_ms_[ch] = stale ? stale_ms : 0;
  }
  void SetPipEnabled(bool on) override {
    pip_enabled_ = on;
    LogLayout();
    update();
  }
  void SetWaitingText(const QString& text) override { waiting_ = text; }

  QRect MainRect() const override { return rect(); }
  QRect PipRect() const override { return PipRectFor(size()); }
  bool PipVisible() const override {
    return pip_enabled_ && active_[kLocal] && active_[kRemote];
  }
  QPoint GlobalOrigin() const override { return mapToGlobal(QPoint(0, 0)); }

 protected:
  void initializeGL() override {
    initializeOpenGLFunctions();
    glDisable(GL_DEPTH_TEST);
    glGenTextures(3, tex_[0]);
    glGenTextures(3, tex_[1]);
    for (auto& set : tex_) {
      for (GLuint t : set) {
        glBindTexture(GL_TEXTURE_2D, t);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
      }
    }
    glGenBuffers(1, &vbo_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glBufferData(GL_ARRAY_BUFFER, sizeof(kQuad), kQuad, GL_STATIC_DRAW);
    vao_.create();
    vao_.bind();
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
    vao_.release();
    program_ = new QOpenGLShaderProgram(this);
    if (!program_->addShaderFromSourceCode(QOpenGLShader::Vertex, kVertexSrc) ||
        !program_->addShaderFromSourceCode(QOpenGLShader::Fragment,
                                           kFragmentSrc)) {
      std::fprintf(stderr, "VideoCanvasGL: shader compile: %s\n",
                   program_->log().toUtf8().constData());
      delete program_;
      program_ = nullptr;
      return;
    }
    program_->bindAttributeLocation("a_pos", 0);
    if (!program_->link()) {
      std::fprintf(stderr, "VideoCanvasGL: shader link: %s\n",
                   program_->log().toUtf8().constData());
      delete program_;
      program_ = nullptr;
      return;
    }
    std::fprintf(stderr, "VideoCanvasGL: GL renderer %s\n",
                 reinterpret_cast<const char*>(glGetString(GL_RENDERER)));
    void* egl_lib = dlopen("libEGL.so.1", RTLD_NOW | RTLD_GLOBAL);
    if (egl_lib != nullptr) {
      egl_get_current_display_ =
          reinterpret_cast<EGLDisplay (*)()>(dlsym(egl_lib, "eglGetCurrentDisplay"));
      egl_get_proc_address_ =
          reinterpret_cast<__eglMustCastToProperFunctionPointerType (*)(
              const char*)>(dlsym(egl_lib, "eglGetProcAddress"));
      egl_get_error_ = reinterpret_cast<EGLint (*)()>(dlsym(egl_lib, "eglGetError"));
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
  }

  bool ImportDmaBuf(Channel ch, const VideoFrameData& f) {
    if (dma_import_disabled_[ch] || egl_create_image_ == nullptr ||
        gl_image_target_texture_ == nullptr || egl_display_ == EGL_NO_DISPLAY ||
        f.dma_fds[0] < 0) {
      return false;
    }
    // Mesa 要求 plane offset 页对齐。
    for (int i = 1; i < 3; ++i) {
      if (f.plane_offsets[i] != 0 && (f.plane_offsets[i] % 4096) != 0) {
        if (!dma_import_logged_[ch]) {
          dma_import_logged_[ch] = true;
          std::fprintf(stderr,
                       "VideoCanvasGL[%s]: dma import disabled, "
                       "plane offset not 4096-aligned: %dx%d "
                       "off0=%d off1=%d off2=%d stride0=%d stride1=%d\n",
                       ch == kLocal ? "local" : "remote", f.width, f.height,
                       f.plane_offsets[0], f.plane_offsets[1],
                       f.plane_offsets[2], f.strides[0], f.strides[1]);
        }
        dma_import_disabled_[ch] = true;
        return false;
      }
    }
#ifndef DRM_FORMAT_R8
#define DRM_FORMAT_R8 0x20203852u
#endif
#ifndef DRM_FORMAT_GR88
#define DRM_FORMAT_GR88 0x38385247u
#endif
    for (auto& img : images_[ch]) {
      if (img != EGL_NO_IMAGE_KHR) {
        egl_destroy_image_(egl_display_, img);
        img = EGL_NO_IMAGE_KHR;
      }
    }
    auto make = [this, ch](int idx, uint32_t fourcc, int tw, int th, int fd,
                           int offset, int pitch) {
      const EGLint attrs[] = {
          EGL_WIDTH,                      tw,
          EGL_HEIGHT,                     th,
          EGL_LINUX_DRM_FOURCC_EXT,       static_cast<EGLint>(fourcc),
          EGL_DMA_BUF_PLANE0_FD_EXT,      fd,
          EGL_DMA_BUF_PLANE0_OFFSET_EXT,  offset,
          EGL_DMA_BUF_PLANE0_PITCH_EXT,   pitch,
          EGL_NONE};
      EGLImageKHR img = egl_create_image_(
          egl_display_, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT,
          static_cast<EGLClientBuffer>(nullptr), attrs);
      if (img == EGL_NO_IMAGE_KHR) return false;
      images_[ch][idx] = img;
      glActiveTexture(GL_TEXTURE0 + idx);
      glBindTexture(GL_TEXTURE_2D, tex_[ch][idx]);
      gl_image_target_texture_(GL_TEXTURE_2D, img);
      if (glGetError() != GL_NO_ERROR) {
        egl_destroy_image_(egl_display_, img);
        images_[ch][idx] = EGL_NO_IMAGE_KHR;
        return false;
      }
      return true;
    };
    const int cw = (f.width + 1) / 2;
    const int chh = (f.height + 1) / 2;
    const int sy = f.strides[0];
    const int su = f.strides[1];
    bool ok = false;
    if (f.format == VideoFrameData::Format::kNV12) {
      ok = make(0, DRM_FORMAT_R8, f.width, f.height, f.dma_fds[0],
                f.plane_offsets[0], sy) &&
           make(1, DRM_FORMAT_GR88, cw, chh, f.dma_fds[1], f.plane_offsets[1],
                su);
      // GR88 的字节序是 G,R = U,V；shader 直接用 .rg，不能再交换。
      uv_swap_[ch] = false;
    } else {
      ok = make(0, DRM_FORMAT_R8, f.width, f.height, f.dma_fds[0],
                f.plane_offsets[0], sy) &&
           make(1, DRM_FORMAT_R8, cw, chh, f.dma_fds[1], f.plane_offsets[1],
                su) &&
           make(2, DRM_FORMAT_R8, cw, chh, f.dma_fds[2], f.plane_offsets[2],
                f.strides[2]);
      uv_swap_[ch] = false;
    }
    if (!ok) {
      if (!dma_import_logged_[ch]) {
        dma_import_logged_[ch] = true;
        std::fprintf(stderr,
                     "VideoCanvasGL[%s]: eglCreateImage failed for %dx%d "
                     "fmt=%d off0=%d off1=%d off2=%d stride0=%d stride1=%d\n",
                     ch == kLocal ? "local" : "remote", f.width, f.height,
                     static_cast<int>(f.format), f.plane_offsets[0],
                     f.plane_offsets[1], f.plane_offsets[2], f.strides[0],
                     f.strides[1]);
      }
      dma_import_disabled_[ch] = true;
    }
    return ok;
  }

  void resizeGL(int, int) override { LogLayout(); }

  void paintGL() override {
    glClearColor(0.f, 0.f, 0.f, 1.f);
    glClear(GL_COLOR_BUFFER_BIT);
    if (program_ == nullptr) return;
    const Channel main_ch = EffectiveMain();
    const bool any = active_[kLocal] || active_[kRemote];
    if (any) {
      DrawSlot(main_ch, MainRect());
      if (PipVisible()) DrawSlot(Other(main_ch), PipRect());
    }
  }

 private:
  Channel EffectiveMain() const {
    if (active_[kLocal] && !active_[kRemote]) return kLocal;
    if (active_[kRemote] && !active_[kLocal]) return kRemote;
    return main_;
  }
  static Channel Other(Channel ch) { return ch == kLocal ? kRemote : kLocal; }

  void Upload(Channel ch) {
    VideoFrameData& f = pending_[ch];
    if (f.width <= 0 || f.height <= 0) return;
    if (f.dma_fds[0] >= 0 && ImportDmaBuf(ch, f)) {
      frame_w_[ch] = f.width;
      frame_h_[ch] = f.height;
      has_tex_[ch] = true;
      if (pending_release_[ch]) pending_release_[ch]();
      pending_release_[ch] = std::move(f.release);
      f.release = nullptr;
      return;
    }
    const int w = f.width;
    const int h = f.height;
    const int cw = (w + 1) / 2;
    const int chh = (h + 1) / 2;
    const uint8_t* y = nullptr;
    const uint8_t* u = nullptr;
    const uint8_t* v = nullptr;
    int sy = w, su = cw, sv = cw;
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
        su = w;
        sv = 0;
      } else {
        if (buf.size() < static_cast<size_t>(w) * h + 2ull * cw * chh) return;
        y = buf.data();
        u = y + static_cast<size_t>(w) * h;
        v = u + static_cast<size_t>(cw) * chh;
      }
    } else {
      return;
    }
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    auto upload = [this, ch](int idx, GLint internal, GLenum fmt, int tw, int th,
                             const uint8_t* p, int row_pixels) {
      GLuint tex = tex_[ch][idx];
      glBindTexture(GL_TEXTURE_2D, tex);
      glPixelStorei(GL_UNPACK_ROW_LENGTH, row_pixels);
      if (tex_w_[ch][idx] != tw || tex_h_[ch][idx] != th) {
        glTexImage2D(GL_TEXTURE_2D, 0, internal, tw, th, 0, fmt,
                     GL_UNSIGNED_BYTE, p);
        tex_w_[ch][idx] = tw;
        tex_h_[ch][idx] = th;
      } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, tw, th, fmt, GL_UNSIGNED_BYTE,
                        p);
      }
      glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    };
    upload(0, GL_R8, GL_RED, w, h, y, sy);
    if (f.format == VideoFrameData::Format::kNV12) {
      upload(1, GL_RG8, GL_RG, cw, chh, u, su / 2);
    } else {
      upload(1, GL_R8, GL_RED, cw, chh, u, su);
      upload(2, GL_R8, GL_RED, cw, chh, v, sv);
    }
    frame_w_[ch] = w;
    frame_h_[ch] = h;
    has_tex_[ch] = true;
    if (f.release) {
      f.release();
      f.release = nullptr;
    }
  }

  void DrawSlot(Channel ch, const QRect& target) {
    if (!active_[ch] || target.isEmpty()) return;
    if (has_pending_[ch]) {
      Upload(ch);
      has_pending_[ch] = false;
      pending_[ch] = VideoFrameData{};
    }
    if (!has_tex_[ch] || frame_w_[ch] <= 0) return;
    const int vx = target.x();
    const int vy = height() - (target.y() + target.height());
    glViewport(vx, vy, target.width(), target.height());
    glEnable(GL_SCISSOR_TEST);
    glScissor(vx, vy, target.width(), target.height());
    float scale_x = 1.f;
    float scale_y = 1.f;
    if (frame_w_[ch] > 0 && frame_h_[ch] > 0) {
      const float fit = std::min(static_cast<float>(target.width()) / frame_w_[ch],
                                 static_cast<float>(target.height()) /
                                     frame_h_[ch]);
      scale_x = frame_w_[ch] * fit / target.width();
      scale_y = frame_h_[ch] * fit / target.height();
    }
    program_->bind();
    program_->setUniformValue("u_scale", QVector2D(scale_x, scale_y));
    program_->setUniformValue(
        "u_nv12", pending_format_[ch] == VideoFrameData::Format::kNV12 ? 1 : 0);
    program_->setUniformValue("u_ext_rgb", 0);
    program_->setUniformValue("u_uv_swap", uv_swap_[ch] ? 1 : 0);
    program_->setUniformValue("u_tex_y", 0);
    program_->setUniformValue("u_tex_u", 1);
    program_->setUniformValue("u_tex_v", 2);
    for (int i = 0; i < 3; ++i) {
      glActiveTexture(GL_TEXTURE0 + i);
      glBindTexture(GL_TEXTURE_2D, tex_[ch][i]);
    }
    if (vao_.isCreated()) vao_.bind();
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    if (vao_.isCreated()) vao_.release();
    glDisable(GL_SCISSOR_TEST);
    glViewport(0, 0, width(), height());
    if (pending_release_[ch]) {
      pending_release_[ch]();
      pending_release_[ch] = nullptr;
    }
    if (!logged_[ch] && qEnvironmentVariableIsSet("WEBRTC_UI_GL_DEBUG")) {
      logged_[ch] = true;
      std::fprintf(stderr, "VideoCanvasGL[%s]: draw ok\n",
                   ch == kLocal ? "local" : "remote");
    }
  }

  void LogLayout() {
    if (!qEnvironmentVariableIsSet("WEBRTC_UI_GL_DEBUG")) return;
    const QPoint origin = mapToGlobal(QPoint(0, 0));
    const QRect pip = PipVisible() ? PipRect() : QRect();
    if (last_logged_ && origin == last_origin_ && size() == last_size_ &&
        pip == last_pip_ && pip_enabled_ == last_pip_enabled_) {
      return;
    }
    last_logged_ = true;
    last_origin_ = origin;
    last_size_ = size();
    last_pip_ = pip;
    last_pip_enabled_ = pip_enabled_;
    std::fprintf(stderr,
                 "VideoCanvas[gl]: origin=%d,%d canvas=%dx%d main=%s "
                 "pip=%d,%d,%dx%d pipOn=%d active=%d/%d\n",
                 origin.x(), origin.y(), width(), height(),
                 (active_[kLocal] && !active_[kRemote]) ? "local"
                 : (active_[kRemote] && !active_[kLocal]) ? "remote"
                                                          : "pref",
                 pip.x(), pip.y(), pip.width(), pip.height(), pip_enabled_,
                 active_[kLocal], active_[kRemote]);
  }

  QOpenGLShaderProgram* program_ = nullptr;
  GLuint tex_[2][3] = {{0, 0, 0}, {0, 0, 0}};
  int tex_w_[2][3] = {{0, 0, 0}, {0, 0, 0}};
  int tex_h_[2][3] = {{0, 0, 0}, {0, 0, 0}};
  GLuint vbo_ = 0;
  QOpenGLVertexArrayObject vao_;

  EGLDisplay egl_display_ = EGL_NO_DISPLAY;
  EGLDisplay (*egl_get_current_display_)() = nullptr;
  __eglMustCastToProperFunctionPointerType (*egl_get_proc_address_)(
      const char*) = nullptr;
  EGLint (*egl_get_error_)() = nullptr;
  PFNEGLCREATEIMAGEKHRPROC egl_create_image_ = nullptr;
  PFNEGLDESTROYIMAGEKHRPROC egl_destroy_image_ = nullptr;
  void (*gl_image_target_texture_)(unsigned, void*) = nullptr;
  EGLImageKHR images_[2][3] = {{EGL_NO_IMAGE_KHR, EGL_NO_IMAGE_KHR,
                                EGL_NO_IMAGE_KHR},
                               {EGL_NO_IMAGE_KHR, EGL_NO_IMAGE_KHR,
                                EGL_NO_IMAGE_KHR}};
  bool dma_import_disabled_[2] = {false, false};
  bool dma_import_logged_[2] = {false, false};
  bool uv_swap_[2] = {false, false};
  std::function<void()> pending_release_[2];

  VideoFrameData pending_[2];
  bool has_pending_[2] = {false, false};
  VideoFrameData::Format pending_format_[2] = {
      VideoFrameData::Format::kI420, VideoFrameData::Format::kI420};
  int frame_w_[2] = {0, 0};
  int frame_h_[2] = {0, 0};
  bool has_tex_[2] = {false, false};
  bool active_[2] = {false, false};
  bool stale_[2] = {false, false};
  int stale_ms_[2] = {0, 0};
  bool logged_[2] = {false, false};
  Channel main_ = kRemote;
  bool pip_enabled_ = true;
  QString waiting_;

  bool last_logged_ = false;
  QPoint last_origin_;
  QSize last_size_;
  QRect last_pip_;
  bool last_pip_enabled_ = true;
};

VideoCanvas* CreateVideoCanvas(QWidget* parent, bool prefer_gl) {
  bool gl = prefer_gl &&
            qEnvironmentVariable("WEBRTC_UI_RENDER", "gl") != "sw";
  if (gl) {
    QSurfaceFormat fmt;
    fmt.setRenderableType(QSurfaceFormat::OpenGL);
    fmt.setVersion(3, 0);
    fmt.setProfile(QSurfaceFormat::CompatibilityProfile);
    QOpenGLContext probe;
    probe.setFormat(fmt);
    gl = probe.create();
  }
  if (gl) return new VideoCanvasGL(parent);
  return new VideoCanvasSW(parent);
}
