# 手动运行手册：嵌入式板卡（RK3588）

本手册对应 2026-11-24 的代码状态（SHM ABI v4 / DMA 握手 v4 /
`VideoCanvas` 单画布 / `mjpeg_gst_helper` 退出顺序修复）。

板卡信息：

| 项 | 值 |
|---|---|
| 地址 | `192.168.1.121` |
| 普通/音频用户 | `elf` / `elf` |
| root | `root` / `a` |
| 系统 | aarch64，Ubuntu 22.04，kernel 5.10，RK3588 |
| 显示 | GNOME Wayland，socket `/run/user/1000/wayland-0`（HDMI 1920×1080 + 内置屏 1024×600） |
| GPU | Mali-G610（Mesa Panfork），EGL/GLES 可用 |
| 音频 | PipeWire/Pulse 在 `elf` 的 `/run/user/1000` |
| 摄像头 | USB `/dev/video21`：MJPG 640/720/1080/2592@30；**640×480 只有 YUYV** |

**当前优化链路（默认开启）**：

```text
USB MJPG → mppjpegdec 硬解 → RGA NV16→NV12 → DMA-BUF 环（8 槽）
        → daemon MPP H.264 硬编（import fd）
接收：MPP 硬解 NV12 → SHM（回退）或 daemon DMA relay → UI 直接读 fd
UI：单画布 QOpenGLWidget + YUV 着色器；720p 本地走 EGL DMA-BUF 零拷贝
```

> **档位与链路**：640×480 在板卡上只能走 YUYV + WebRTC 软件采集（`mode=shm`）；
> 720p 及以上才走 helper（MJPG 硬解 + RGA + DMA）。验证硬件链路请显式设 720p。

---

## 0. 快速跑一次通话（推荐步骤）

板卡上：

```bash
cd /home/elf/wc_app

# 后端（自动带 GST/DMA/NV12 环境变量）
setsid --fork ./run_daemon.sh >/tmp/wc_daemon.out 2>&1 </dev/null

# UI：真机 Wayland（单画布 GL）
QT_QPA_PLATFORM=wayland WAYLAND_DISPLAY=wayland-0 \
  ./run_ui.sh --auto-connect >/tmp/wc_ui.out 2>&1 &
```

在 UI 里先做一次 **档位设置**（关键）：

```text
get_video_devices
set_video_device v4l2:usb-fc880000.usb-1.2
set_video_profile 1280 720 30     # 必须先设 720p，才会走 helper/DMA
video_on
```

PC 侧启动自己的 daemon + qt_console，双方注册（如 `pc01` / `board01`）后由
板卡 UI 呼叫 PC；PC 侧打开视频。

观察：

- 本地预览：1 秒内出画面；状态条 `本地 · DMA-BUF`，PiP 标签 `本地 · DMA`；
- 远端画面：流畅、无绿屏/撕裂；
- 板卡 CPU：daemon 0.2–0.6 核、helper 0.05–0.2 核、UI 0.3–0.5 核（720p）。

板卡日志应出现：

```text
Video source created ... mode=dmabuf
HelperVideoCapturer: first DMA-BUF frame 1280x720 slot=0
HelperVideoCapturer: consumer 0 received 8 dma fds ...
DmaBufSource: consumer=1 slots=8 1280x720 stride=1280 ver=720 fmt=3
VideoCanvasGL: GL renderer Mali-G610 (Panfrost)
```

---

## 0.1 桌面图标一键启动（板卡真机）

桌面上有 **「启动 WebRTC 通话」** 图标（`~/Desktop/WC-App.desktop`），双击即可：

1. 启动 `webrtc_engine_main`（`/tmp/wc_app.sock`）；
2. 等 socket 就绪后，前台启动 Wayland 下的 `qt_console --auto-connect`；
3. **关闭 UI 窗口 = 停整套**：UI 先给 daemon 发 `quit`，等它退出后再关窗；
4. 如果 UI 被 `kill -9`/崩溃，启动器在 UI 退出后兜底停 daemon、清 socket；
5. 已经在运行时再点图标：只提示“已在运行”，不会起第二套。

脚本与日志：

```text
/home/elf/wc_app/wc_app.sh        # 图标入口（单实例锁）
/home/elf/wc_app/logs/daemon.log  # 后端日志（保留 5 份）
/home/elf/wc_app/logs/ui.log      # UI 日志（保留 5 份）
```

手动/自动化运行时注意：`gtk-launch` 是同步阻塞的（会一直等应用退出），
通过 SSH 验证时用：

```bash
setsid --fork env DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus \
  XDG_RUNTIME_DIR=/run/user/1000 gtk-launch wc-app
# 或直接：setsid --fork ./wc_app.sh >/tmp/wc_launch.out 2>&1 </dev/null
```

---

## 0.2 本机（PC）桌面图标一键启动

桌面上有 **「启动 WebRTC 通话（PC）」** 图标（`~/Desktop/wc-app-pc.desktop`），
Exec 指向仓库内 `deploy/pc/wc_app.sh`：

1. 启动 `out/webrtc_client_x64/webrtc_engine_main`（`/tmp/wc_app.sock`，
   `--env_file=<项目>/.env`）；
