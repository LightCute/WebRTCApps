# qt_shm_viewer

读取后端 `webrtc_client-26-11-4` 写入的 POSIX SHM 视频环（紧凑 I420），
转 ARGB 后用 Qt Widget 显示。ABI 定义复用
`webrtc_client-26-11-4/src/media/shm_video_common.h`。

## 目录

```
qt_shm_viewer/
├── qt_shm_viewer.pro     # qmake 工程（保持在本目录，供 shadow build 引用）
├── src/                  # 全部手写源码
│   ├── main.cpp
│   ├── shm_video_reader.{h,cc}   # 读 SHM 环（加锁、索引、丢帧计数）
│   ├── shm_video_source.{h,cc}   # 独立线程读帧 + I420→ARGB，抛 QImage
│   └── video_widget.{h,cc}       # 显示 + 分辨率/FPS 叠加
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
# 无头自检：读 30 帧、dump 首帧 PPM、退出码 0
QT_QPA_PLATFORM=offscreen ./build/qt_shm_viewer \
    --shm-name /wc_video_remote_demo --frames 30 --timeout 12 \
    --dump-ppm /tmp/frame.ppm
```

参数：`--shm-name`（必填）、`--frames`（读到 N 帧退出，0=一直显示）、
`--timeout`（秒）、`--dump-ppm`、`--title`。

注意：当前设计为**单读者**，多个 viewer 同时读同一段会互相抢帧。
