# 手动运行手册：嵌入式板卡（RK3588）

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

**当前优化链路（默认开启）**：

```text
USB MJPG → mppjpegdec 硬解 → RGA NV16→NV12 → DMA-BUF
        → daemon MPP H.264 硬编（import fd）
接收：MPP 硬解 NV12 → SHM（回退）或 daemon DMA 池 → UI 直接读 fd
UI：QOpenGLWidget + YUV 着色器；本地 720p 走 EGL DMA-BUF 零拷贝
```

---

## 0. 快速跑一次通话（推荐步骤）

板卡上（两个终端，或后台）：

```bash
cd /home/elf/wc_app

# 后端（已自动带上 GST/DMA/NV12 环境变量）
setsid --fork ./run_daemon.sh >/tmp/wc_daemon.out 2>&1 </dev/null

# UI：真机 Wayland
QT_QPA_PLATFORM=wayland WAYLAND_DISPLAY=wayland-0 \
  ./run_ui.sh --auto-connect >/tmp/wc_ui.out 2>&1 &
```

PC 上启动本机 daemon + qt_console（同仓库的 x64 构建），注册名例如 `pc01`；
板卡 UI 注册 `board01`（或反过来），然后：

1. 板卡 UI 选中 `pc01` → 呼叫；
2. 视频页选择 USB Camera → `video_on`（PC 侧同样开视频）；
3. 观察：
   - 本地预览：应在 1 秒内出画面，状态条显示 `本地 · DMA-BUF`，
     PiP 标签显示 `本地 · DMA`；
   - 远端画面：PC→板卡方向应流畅，掉帧少；
   - 板卡 CPU：daemon 约 0.2–0.6 核、helper 0.05–0.2 核、UI 0.3–0.5 核（720p，视是否双流）。

采样命令（板卡上）：

```bash
python3 /tmp/perf_pipeline_cpu.py --seconds 6 --pss
# 若脚本不存在，见第 6 节“CPU 采样”
```

流畅度判断：画面无持续卡顿/绿屏/撕裂；UI 日志显示
`VideoGLWidget: GL renderer Mali-G610 (Panfrost)`；`video_render` 事件里
本地/远端 `mode=dmabuf`、`format=NV12`。

---

## 1. 部署目录

```
/home/elf/wc_app/
├── webrtc_engine_main       # 后端 daemon（arm64，H.264/H.265）
├── mjpeg_gst_helper         # GStreamer MPP JPEG 硬解 + RGA + DMA helper（arm64 原生）
├── webrtc_engine_smoke      # 冒烟程序
├── qt_console               # 新控制台 UI（arm64，GPU 渲染）
├── ui_rk                    # 旧生产 UI（可选）
├── .env                     # 云信令/云端 TURN 配置
├── run_daemon.sh            # 启动后端（自动带优化环境变量）
└── run_ui.sh                # 启动 qt_console（默认 offscreen，可切 Wayland）
```

`.env`（与 PC 相同）：

```ini
WEBRTC_SERVER=120.79.210.6
WEBRTC_SERVER_PORT=8888
WEBRTC_STUN=stun:stun.l.google.com:19302
WEBRTC_TURN_SERVER=turn:120.79.210.6:3478
WEBRTC_TURN_USER=test
WEBRTC_TURN_PASSWORD=123
ICE_TRANSPORTS=relay
WEBRTC_MIN_PORT=49152
WEBRTC_MAX_PORT=65535
```

同 LAN 调试时可把 `ICE_TRANSPORTS` 改成 `host`。

### 更新板卡二进制

```bash
# 本机（在仓库根目录）
scp out/webrtc_client_arm64/webrtc_engine_main \
  root@192.168.1.121:/home/elf/wc_app/webrtc_engine_main.new
ssh root@192.168.1.121 '
  cd /home/elf/wc_app &&
  mv webrtc_engine_main.new webrtc_engine_main &&
  chown elf:elf webrtc_engine_main && chmod +x webrtc_engine_main'

scp apps/ui/qt_console/build-arm64/qt_console \
  root@192.168.1.121:/home/elf/wc_app/qt_console.new
ssh root@192.168.1.121 '
  cd /home/elf/wc_app &&
  mv qt_console.new qt_console &&
  chown elf:elf qt_console && chmod +x qt_console'
```

`mjpeg_gst_helper` 需要在板卡上原生编译（依赖 GStreamer dev + librga）：