2. 前台运行 `apps/ui/qt_console/build/qt_console --auto-connect
   --quit-daemon-on-exit`；
3. 关闭窗口即停整套（UI 先发 `quit`，最多等 1.5s）；
4. UI 被 `kill -9`/崩溃时，启动器兜底停 daemon；
5. 已在运行时再点图标只提示“已在运行”。

日志：`${XDG_STATE_HOME:-~/.local/state}/wc-app/logs/{daemon,ui}.log`（保留 5 份）。

```bash
# 终端等价启动（不要把常驻进程放在前台阻塞 SSH）
setsid --fork ./deploy/pc/wc_app.sh >/tmp/wc_launch.out 2>&1 </dev/null
```

---

## 0.3 日志栏 / 配置页 收起展开（小屏适配）

会话栏（socket/断开 与 信令/DC/视频/音频/扬声 chips 的同一行）右侧有：

- **「日志」**：收起/展开底部事件日志 + 原始命令台（快捷键 **F9**）；
- **「配置」**：收起/展开连接/视频/音频/诊断四页（快捷键 **F10**）。

规则：

| 模式 | 默认 |
|---|---|
| 板卡紧凑（屏幕 <1280×800，如 1024×600） | **两个都收起**，视频满屏 |
| PC 普通 | 两个都展开 |

- 每次启动恢复默认，不记忆上次状态；
- 收起只影响布局，不影响采集/通话/编码；
- 都收起时视频画布独占窗口，适合板卡小屏。

---

## 1. 部署目录与更新

### 1.1 目录

```
/home/elf/wc_app/
├── webrtc_engine_main         # 后端 daemon（arm64，H.264/H.265）
├── mjpeg_gst_helper           # GStreamer MPP JPEG 硬解 + RGA + DMA helper（板内原生编译）
├── webrtc_engine_smoke        # 冒烟
├── webrtc_engine_validation_test
├── shm_probe / shm_slot_test  # SHM 读帧 / 槽位测试
├── qt_console                 # 控制台 UI（arm64，GPU 渲染）
├── qt_shm_viewer              # 仅读 SHM 的 viewer（arm64）
├── signaling_server           # 板内本地信令（本地信令用例才需要）
├── .env                       # 云信令/云端 TURN
├── run_daemon.sh / run_ui.sh
└── ui_rk                      # 旧生产 UI（可选）

/home/elf/wc_test/test/        # 整套 Python 测试（paths.py 支持 WC_* 覆盖）
/home/elf/wc_src/              # helper / signaling_server 源码（重启不丢）
```

### 1.2 更新板卡二进制（本机执行）

```bash
cd /home/light/webrtc/checkout/src

scp out/webrtc_client_arm64/webrtc_engine_main \
    out/webrtc_client_arm64/webrtc_engine_smoke \
    out/webrtc_client_arm64/webrtc_engine_validation_test \
    out/webrtc_client_arm64/shm_probe \
    out/webrtc_client_arm64/shm_slot_test \
    root@192.168.1.121:/home/elf/wc_app/

scp apps/ui/qt_console/build-arm64/qt_console \
    apps/ui/qt_shm_viewer/build-arm64/qt_shm_viewer \
    root@192.168.1.121:/home/elf/wc_app/

ssh root@192.168.1.121 '
  cd /home/elf/wc_app &&
  chown elf:elf * .env &&
  chmod +x webrtc_engine_main webrtc_engine_smoke \
           webrtc_engine_validation_test shm_probe shm_slot_test \
           qt_console qt_shm_viewer mjpeg_gst_helper \
           run_daemon.sh run_ui.sh signaling_server &&
  chmod 644 .env'
```

> `Text file busy`：先停旧进程，或上传 `.new` 后 `mv` 覆盖。

### 1.3 板内编译 helper（源码改动后）

依赖：`g++`、`libgstreamer1.0-dev`、`libgstreamer-plugins-base1.0-dev`、`librga`。

把以下文件放到板卡 `/home/elf/wc_src/mjpeg_probe/`：

```
mjpeg_gst_helper.cc
gst_helper_protocol.h
gst_dma_protocol.h
media/gst_dma_ack.h
media/rockchip/gst_dma_ack.cc
dma_buf_pool.h
dma_buf_pool.cc
media/rockchip/dma_buf_pool.h        # dma_buf_pool.cc 里按这个路径 include
media/rockchip/rga_headers/drmrga.h
media/rockchip/rga_headers/rga.h
rtc_base/logging.h                   # 最小 shim（dma_buf_pool 用 RTC_LOG）
```

`rtc_base/logging.h` 最小 shim：

```cpp
#ifndef RTC_BASE_LOGGING_SHIM_H_
#define RTC_BASE_LOGGING_SHIM_H_
#include <iostream>
#define LS_INFO 0
#define LS_WARNING 1
#define LS_ERROR 2
#define RTC_LOG(sev) std::cerr << "[helper] " << #sev << ": "
#endif
```

编译安装：

