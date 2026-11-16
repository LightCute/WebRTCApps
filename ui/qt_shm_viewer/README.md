# qt_shm_viewer

读取后端 `webrtc_client-26-11-4` 写入的 POSIX SHM 视频环（紧凑 I420），
转 ARGB 后用 Qt Widget 显示。ABI 定义复用
`webrtc_client-26-11-4/src/media/shm_video_common.h`。

## 目录

```
qt_shm_viewer/
├── qt_shm_viewer.pro     # qmake 工程（保持在本目录，供 shadow build 引用）
├── src/                  # 全部手写源码
│   ├── main.cpp                  # GUI 显示节拍（QTimer）+ 新参数
│   ├── shm_video_reader.{h,cc}   # 读 SHM 环（trylock、本地游标、跳过计数）
│   ├── shm_video_source.{h,cc}   # 独立线程：latest-image + 缓冲复用 + 滑动窗口统计
│   └── video_widget.{h,cc}       # 显示 + src/disp fps + NO SIGNAL 覆盖层
└── build/                # qmake/moc/编译产物（可整个删除后重建）
```

## 构建

```bash
mkdir -p build && cd build
qmake ../qt_shm_viewer.pro && make -j
# 产物：build/qt_shm_viewer
```

依赖 Qt5 core/gui/widgets + libyuv（`qt_shm_viewer.pro` 按架构自动选
`libyuv_x64.a` / `libyuv_arm64.a`）。

## 运行

```bash
./build/qt_shm_viewer --shm-name /wc_video_remote_demo
# 无头自检：显示 30 帧、dump 首帧 PPM、退出码 0
QT_QPA_PLATFORM=offscreen ./build/qt_shm_viewer \
    --shm-name /wc_video_remote_demo --frames 30 --timeout 12 \
    --dump-ppm /tmp/frame.ppm
```

参数：

| 参数 | 说明 |
|---|---|
| `--shm-name` | 必填，POSIX SHM 名 |
| `--frames N` | 显示 N 帧后退出；0 = 一直显示 |
| `--timeout S` | 总运行时间（秒） |
| `--render-fps R` | 显示节拍 1–240，默认 60；与源帧率解耦 |
| `--stale-ms MS` | 写端超过 MS 毫秒无新帧显示 NO SIGNAL，默认 1000；0=关闭 |
| `--stats-json PATH` | 周期写 JSON 快照（source_fps/display_fps/skipped/drops/frames/pending/stale/stale_ms）；`pending` 恒为 0/1，`stale_ms` 是距最近一次写端活动的毫秒数 |
| `--stats-interval-ms MS` | 快照间隔，默认 1000 |
| `--dump-ppm PATH` | 第一张**显示**帧写 PPM |
| `--title T` | 窗口标题 |

行为：

- 读者线程**显示节拍驱动**：GUI 取走上一张后才读下一帧；只保留一张最新图，
  不会积压 queued QImage。
- 源 30fps + `--render-fps 5`：只显示 5fps，中间帧计入 `skipped`，延迟有界。
- `fps` 是 1 秒滑动窗口：`src` 是写端发布帧率，`disp` 是本 viewer 实际显示帧率；
  `skip` 是本读者跳过的帧，`drop` 是写端 `dropped_frames`。源暂停超过 1 秒后
  fps 归零；恢复后约 1 秒内收敛到新值（不会用很久以前的样本）。
- `pending` 是待显示的最新图数量，本设计恒为 0/1（不会积压历史帧）。
- `video_off`/断流/daemon 退出：1 秒后画面变暗并显示 `NO SIGNAL`；恢复后自动清除。
- 支持**多读者**（ABI v2 广播环），多个 viewer 可同时读同一段，各自独立跳帧。
- 本地预览：后端空闲时 `video_on` 会创建 `/wc_video_local_<id>` 段；viewer 用
  `--shm-name /wc_video_local_<id>` 读取即可（`video_off` 后显示 NO SIGNAL）。