```bash
# 源码/头文件放在 /tmp/mjpeg_probe（见第 8 节），板卡上：
cd /tmp/mjpeg_probe &&
g++ -O2 -std=c++17 -I. -Imedia -Imedia/rockchip \
  mjpeg_gst_helper.cc media/gst_dma_ack.cc media/rockchip/dma_buf_pool.cc \
  $(pkg-config --cflags --libs gstreamer-1.0 gstreamer-app-1.0 gstreamer-video-1.0) \
  -ldl -lrga -lpthread -o mjpeg_gst_helper_dma
cp mjpeg_gst_helper_dma /home/elf/wc_app/mjpeg_gst_helper
chmod +x /home/elf/wc_app/mjpeg_gst_helper
```

> 运行中的旧二进制不会被覆盖影响；更新前先停旧进程。
> 协议版本已升：SHM ABI v4、DMA 握手 v4，**daemon/helper/UI 必须同时更新**，
> 否则 UI 日志会出现 `ABI mismatch`。

---

## 2. 启动后端

板卡上：

```bash
cd /home/elf/wc_app

# 前台（调试）
./run_daemon.sh

# 后台（推荐；不要让 MCP/ssh 命令挂在 & 上）
setsid --fork ./run_daemon.sh >/tmp/wc_daemon.out 2>&1 </dev/null
```

`run_daemon.sh` 会：

- 若当前是 root，自动 `runuser -u elf`；
- 设置 `XDG_RUNTIME_DIR=/run/user/1000`；
- **默认带上优化环境**（可被同名环境变量覆盖）：
  `WEBRTC_CAPTURE_BACKEND=gst`、`WEBRTC_GST_HELPER=$DIR/mjpeg_gst_helper`、
  `WEBRTC_GST_DMABUF=1`、`WEBRTC_REMOTE_DMABUF=1`；
- 使用 `/tmp/wc_app.sock`、`/home/elf/wc_app/.env`、`/tmp/wc_app_logs`。

等价的显式命令：

```bash
env XDG_RUNTIME_DIR=/run/user/1000 \
  WEBRTC_CAPTURE_BACKEND=gst \
  WEBRTC_GST_HELPER=/home/elf/wc_app/mjpeg_gst_helper \
  WEBRTC_GST_DMABUF=1 WEBRTC_REMOTE_DMABUF=1 \
  /home/elf/wc_app/webrtc_engine_main \
  --socket_path=/tmp/wc_app.sock \
  --env_file=/home/elf/wc_app/.env --log_dir=/tmp/wc_app_logs
```

**不要设置** `WEBRTC_MPP_I420=1`（NV12 已是主路径）。

### 检查后端

```bash
ls -l /tmp/wc_app.sock
ps -eo pid,comm | grep -E 'webrtc_engine|mjpeg_gst'
ls -lt /tmp/wc_app_logs | head
tail -50 /tmp/wc_app_logs/$(ls -t /tmp/wc_app_logs | head -1)
```

启动并打开视频后，日志应出现：

```text
Video source created ... mode=dmabuf
Local DMA preview started: /tmp/wc_gst_<pid>_0.dma
HelperVideoCapturer: first DMA-BUF frame 1280x720 slot=0
HelperVideoCapturer: consumer 0 received 8 dma fds ...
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

- 强制软件渲染：`WEBRTC_UI_RENDER=sw ./run_ui.sh --auto-connect`
- 强制 SHM（不走 DMA）：`WEBRTC_UI_VIDEO_MODE=shm ...`
- 调试 GL 输出/导入：`WEBRTC_UI_GL_DEBUG=1 ...`（会打印 `GL output avg` 和
  EGL 导入失败原因）

### 3.2 无头 / 性能测试（offscreen）

```bash
cd /home/elf/wc_app
./run_ui.sh --auto-connect
# 或后台：
setsid --fork ./run_ui.sh --auto-connect >/tmp/wc_ui.out 2>&1 </dev/null
```

offscreen 下没有 GL 上下文，会自动退回软件渲染（日志
`VideoStage: OpenGL unavailable, software`），属正常。

---

## 4. 验证通话与媒体

### 4.1 通过 UI

1. 打开 `qt_console`；
2. socket 默认 `/tmp/wc_app.sock`，点“连接”；
3. 注册名（如 `board01`），服务端 `120.79.210.6:8888`，点“注册”；
4. 等 roster 出现对端；
5. 选中对端 → 呼叫；
6. 视频页选 USB Camera → `video_on`；音频页 `audio_on`；
7. 观察本地预览、远端画面、状态栏 fps/rtt/level。

### 4.2 手动 IPC（不依赖 UI）

```bash
nc -U /tmp/wc_app.sock
```

一行一条命令：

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
audio_on
quit
```