```bash
cd /home/elf/wc_src/mjpeg_probe &&
cp dma_buf_pool.h media/rockchip/dma_buf_pool.h &&
g++ -O2 -std=c++17 -I. -Imedia -Imedia/rockchip \
  mjpeg_gst_helper.cc media/rockchip/gst_dma_ack.cc dma_buf_pool.cc \
  $(pkg-config --cflags --libs gstreamer-1.0 gstreamer-app-1.0 gstreamer-video-1.0) \
  -ldl -lrga -lpthread -o mjpeg_gst_helper &&
cp -f mjpeg_gst_helper /home/elf/wc_app/mjpeg_gst_helper &&
chmod +x /home/elf/wc_app/mjpeg_gst_helper
```

> **一定要保留的修复**：`Cleanup()` 必须先 `gst_element_set_state(NULL)` 并
> `gst_element_get_state()` 等到 NULL，再释放 DMA 池。顺序反了会在快速切档时
> 触发 `rga_mm: dst channel map job buffer failed` + 内核 Oops（板卡失联）。

### 1.4 部署测试树（可选，手动跑用例时）

```bash
cd /home/light/webrtc/checkout/src/apps/webrtc_client-26-11-4
tar czf /tmp/wc_test_bundle.tgz --exclude='__pycache__' --exclude='_archive' test
scp /tmp/wc_test_bundle.tgz root@192.168.1.121:/tmp/
ssh root@192.168.1.121 '
  mkdir -p /home/elf/wc_test &&
  tar xzf /tmp/wc_test_bundle.tgz -C /home/elf/wc_test &&
  chown -R elf:elf /home/elf/wc_test'
```

测试环境变量（板卡上跑用例时统一导出）：

```bash
export WC_OUT_DIR=/home/elf/wc_app
export WC_ENGINE=/home/elf/wc_app/webrtc_engine_main
export WC_SHM_PROBE=/home/elf/wc_app/shm_probe
export WC_SIGNAL_BIN=/home/elf/wc_app/signaling_server
export WC_UI_CONSOLE=/home/elf/wc_app/qt_console
export WC_VIEWER=/home/elf/wc_app/qt_shm_viewer
export WC_ENV_FILE=/home/elf/wc_app/.env
export WEBRTC_CAPTURE_BACKEND=gst
export WEBRTC_GST_HELPER=/home/elf/wc_app/mjpeg_gst_helper
export WEBRTC_GST_DMABUF=1
export WEBRTC_REMOTE_DMABUF=1
export SUDO_PASS=elf
```

---

## 2. 启动后端

```bash
cd /home/elf/wc_app

# 前台（调试）
./run_daemon.sh

# 后台（推荐）
setsid --fork ./run_daemon.sh >/tmp/wc_daemon.out 2>&1 </dev/null
```

`run_daemon.sh` 会：root 自动切 `elf`；设 `XDG_RUNTIME_DIR=/run/user/1000`；
默认带 `WEBRTC_CAPTURE_BACKEND=gst`、`WEBRTC_GST_HELPER=$DIR/mjpeg_gst_helper`、
`WEBRTC_GST_DMABUF=1`、`WEBRTC_REMOTE_DMABUF=1`；socket `/tmp/wc_app.sock`、
log `/tmp/wc_app_logs`。

等价显式命令：

```bash
env XDG_RUNTIME_DIR=/run/user/1000 \
  WEBRTC_CAPTURE_BACKEND=gst \
  WEBRTC_GST_HELPER=/home/elf/wc_app/mjpeg_gst_helper \
  WEBRTC_GST_DMABUF=1 WEBRTC_REMOTE_DMABUF=1 \
  /home/elf/wc_app/webrtc_engine_main \
  --socket_path=/tmp/wc_app.sock \
  --env_file=/home/elf/wc_app/.env --log_dir=/tmp/wc_app_logs
```

**不要设置** `WEBRTC_MPP_I420=1`（NV12 是主路径）。

### 2.1 检查后端

```bash
ls -l /tmp/wc_app.sock
ps -eo pid,ppid,etime,args | grep -E 'webrtc_engine_main|mjpeg_gst_helper' | grep -v grep
ls -lt /tmp/wc_app_logs | head
tail -50 /tmp/wc_app_logs/$(ls -t /tmp/wc_app_logs | head -1)
```

启动并开视频后应看到：

```text
Video source created ... mode=dmabuf
HelperVideoCapturer: first DMA-BUF frame 1280x720 slot=0
HelperVideoCapturer: consumer 0 received 8 dma fds ...
```

辅助日志（每秒一条）：

```text
HelperVideoCapturer fps=...
MppEncoder input fps=...
MppEncoder SetRates bps=... fps=...
ShmVideoSink[local/remote] fps=...
RemoteVideoCounter fps=...
```

---

## 3. 启动 UI

### 3.1 有屏幕（Wayland，推荐）

```bash
cd /home/elf/wc_app
QT_QPA_PLATFORM=wayland WAYLAND_DISPLAY=wayland-0 \
  ./run_ui.sh --auto-connect
```

日志应出现：

```text
VideoStage render backend gl canvas pip true build 2026-11-23-canvas
VideoCanvasGL: GL renderer Mali-G610 (Panfrost)
VideoCanvasGL[local]: draw ok
DmaBufSource: consumer=1 slots=8 1280x720 stride=1280 ver=720 fmt=3
```

