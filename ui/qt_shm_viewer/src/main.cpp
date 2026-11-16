#include <QApplication>
#include <QImage>
#include <QTimer>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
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

void WriteStats(const std::string& path, const ShmVideoSource::Stats& st) {
  if (path.empty()) return;
  char buf[512];
  std::snprintf(buf, sizeof(buf),
                "{\"width\":%d,\"height\":%d,\"source_fps\":%.2f,"
                "\"display_fps\":%.2f,\"skipped\":%llu,\"drops\":%llu,"
                "\"frames\":%llu,\"pending\":%d,\"stale\":%s,"
                "\"stale_ms\":%d}\n",
                st.width, st.height, st.source_fps, st.display_fps,
                static_cast<unsigned long long>(st.skipped),
                static_cast<unsigned long long>(st.writer_drops),
                static_cast<unsigned long long>(st.displayed_frames),
                st.pending, st.stale ? "true" : "false", st.stale_ms);
  std::ofstream f(path, std::ios::app);
  if (f) f << buf;
}

void PrintFinal(const ShmVideoSource::Stats& st) {
  std::fprintf(stderr,
               "qt_shm_viewer: frames=%llu source_fps=%.1f display_fps=%.1f "
               "skipped=%llu drops=%llu pending=%d stale=%d\n",
               static_cast<unsigned long long>(st.displayed_frames),
               st.source_fps, st.display_fps,
               static_cast<unsigned long long>(st.skipped),
               static_cast<unsigned long long>(st.writer_drops), st.pending,
               st.stale ? 1 : 0);
}

}  // namespace

int main(int argc, char* argv[]) {
  const std::string shm_name = ParseStr(argc, argv, "shm-name", "");
  const int target_frames =
      std::atoi(ParseStr(argc, argv, "frames", "0").c_str());
  const double timeout_s =
      std::atof(ParseStr(argc, argv, "timeout", "15").c_str());
  const std::string dump_path = ParseStr(argc, argv, "dump-ppm", "");
  const std::string title =
      ParseStr(argc, argv, "title", "SHM Video Viewer");
  const int render_fps = std::clamp(
      std::atoi(ParseStr(argc, argv, "render-fps", "60").c_str()), 1, 240);
  const int stale_ms = std::max(
      0, std::atoi(ParseStr(argc, argv, "stale-ms", "1000").c_str()));
  const std::string stats_json = ParseStr(argc, argv, "stats-json", "");
  const int stats_interval_ms = std::max(
      100, std::atoi(
               ParseStr(argc, argv, "stats-interval-ms", "1000").c_str()));
  if (shm_name.empty()) {
    std::fprintf(stderr,
                 "usage: qt_shm_viewer --shm-name /wc_video_remote_x "
                 "[--frames N] [--timeout S] [--dump-ppm path] [--title T] "
                 "[--render-fps 1-240] [--stale-ms MS] [--stats-json path] "
                 "[--stats-interval-ms MS]\n");
    return 2;
  }

  QApplication app(argc, argv);
  VideoWidget widget;
  widget.setWindowTitle(QString::fromStdString(title));
  widget.resize(960, 540);
  widget.show();

  ShmVideoSource source;
  source.set_stale_ms(stale_ms);
  source.Start(QString::fromStdString(shm_name));

  bool have_first = false;
  QTimer display_timer;
  display_timer.setInterval(std::max(1, 1000 / render_fps));
  QObject::connect(&display_timer, &QTimer::timeout, &app, [&] {
    QImage image;
    ShmVideoSource::Stats st;
    const bool got = source.TakeLatest(&image, &st);
    if (got) {
      if (!have_first) {
        have_first = true;
        if (!dump_path.empty()) {
          SavePpm(image, dump_path);
        }
      }
      widget.setFrame(image);
      widget.setStats(st.width, st.height, st.source_fps, st.display_fps,
                      st.skipped, st.writer_drops, st.displayed_frames);
    }
    widget.setStale(st.stale, st.stale_ms);
    if (target_frames > 0 &&
        static_cast<int>(st.displayed_frames) >= target_frames) {
      // 达标退出也写一次最终统计（两条退出路径一致）。
      WriteStats(stats_json, st);
      PrintFinal(st);
      app.exit(0);
    }
  });
  display_timer.start();

  QTimer stats_timer;
  if (!stats_json.empty()) {
    stats_timer.setInterval(stats_interval_ms);
    QObject::connect(&stats_timer, &QTimer::timeout, &app, [&] {
      ShmVideoSource::Stats st;
      source.SnapshotStats(&st);
      WriteStats(stats_json, st);
    });
    stats_timer.start();
  }

  QTimer::singleShot(static_cast<int>(timeout_s * 1000), &app, [&] {
    ShmVideoSource::Stats st;
    source.SnapshotStats(&st);
    WriteStats(stats_json, st);
    PrintFinal(st);
    const bool ok = target_frames > 0
                        ? static_cast<int>(st.displayed_frames) >= target_frames
                        : st.displayed_frames > 0;
    app.exit(ok ? 0 : 1);
  });

  const int rc = app.exec();
  display_timer.stop();
  stats_timer.stop();
  source.Stop();
  return rc;
}