`video_render` 里应看到：

```json
"mode":"dmabuf", "format":"NV12", "dma_socket":"/tmp/wc_gst_...dma"
```

远端（收到对端视频后）还会出现
`"mode":"dmabuf", "dma_socket":"/tmp/wc_remote_<pid>.dma"`。

### 4.3 流畅度/性能观察

```bash
# 板卡上：按进程名采样 CPU 核数
python3 /tmp/perf_pipeline_cpu.py --seconds 6 --pss --shm
```

参考值（720p，本地+远端单流）：

| 进程 | 参考 CPU |
|---|---:|
| webrtc_engine_main | 0.2–0.6 核（含编码/网络） |
| mjpeg_gst_helper | 0.05–0.2 核 |
| qt_console | 0.3–0.5 核（GPU 渲染） |

如果 UI 接近 1 核：检查是否退回了软件渲染（日志里没有
`GL renderer`），或 `WEBRTC_UI_RENDER=sw` 被设置。

### 4.4 黑屏/发绿取证（不依赖截图）

GNOME/mutter 不支持 `grim`/wlr-screencopy，Shell 截图 API 也被策略禁用；
用下面的“分段取证”最快：

1. **UI 渲染输出**（区分是哪一路画面坏了）：

```bash
WEBRTC_UI_GL_DEBUG=1 QT_QPA_PLATFORM=wayland WAYLAND_DISPLAY=wayland-0 \
  ./run_ui.sh --auto-connect >/tmp/wc_ui.out 2>&1
grep -E "VideoGLWidget\[|GL output" /tmp/wc_ui.out
```

正常应看到单画布的布局 + 两路绘制：

```text
VideoCanvas[gl]: origin=85,168 canvas=982x677 main=pref pip=711,518,255x143 pipOn=1 active=1/1
VideoCanvasGL[remote]: draw ok
VideoCanvasGL[local]: draw ok
```

`active=1/1` 表示两路都有帧；只有本地/远端时会是 `1/0` 或 `0/1`，PiP 为 `0,0,0x0`。  
如果 `draw ok` 出现但屏幕上仍黑，问题在窗口合成；如果 `active` 一直为 0，问题在数据源/视图激活。

### 4.5 真实屏幕抓屏（板卡，root）

mutter 不支持 grim/x11grab，用 ffmpeg `kmsgrab` 抓合成后的画面（需要 root）：

```bash
ffmpeg -hide_banner -loglevel error -f kmsgrab -i /dev/dri/card0 \
  -frames:v 1 -vf hwdownload,format=bgr0 /tmp/shot.png
```

按 UI 日志里的 `origin/canvas/pip` 裁剪并算均值：

```bash
# 主画面整体（origin 85,168，canvas 982x677）
ffmpeg -i /tmp/shot.png -vf "crop=982:677:85:168,format=gray" -f rawvideo - \
  | python3 -c "import sys;d=sys.stdin.buffer.read();print('mean',sum(d)/len(d))"

# PiP（origin+pip.x, origin+pip.y）
ffmpeg -i /tmp/shot.png -vf "crop=255:143:796:686,format=gray" -f rawvideo - \
  | python3 -c "import sys;d=sys.stdin.buffer.read();print('mean',sum(d)/len(d))"
```

均值明显 >0（通常 50–150）说明该区域有画面；接近 0 才是真黑。

### 4.6 帧率排查（区分 RTP / UI）

两端各查一次 `get_stats`，看 `inbound_rtp` / `outbound_rtp` 里的
`frames_per_second`、`frames_decoded`、`frames_dropped`、`packets_lost`、
`quality_limitation_reason`、`target_bitrate`：

```bash
# 板卡
python3 /tmp/rtp_stats.py /tmp/wc_cross_board.sock
# PC
python3 /tmp/rtp_stats.py /tmp/wc_cross_pc.sock
```

判断：