交叉编译产物必须确认 **不依赖 libmali**（否则 Wayland 下 EGL 被劫持，
日志出现 `qt.qpa.wayland: Failed to initialize EGL display 3008` 并退回软件渲染）：

```bash
readelf -d apps/ui/qt_console/build-arm64/qt_console | grep libmali   # 应无输出
apps/ui/qt_console/build_arm64.sh                                     # 重新构建（自动剔除并校验）
```

- 强制软件渲染：`WEBRTC_UI_RENDER=sw ./run_ui.sh --auto-connect`
- 强制 SHM（不走 DMA）：`WEBRTC_UI_VIDEO_MODE=shm ...`
- 调试 GL/布局：`WEBRTC_UI_GL_DEBUG=1 ...`
  （打印 `VideoCanvas[gl]: origin=... canvas=... pip=...` 与 `GL output avg`）
- 禁用 PiP：`WEBRTC_UI_DISABLE_PIP=1`

事件日志筛选为 **全部 / 连接 / 信令 / DC / 媒体 / 错误**；DC 分类包含
`data_channel.*`、远端设备控制 `remote_*`、机器人 `robot_*` 与 `dc.control/dc.robot`。
10Hz 机器人心跳默认不逐条打印，设 `WEBRTC_ROBOT_DEBUG=1` 可逐帧输出。

状态条会显示 `SHM/DMA-BUF` 与 `OpenGL/软件`；某一路停流时该路清空，
DMA 源断开会自动重连（状态条显示 `DMA-BUF · 重连中`，保留最后一帧）。

### 3.2 无头 / 性能测试（offscreen）

```bash
cd /home/elf/wc_app
./run_ui.sh --auto-connect
# 或
setsid --fork ./run_ui.sh --auto-connect >/tmp/wc_ui.out 2>&1 </dev/null
```

offscreen 没有 GL 上下文，会退回软件渲染（`VideoStage: OpenGL unavailable,
software`），属正常。

---

## 4. 验证通话与媒体

### 4.1 通过 UI

1. 打开 `qt_console`；socket `/tmp/wc_app.sock`；
2. 注册名（如 `board01`），服务端 `120.79.210.6:8888`；
3. roster 出现对端后选中呼叫；
4. 视频页：选 USB Camera → **设 720p** → `video_on`；音频页 `audio_on`；
5. 观察本地预览、远端画面、状态栏 fps/rtt。

### 4.2 手动 IPC（不依赖 UI）

```bash
nc -U /tmp/wc_app.sock
```

```text
peer_connection_status
register board01
get_roster
get_video_devices
set_video_device v4l2:usb-fc880000.usb-1.2
set_video_profile 1280 720 30
video_on
get_video_status
get_video_render local
get_video_render remote
set_video_stats on 1000
audio_on
quit
```

`video_render` 应看到：

```json
"mode":"dmabuf", "format":"NV12", "dma_socket":"/tmp/wc_gst_...dma"
```

远端（收到对端视频后）：

```json
"mode":"dmabuf", "dma_socket":"/tmp/wc_remote_<pid>.dma"
```

### 4.3 CPU 采样

```bash
cd /home/elf/wc_test
python3 test/perf/perf_pipeline_cpu.py --seconds 6 --pss --shm
```

参考（720p 单流）：

| 进程 | 参考 CPU |
|---|---:|
| webrtc_engine_main | 0.2–0.6 核 |
| mjpeg_gst_helper | 0.05–0.2 核 |
| qt_console | 0.1–0.5 核（GL） |
| qt_console（软件渲染） | ~1.0 核 |

UI 接近 1 核：检查是否退回软件渲染（日志无 `GL renderer`）。

### 4.4 黑屏/发绿取证（不依赖截图）

1. `WEBRTC_UI_GL_DEBUG=1` 看 `VideoCanvas[gl]: ... active=1/1` 与
   `VideoCanvasGL[local/remote]: draw ok`：
   - 有 `draw ok` 但屏幕黑 → 窗口合成问题；
   - `active` 一直 0 → 数据源/视图未激活。
2. 读 SHM 段算 Y 均值（`test/perf/shm_mean.py`）；正常约 100–150。
3. 接收端对 `wc_video_remote_*` 做同样计算，判断是传输还是 UI。
4. 摄像头原始帧：

```bash
timeout 8 gst-launch-1.0 v4l2src device=/dev/video21 num-buffers=2 \
  ! image/jpeg,width=1280,height=720 ! jpegparse ! mppjpegdec \
  ! video/x-raw,format=NV16 ! videoconvert ! video/x-raw,format=GRAY8 \
  ! filesink location=/tmp/frame.gray
```

### 4.5 真实屏幕抓屏（板卡，root）

mutter 不支持 grim/x11grab，用 `kmsgrab` 抓合成后的画面：

```bash
ffmpeg -hide_banner -loglevel error -f kmsgrab -i /dev/dri/card0 \
  -frames:v 1 -vf hwdownload,format=bgr0 /tmp/shot.png
```

