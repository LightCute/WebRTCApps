#include <QApplication>
#include <QImage>
#include <QTimer>

#include <cstdio>
#include <cstdlib>
#include <string>

#include "shm_video_source.h"
#include "video_widget.h"

namespace {

std::string ParseStr(int argc, char* argv[], const char* name,
                     const std::string& def) {
  const std::string prefix = std::string("--") + name + "=";
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (a.rfind(prefix, 0) == 0) return a.substr(prefix.size());
    if (a == std::string("--") + name && i + 1 < argc) return argv[i + 1];
  }
  return def;
}

bool SavePpm(const QImage& image, const std::string& path) {
  if (image.isNull() || path.empty()) return false;
  const QImage rgb = image.convertToFormat(QImage::Format_RGB32);
  FILE* f = std::fopen(path.c_str(), "wb");
  if (f == nullptr) return false;
  std::fprintf(f, "P6\n%d %d\n255\n", rgb.width(), rgb.height());
  for (int y = 0; y < rgb.height(); ++y) {
    const auto* line =
        reinterpret_cast<const QRgb*>(rgb.constScanLine(y));
    for (int x = 0; x < rgb.width(); ++x) {
      const unsigned char px[3] = {
          static_cast<unsigned char>(qRed(line[x])),
          static_cast<unsigned char>(qGreen(line[x])),
          static_cast<unsigned char>(qBlue(line[x]))};
      std::fwrite(px, 1, 3, f);
    }
  }
  std::fclose(f);
  return true;
}

}  // namespace

int main(int argc, char* argv[]) {
  const std::string shm_name = ParseStr(argc, argv, "shm-name", "");
  const int target_frames = std::atoi(ParseStr(argc, argv, "frames", "0").c_str());
  const double timeout_s = std::atof(ParseStr(argc, argv, "timeout", "15").c_str());
  const std::string dump_path = ParseStr(argc, argv, "dump-ppm", "");
  const std::string title =
      ParseStr(argc, argv, "title", "SHM Video Viewer");
  if (shm_name.empty()) {
    std::fprintf(stderr,
                 "usage: qt_shm_viewer --shm-name /wc_video_remote_x "
                 "[--frames N] [--timeout S] [--dump-ppm path] [--title T]\n");
    return 2;
  }

  QApplication app(argc, argv);
  VideoWidget widget;
  widget.setWindowTitle(QString::fromStdString(title));
  widget.resize(960, 540);
  widget.show();

  ShmVideoSource source;
  source.set_target_frames(target_frames);

  QImage first_frame;
  bool have_first = false;
  QObject::connect(&source, &ShmVideoSource::frameReady, &widget,
                   [&](const QImage& image) {
                     if (!have_first) {
                       have_first = true;
                       first_frame = image;
                       if (!dump_path.empty()) {
                         SavePpm(image, dump_path);
                       }
                     }
                     widget.setFrame(image);
                     widget.setStats(source.last_width(), source.last_height(),
                                     source.fps(), source.drops(),
                                     source.frame_count());
                   });
  QObject::connect(&source, &ShmVideoSource::finishedFrames, &app,
                   [&] { app.exit(0); });

  QTimer::singleShot(static_cast<int>(timeout_s * 1000), &app, [&] {
    const int got = source.frame_count();
    const bool ok =
        target_frames > 0 ? got >= target_frames : got > 0;
    std::fprintf(stderr, "qt_shm_viewer: frames=%d fps=%.1f drops=%llu\n", got,
                 source.fps(),
                 static_cast<unsigned long long>(source.drops()));
    app.exit(ok ? 0 : 1);
  });

  source.Start(QString::fromStdString(shm_name));
  const int rc = app.exec();
  source.Stop();
  return rc;
}