| 现象 | 结论 |
|---|---|
| RTP `frames_per_second` 正常（20–26@720p），但 UI 状态条 display fps 很低 | **UI 显示/重绘问题**（软件渲染、窗口遮挡、旧二进制） |
| 发送端 `frames_per_second` 低 + `quality_limitation_reason=bandwidth` / `Ratelimiter` 丢帧多 | 带宽/码率限制（relay、BWE、目标码率） |
| 发送端正常、接收端 `frames_dropped`/`packets_lost` 高 | 网络丢包/抖动 |
| 两端 RTP 都正常、仅摄像头源 fps 低 | 采集上限（720p USB 实测约 26fps，2592 约 24fps） |

> 720p USB 摄像头的真实上限约 26fps，不是 30fps；板卡编码 21–26fps 属正常范围。
> UI 状态条现在会显示 `SHM/DMA-BUF` + `OpenGL/软件`，可直接对照。

2. **SHM 内容**（区分是源黑还是 UI 黑）：用 `test/perf` 里的
   `shm_mean.py` 读 `/dev/shm` 段算 Y 均值；正常约 100–150。

3. **对端内容**：在接收端（PC）对 `wc_video_remote_*` 段做同样计算；
   Y 均值正常说明 H.264 编码/解码没问题，问题在接收端 UI。

4. **摄像头原始帧**：停掉 daemon/helper 后

```bash
timeout 8 gst-launch-1.0 v4l2src device=/dev/video21 num-buffers=2 \
  ! image/jpeg,width=1280,height=720 ! jpegparse ! mppjpegdec \
  ! video/x-raw,format=NV16 ! videoconvert ! video/x-raw,format=GRAY8 \
  ! filesink location=/tmp/frame.gray
# Y 均值应约 120–160；全 0 说明相机/曝光问题
```

> 注意：640×480 档位会优先走 YUYV + WebRTC V4L2 采集（不走 helper/DMA）；
> 720p 及以上才走 GStreamer MPP helper + DMA。720p 是验证优化链路的推荐档位。

摄像头能力：

```bash
v4l2-ctl -d /dev/video21 --list-formats-ext
```

当前 USB 摄像头实测：MJPG 720p ≈26fps、1080p ≈27fps、2592×1944 ≈24fps
（标称 30fps）。

---

## 5. 停止与清理

```bash
# 停 UI / daemon / helper（按 comm 精确匹配，避免 pkill 自杀）
for p in /proc/[0-9]*; do
  c=$(cat "$p/comm" 2>/dev/null)
  case "$c" in webrtc_engine_m|mjpeg_gst_helpe|qt_console) kill -9 "${p#/proc/}";; esac
done
rm -f /tmp/wc_app.sock /tmp/wc_gst_*.dma /tmp/wc_remote_*.dma
rm -f /dev/shm/wc_*
```

---

## 6. CPU 采样脚本

若 `/tmp/perf_pipeline_cpu.py` 不存在，可用仓库里的
`test/perf/perf_pipeline_cpu.py` 上传到板卡 `/tmp/`：

```bash
scp webrtc_client-26-11-4/test/perf/perf_pipeline_cpu.py \
  root@192.168.1.121:/tmp/
```

`perf` 已安装在板卡：

```bash
/usr/lib/linux-tools/5.15.0-204-generic/perf stat -p <pid> sleep 1
```

（`perf` wrapper 不识别 5.10 内核，直接用上面的完整路径。）

---

## 7. H.264 / H.265

- **H.264**：MPP 硬编/硬解，板卡↔PC 已验证；
- **H.265**：MPP 硬编/硬解，板卡↔板卡已验证；PC 目前没有 H265 解码器；
- SDP 自动协商，默认 H264 优先；
- 板内 H265 验证：

```bash
WEBRTC_PREFER_CODEC=h265 ./run_daemon.sh
```

- 当前视频格式为 **NV12**（发送 RGA 输出、接收解码直传、UI 着色器直接采样）；
  PC 端远端解码仍可能是 I420，UI 两种都支持。

---

## 8. 常见问题