按 UI 日志的 `origin/canvas/pip` 裁剪（注意 pip 是画布内坐标，要加 origin）：

```bash
# 例：origin=85,168 canvas=982x677 pip=711,518,255x143
ffmpeg -i /tmp/shot.png -vf "crop=982:677:85:168,format=gray,scale=1:1" \
  -f rawvideo -pix_fmt gray - | od -An -tu1        # 主画面均值
ffmpeg -i /tmp/shot.png -vf "crop=255:143:796:686,format=gray,scale=1:1" \
  -f rawvideo -pix_fmt gray - | od -An -tu1        # PiP 均值
```

均值通常 50–150；接近 0 才是真黑。

---

## 5. 专项手动验收（S1–S4 + 长稳）

以下用例都在板卡上（先按 1.4 部署测试树并导出环境变量）。

### 5.1 S1 切档压力

```bash
cd /home/elf/wc_test
SUDO_PASS=elf WEBRTC_CAPTURE_BACKEND=gst \
WEBRTC_GST_HELPER=/home/elf/wc_app/mjpeg_gst_helper \
WEBRTC_GST_DMABUF=1 \
python3 test/media/video/stress/profile_switch_stress_test.py
```

- 先 MJPG 档（720/1080/2592）×30 次，再 640↔720↔1080↔2592 混合 8 次；
- 判定：helper 峰值/结束 =1、无 >2s 并存、无 OOM、切回 720p 后 fps>5、
  daemon 存活；
- 参考输出：

```text
helper 峰值=1 结束=1 最长并存=0.0s
helper CPU 峰值=0.41s RSS 峰值=95MB CMA 最大下降=1MB
切档后 helper fps=30.9 daemon alive=True OOM=0
profile switch stress ok
```

### 5.2 S2 helper 生命周期

```bash
python3 test/media/video/stress/helper_lifecycle_test.py
```

kill helper ×3 应自动重启且 fps 恢复；第 4 次不再重启、daemon 不崩、
fd 不增长、无数据段残留。

### 5.3 S3 链路回退矩阵（PC 上执行，操作板卡 daemon）

```bash
cd /home/light/webrtc/checkout/src/apps/webrtc_client-26-11-4
export WC_BOARD_BIN=/home/elf/wc_app/webrtc_engine_main

run_s3() {  # $1=组名  $2=CAPTURE  $3=CODEC  $4=DMABUF
  echo "=== $1 ==="
  WC_CAPTURE=$2 WC_VIDEO_CODEC=$3 WC_GST_DMABUF=$4 \
  python3 test/perf/perf_cross_params.py --transport relay \
    --profiles 1280x720@30 --bitrates 1500 --direction board \
    --warmup 3 --window 8 --out /tmp/s3_$1.json
}
run_s3 A_webrtc_vp8     webrtc vp8      0
run_s3 B_webrtc_h264mpp webrtc h264_mpp 0
run_s3 C_gst_shm_h264   gst    h264_mpp 0
run_s3 D_gst_dma_h264   gst    h264_mpp 1
```

实测帧率要看 daemon 日志 `RemoteVideoCounter fps=`，不是终端里的 `30fps`
（那是请求值）：

```bash
# PC 接收侧
ls -t /tmp/wc_cross_pc_logs/*.log | head -1 | xargs grep -h "RemoteVideoCounter"
# 板卡接收侧
ssh root@192.168.1.121 "ls -t /tmp/wc_cross_logs/*.log | head -1 | xargs grep -h RemoteVideoCounter"
```

参考板卡 daemon CPU（720p）：A 147% → B 56% → C 37% → **D 16%**。

### 5.4 S4 真实屏幕验收

手动步骤：

1. 板卡起 daemon + Wayland UI（`WEBRTC_UI_GL_DEBUG=1`），PC 起 daemon + UI；
2. 双方注册、PC 呼叫板卡；
3. 板卡设 720p → `video_on`；PC `video_on`；
4. 依次截图：仅本地（通话前）、双流、仅远端（板卡 `video_off`）、挂断；
5. 用 4.5 的裁剪命令算均值。

参考（板卡 canvas 982×677）：

| 场景 | 主画面 | PiP |
|---|---:|---:|
| 仅本地 | 122 | — |
| 双流 | 131 | 131 |
| 仅远端 | 131 | — |
| 挂断 | 2 | — |

> 交换按钮只在 UI 点击；Wayland 下没有输入注入工具，未做自动点击验证，
> 交换只是主/PiP 坐标翻转（双流截图已证明两路都能渲染）。

### 5.5 持久性测试（PC 上执行）

```bash
cd /home/light/webrtc/checkout/src/apps/webrtc_client-26-11-4
export WC_BOARD_BIN=/home/elf/wc_app/webrtc_engine_main

# host 720p 30 分钟
python3 test/perf/perf_soak.py --transport host \
  --profile 1280x720@30 --bitrate 1500 --minutes 30 --interval 30 \
  --out test/perf/results/$(date +%F)/soak_host_720p_30min.json

# relay 640p / 720p 观察
python3 test/perf/perf_soak.py --transport relay \
  --profile 640x480@30 --bitrate 500 --minutes 10
```

判定：两端进程存活、末段 fps 中位数 ≥20、helper 全程 1 个且 RSS 增长 ≤50MB、
无掉线。参考 30 分钟结果：双向 30fps、helper RSS 32MB 恒定、`dmesg` 无 RGA/Oops。

---

### 5.6 业务控件黑盒（连接/视频/音频/诊断）

四个套件 + 覆盖率检查（PC 本地）：

```bash
cd /home/light/webrtc/checkout/src/apps/webrtc_client-26-11-4
python3 test/ui/controls/coverage_test.py
python3 test/ui/controls/controls_connection_test.py
python3 test/ui/controls/controls_video_test.py
python3 test/ui/controls/controls_audio_test.py
python3 test/ui/controls/controls_diagnostics_test.py
```

PC ↔ 板卡（relay / auto）：

```bash
export WC_BOARD_BIN=/home/elf/wc_app/webrtc_engine_main
WC_UI_CROSS=1 WC_TRANSPORT=relay python3 test/ui/controls/controls_video_test.py
WC_UI_CROSS=1 WC_TRANSPORT=auto  python3 test/ui/controls/controls_video_test.py
# 其余三个套件同理
```

板卡本地（UI 在板上跑，本地双 daemon）：

```bash
cd /home/elf/wc_test
export WC_OUT_DIR=/home/elf/wc_app WC_ENGINE=/home/elf/wc_app/webrtc_engine_main \
  WC_SHM_PROBE=/home/elf/wc_app/shm_probe \
  WC_SIGNAL_BIN=/home/elf/wc_app/signaling_server \
  WC_UI_CONSOLE=/home/elf/wc_app/qt_console \
  WC_ENV_FILE=/home/elf/wc_app/.env QT_QPA_PLATFORM=offscreen
export WC_SPEAKER_REENABLE_FAIL=1   # 板卡重新开扬声器会失败，断言“失败有反馈”
python3 test/ui/controls/controls_connection_test.py
python3 test/ui/controls/controls_video_test.py
python3 test/ui/controls/controls_audio_test.py
python3 test/ui/controls/controls_diagnostics_test.py
```

说明：脚本用 `softexpect` 批量断言，失败会打印 `SOFTFAIL line=N ...` 并继续，
最终退出码 5；套件会把它汇总为 FAIL。控件清单见
`test/ui/common/control_manifest.py`（业务控件 59 个）。

### 5.7 远端设备控制（PC → 板卡摄像头/音频）

前置：
- 板卡运行新版 UI（`wc_app.sh` 已带 `WEBRTC_UI_REMOTE_AGENT=1`、`WEBRTC_UI_REMOTE_PAGE=0`）；
- PC UI 与板卡 daemon 已注册并建立通话。

步骤：
1. PC UI 打开「远端设备」页，确认设备/档位/状态出现；
2. 选择板卡摄像头（如 Synthetic），选档位后点「应用档位」；
3. 开/关视频、开/关音频、切换输入/输出设备；
4. 板卡本地切换摄像头/档位后，PC 页设备和档位下拉应自动刷新；
5. 板卡诊断页关闭「允许远端控制」，PC 页再操作应显示 denied；
5. 板卡本地开关视频/音频、插拔摄像头后 PC 页自动刷新。

自动化：

```bash
python3 test/ui/remote/remote_controller_test.py   # PC UI + 假 agent
python3 test/ui/remote/remote_agent_test.py        # 板卡 UI agent + 假 controller
python3 test/ui/remote/remote_ui_e2e_test.py       # 双 UI 冒烟
python3 test/ui/controls/controls_remote_test.py   # 控件矩阵
WC_TRANSPORT=relay python3 test/ui/remote/remote_cross_test.py
WC_TRANSPORT=auto  python3 test/ui/remote/remote_cross_test.py
```

### 5.8 机器人键盘串口输出（PC WASD → 板卡 /dev/ttyS9）

架构：PC UI 监听 WASD → `data_channel_msg({"robot":...})` →
DC → 板卡 UI RobotAgent → termios → `/dev/ttyS9`。daemon 不改。

板卡环境（启动器已设置）：

| 变量 | 值 |
|---|---|
| `WEBRTC_UI_ROBOT_AGENT` | `1` |
| `WEBRTC_ROBOT_TTY` | `/dev/ttyS9`（默认） |
| `WEBRTC_ROBOT_BAUD` | `115200`（默认） |
| `WEBRTC_ROBOT_CONFIG` | `/home/elf/wc_app/robot.json`（可选） |

默认帧（可在 robot.json 覆盖）：

```
M {x} {z}\n     # x/z = -1000..1000
S\n             # 停止
```

手工步骤：
1. PC UI「远端设备」页勾选「启用键盘控制 (WASD)」；
2. 按住 W，串口应持续输出 `M 300 0`（默认速度 30%，10Hz）；
3. 松开 W，立即输出 `S`；
4. W+A 输出 `M 300 300`；
5. 空格或「急停」按钮：输出 `S` 并取消启用；
6. 关闭启用/窗口失焦/挂断：输出 `S`；
7. 板卡 300ms 收不到指令会自动输出 `S`；
8. PC 800ms 收不到板卡 ack 会显示“板卡无响应”并停止键盘控制；
9. 事件日志「DC」分类可看到 `dc.robot`：按下/松开 W、发送 move、ack、收到 stop、
   串口打开/错误；板卡 daemon 日志仍有 `DataChannel onMessage: {"robot":...}`。