| 现象 | 处理 |
|---|---|
| `pa_context_connect() failed` | 没用 `elf` 或没设 `XDG_RUNTIME_DIR=/run/user/1000` |
| UI 连不上 daemon | socket 不一致；`ls -l /tmp/wc_app.sock` |
| UI 日志 `Failed to initialize EGL display 3001/3008` | 二进制把 libmali 链进来了；交叉构建需 `-Wl,--as-needed`，或改用板卡原生编译 |
| `ABI mismatch` | daemon/helper/UI 版本不一致（SHM v4 / DMA v4），全部更新 |
| 本地预览黑屏 | 看日志有没有 `Local DMA preview started`、`DmaBufSource consumer=`；helper 是否存在并可执行 |
| 远端画面发绿/黑但 fps/分辨率正常 | 先看 `WEBRTC_UI_GL_DEBUG=1` 的 `VideoGLWidget[remoteVideo]` 平均色；曾因 NV12 SHM 上传的 UV 行 stride 错误导致只剩 Y。已修复，确认 UI 是最新构建 |
| 画面发绿/偏色（2592 档） | 2592 的 UV 偏移非页对齐，会走纹理上传回退（正常） |
| 摄像头打不开/被占用 | 同一摄像头不能被两个 daemon 同时独占；`v4l2-ctl --list-devices` |
| 更新二进制 `Text file busy` | 先停旧进程，或上传 `.new` 后 `mv` 覆盖 |
| relay 重呼失败 | 云端 coturn 残留 allocation，等待过期或重启 coturn |

---

## 8.1 链路回退开关（启动前环境变量）

每个环节都可以单独切回旧/软件路径，便于 A/B：

| 环境变量 | 取值 | 作用 |
|---|---|---|
| `WEBRTC_CAPTURE_BACKEND` | `gst`（默认）/`webrtc` | gst=helper（MJPG 硬解+RGA）；webrtc=旧 V4L2 采集 |
| `WEBRTC_GST_DMABUF` | `1`（默认）/`0` | 1=DMA-BUF；0=helper SHM |
| `WEBRTC_VIDEO_CODEC` | `auto`（默认）/`h264_mpp`/`h264_sw`/`vp8` | 强制 MPP / 软件 H264 / VP8 |
| `WEBRTC_MPP_I420` | `0`（默认）/`1` | 0=NV12 import；1=I420 CPU 拷贝 |
| `WEBRTC_UI_RENDER` | `gl`（默认）/`sw` | UI GL 或软件渲染 |
| `WEBRTC_REMOTE_DMABUF` | `1`（默认）/`0` | 远端 DMA relay 或 SHM |

示例（全软件基线）：

```bash
WEBRTC_CAPTURE_BACKEND=webrtc WEBRTC_VIDEO_CODEC=vp8 ./run_daemon.sh
```

> 编码器/采集切换在创建 PeerConnectionFactory / source 时读取，**需要重启 daemon**。

### 帧率问题（2026-11-23 已修复）

DMA/NV12 原生输入时，`MppH264Encoder::GetEncoderInfo()` 没有声明
`has_trusted_rate_controller`，WebRTC 的 FrameDropper 在编码前把 720p 帧预丢到
~5–8fps（表现为 helper 30fps、encoder 输入 8fps、`Ratelimiter` 大量丢帧）。
现在已声明 `supports_native_handle=true` + `has_trusted_rate_controller=true`，
并把 daemon 里 DMA 缓冲的 `ToI420()` 改成 CPU/libyuv（不再调用 RGA）。
修复后 host/relay 720p 均为 ~30fps。

分段观测日志（每秒一条）：

```text
HelperVideoCapturer fps=...
MppEncoder input fps=...
MppEncoder SetRates bps=... fps=...
ShmVideoSink[local/remote] fps=...
RemoteVideoCounter fps=...
```

## 9. 从本机部署/更新（完整命令）

```bash
# 后端 + 冒烟
scp out/webrtc_client_arm64/webrtc_engine_main \
    out/webrtc_client_arm64/webrtc_engine_smoke \
    root@192.168.1.121:/home/elf/wc_app/
# UI
scp apps/ui/qt_console/build-arm64/qt_console \
    root@192.168.1.121:/home/elf/wc_app/
# 采样脚本
scp apps/webrtc_client-26-11-4/test/perf/perf_pipeline_cpu.py \
    root@192.168.1.121:/tmp/

ssh root@192.168.1.121 '
  cd /home/elf/wc_app &&
  chown elf:elf * .env &&
  chmod +x webrtc_engine_main webrtc_engine_smoke qt_console \
           mjpeg_gst_helper run_daemon.sh run_ui.sh &&
  chmod 644 .env'
```

> 约束：本仓库不做 git 提交；板卡部署文件不在 git 中。