自动化（pty 假串口，不需要真底盘）：

```bash
python3 test/ui/robot/robot_serial_e2e_test.py
```

真串口人工确认：用逻辑分析仪或底盘调试口观察 `/dev/ttyS9`；
自动化不驱动轮子。

## 6. 停止与清理

```bash
# 按 comm 精确匹配，避免 pkill 自杀
for p in /proc/[0-9]*; do
  c=$(cat "$p/comm" 2>/dev/null)
  case "$c" in
    webrtc_engine_m|mjpeg_gst_helpe|qt_console) kill -9 "${p#/proc/}" ;;
  esac
done
rm -f /tmp/wc_app.sock /tmp/wc_gst_*.dma /tmp/wc_remote_*.dma
rm -f /dev/shm/wc_*
```

> 当前已知 minor：daemon/relay 退出后可能残留 `wc_remote_dma_*.ack`，
> helper 被 SIGKILL 后残留 `wc_gst_*.ack`；不影响功能，清理时一并删掉即可。

---

## 7. H.264 / H.265

- **H.264**：MPP 硬编/硬解（板卡）+ OpenH264 软编/软解（PC），已验证；
- **H.265**：板卡 MPP 硬编/硬解；PC 用 **libx265 软编 + FFmpeg hevc 软解**，
  板卡↔PC 双向已验证；
- 默认 H265 优先，协商不到/后端不可用回退 H264；
  - PC：`WEBRTC_VIDEO_CODEC=h265`（默认 auto 已含 H265）；
  - 板卡：默认 H265；`WEBRTC_PREFER_CODEC=h264` 可强制 H264；
- H265 SDP 格式两端必须**完全一致**：`H265/90000` + `tx-mode=SRST`，
  level 列表 `186,93,120,123,150,153,156,180,183`（186 优先）。
  WebRTC 协商 answer 的 level 取 `min(本地, 对端 offer)`，解码器工厂又按
  `name+parameters` 精确匹配；少一个 level 就会在通话中途开视频（reoffer）
  后退回 `NullVideoDecoder`（表现为黑屏、`frames_decoded=0`）。
  统一入口：`src/media/h265/h265_format.h` 的 `H265SdpFormats()`，
  PC 与板卡 `MppH265Formats()` 共用；
- PC 构建需要 `libavcodec-dev libavutil-dev`（头文件）；运行期通过
  `dlopen(libavcodec.so.62)` 加载宿主 FFmpeg，避免与 WebRTC 静态 FFmpeg 冲突；
- 视频格式为 **NV12**（发送 RGA 输出、接收解码直传、UI 着色器直接采样）；
- **本端视频关也能收远端视频**：caller 会自动加入 recvonly 视频 transceiver；
  若仍看不到远端画面，先确认通话 SDP 含 `m=video`，再查 `video_render(remote)` 的 ready。

PC H265 构建（一次性）：

```bash
sudo apt install libavcodec-dev libavutil-dev libswscale-dev
apps/webrtc_client-26-11-4/scripts/setup_ffmpeg_h265_headers.sh
# out/webrtc_client_x64/args.gn 需有 rtc_use_h265 = true
ninja -C out/webrtc_client_x64 webrtc_engine_main
```

H265 测试：

```bash
# PC↔PC（H265 1280x720 + H264 回退）
python3 test/media/video/h265_test.py

# PC↔板卡双向，1280x720 与 2592x1944
python3 test/perf/h265_cross_test.py
WC_TRANSPORT=auto python3 test/perf/h265_cross_test.py

# 首次通话双方视频都关，通话中由板卡开视频（reoffer）：PC 必须直接出画面
python3 test/media/video/h265_reoffer_test.py
```

排查 reoffer 黑屏：看 PC 日志的
`VideoReceiveStream2 ... H265 codec_params: {level-id: ...}` 与是否有
`NullVideoDecoder`；answer 的 level 应能在两端 `H265SdpFormats()` 中找到。

实测（i5-12490F）：640/720/1080 约 30/28/30fps，2592×1944 PC 编码约
19–23fps、PC 软解约 15fps；帧率按实际发送，不静默降档。

---

## 8. 常见问题

| 现象 | 处理 |
|---|---|
| `pa_context_connect() failed` | 没用 `elf` 或没设 `XDG_RUNTIME_DIR=/run/user/1000` |
| UI 连不上 daemon | socket 不一致；`ls -l /tmp/wc_app.sock` |
| `Failed to initialize EGL display 3001/3008` | 二进制 DT_NEEDED 含 libmali；用 `apps/ui/qt_console/build_arm64.sh` 重新构建，并 `readelf -d ... | grep libmali` 确认无输出 |
| `ABI mismatch` | daemon/helper/UI 版本不一致（SHM v4 / DMA v4） |
| 本地预览黑屏 | 看 `Local DMA preview started` / `DmaBufSource consumer=`；helper 是否存在 |
| 640×480 没有 DMA/helper | 正常：该档只有 YUYV，走软件采集（`mode=shm`）；用 720p 验证 |
| 2592 画面偏色/发绿 | UV 偏移非页对齐，走纹理上传回退（正常） |
| 快速切档后板卡失联（ping 通、ssh 卡） | 查 `journalctl -k -b -1 \| grep -E 'rga_mm\|rga_job\|Oops'`；确认 helper 已用“先停 pipeline 再释放 DMA 池”的版本；只能硬件复位 |
| `rga_mm: dst channel map job buffer failed` | 同上，helper `Cleanup()` 顺序错误 |
| 摄像头打不开/被占用 | 同一摄像头不能被两个 daemon 同时独占 |
| relay 重呼失败 | 云端 coturn 残留 allocation，等待过期或重启 coturn |
| 更新二进制 `Text file busy` | 先停旧进程，或上传 `.new` 后 `mv` 覆盖 |

---

## 9. 链路回退开关（启动前环境变量）

| 环境变量 | 取值 | 作用 |
|---|---|---|
| `WEBRTC_CAPTURE_BACKEND` | `gst`（默认）/`webrtc` | gst=helper；webrtc=旧 V4L2 采集 |
| `WEBRTC_GST_DMABUF` | `1`（默认）/`0` | 1=DMA-BUF；0=helper SHM |
| `WEBRTC_VIDEO_CODEC` | `auto`（默认）/`h264_mpp`/`h264_sw`/`vp8` | 强制 MPP / 软件 H264 / VP8 |
| `WEBRTC_MPP_I420` | `0`（默认）/`1` | 0=NV12 import；1=I420 CPU 拷贝 |
| `WEBRTC_UI_RENDER` | `gl`（默认）/`sw` | UI GL 或软件渲染 |
| `WEBRTC_REMOTE_DMABUF` | `1`（默认）/`0` | 远端 DMA relay 或 SHM |

示例（全软件基线）：

```bash
WEBRTC_CAPTURE_BACKEND=webrtc WEBRTC_VIDEO_CODEC=vp8 ./run_daemon.sh
```

> 采集/编码开关在创建 source/编码器时读取，**需要重启 daemon**。

### 帧率问题（2026-11-23 已修复）

`MppH264Encoder::GetEncoderInfo()` 缺少 `has_trusted_rate_controller`，
FrameDropper 会在编码前把 720p 帧预丢到 ~5–8fps。现在已声明
`supports_native_handle=true` + `has_trusted_rate_controller=true`，并把 daemon
里 DMA 缓冲的 `ToI420()` 改成 CPU/libyuv（不再调用 RGA）。
修复后 host/relay 720p 均为 ~30fps。

---

## 10. 测试覆盖与已知 SKIP（板卡）

| 项 | 状态 |
|---|---|
| 引擎/IPC/通话/断连/ICE/TURN | PASS |
| 视频 basic/device/profile、hotplug、combo stress | PASS |
| SHM 渲染 4 项（NV12 / ABI v4） | PASS |
| 音频 test/config/mute/stats | PASS |
| UI smoke/connect/call/video/video_render/params/render/stats | PASS |
| dual_camera、3 摄 stress | SKIP（只有 1 个摄像头） |
| audio device switch/hotplug | SKIP（只有 1 个录音设备） |
| audio render | SKIP（PipeWire 不支持 module-pipe-source） |
| weaknet | SKIP（内核缺 `prio` qdisc） |
| netdrop | SKIP（iptables nft/legacy 混用） |
| reconnect_integration | SKIP（板卡无云端 SSH 密钥） |

完整结果见 `test/perf/results/2026-11-23/regression.md`。

---

## 11. 本机一键部署参考

```bash
cd /home/light/webrtc/checkout/src

# 1) arm64 构建
ninja -C out/webrtc_client_arm64 \
  webrtc_engine_main webrtc_engine_smoke webrtc_engine_validation_test \
  shm_probe shm_slot_test
apps/ui/qt_console/build_arm64.sh
(cd apps/ui/qt_shm_viewer/build-arm64 && make -j8)

# 2) 上传
scp out/webrtc_client_arm64/{webrtc_engine_main,webrtc_engine_smoke,webrtc_engine_validation_test,shm_probe,shm_slot_test} \
    root@192.168.1.121:/home/elf/wc_app/
scp apps/ui/qt_console/build-arm64/qt_console \
    apps/ui/qt_shm_viewer/build-arm64/qt_shm_viewer \
    root@192.168.1.121:/home/elf/wc_app/

# 3) 权限
ssh root@192.168.1.121 '
  cd /home/elf/wc_app &&
  chown elf:elf * .env &&
  chmod +x webrtc_engine_main webrtc_engine_smoke \
           webrtc_engine_validation_test shm_probe shm_slot_test \
           qt_console qt_shm_viewer mjpeg_gst_helper \
           run_daemon.sh run_ui.sh signaling_server &&
  chmod 644 .env'
```

> 约束：本仓库不做 git 提交；板卡部署文件不在 git 中。
