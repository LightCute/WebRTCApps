# 手动运行手册：嵌入式板卡（RK3588）

本文记录如何在 **ELF2 / RK3588 板卡**上启动 `webrtc_engine_main` 后端和 Qt UI，
并完成注册、通话、视频/音频验证。协议细节见 [IPC_PROTOCOL.md](IPC_PROTOCOL.md)。

板卡信息：

| 项 | 值 |
|---|---|
| 地址 | `192.168.1.121` |
| 普通/音频用户 | `elf` / `elf` |
| root | `root` / `a` |
| 架构 | aarch64，Ubuntu 22.04，RK3588 |
| 音频 | PipeWire/Pulse 在 `elf` 的 `/run/user/1000` |
| 显示 | Wayland socket `/run/user/1000/wayland-0` |

> 本机到板卡已配置免密 SSH（root + elf）；下面的命令默认从本机执行，
> 标注“板卡上”的命令需要在板卡 shell 中执行。

---

## 1. 部署目录

板卡上的部署目录：

```
/home/elf/wc_app/
├── webrtc_engine_main       # 后端 daemon（arm64，H.264/H.265 可用）
├── webrtc_engine_smoke      # 冒烟程序
├── qt_console               # 新控制台 UI（arm64）
├── ui_rk                    # 旧生产 UI（arm64，可选）
├── .env                     # 与本地 PC .env 相同
├── run_daemon.sh            # 启动后端（自动切到 elf）
└── run_ui.sh                # 启动 qt_console（默认 offscreen）
```

`.env` 内容：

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

本地 PC 的 `.env` 也是同一份配置；两侧都连云端信令 `120.79.210.6:8888`，
媒体默认走云端 coturn `turn:120.79.210.6:3478`。

> 同 LAN 调试时可把 `ICE_TRANSPORTS` 改成 `host`，避免 TURN 抖动。
> 两端不必完全一致：ICE mode 是每端本地的，但通常保持 relay/host 同一种更直观。

### 更新板卡二进制

```bash
# 本机（在仓库根目录）
scp out/webrtc_client_arm64/webrtc_engine_main \
  root@192.168.1.121:/home/elf/wc_app/webrtc_engine_main.new
ssh root@192.168.1.121 '
  cd /home/elf/wc_app &&
  mv webrtc_engine_main.new webrtc_engine_main &&
  chown elf:elf webrtc_engine_main &&
  chmod +x webrtc_engine_main'
```

UI 同理（`ui/qt_console/build-arm64/qt_console` 或 `ui/qt_ui_arm64/build-arm64/ui_rk`）。
运行中的旧二进制不会被覆盖影响；新进程会使用新文件。

---

## 2. 启动后端

板卡上：

```bash
cd /home/elf/wc_app

# 前台（调试）
./run_daemon.sh

# 后台
nohup ./run_daemon.sh > /tmp/wc_app_daemon.log 2>&1 &
```

`run_daemon.sh` 会：

- 若当前是 root，自动 `runuser -u elf`；
- 设置 `XDG_RUNTIME_DIR=/run/user/1000`（Pulse 必需）；
- 使用 `/tmp/wc_app.sock`、`/home/elf/wc_app/.env`、`/tmp/wc_app_logs`。

等价的显式命令：

```bash
runuser -u elf -- env XDG_RUNTIME_DIR=/run/user/1000 \
  /home/elf/wc_app/webrtc_engine_main \
  --socket_path=/tmp/wc_app.sock \
  --env_file=/home/elf/wc_app/.env \
  --log_dir=/tmp/wc_app_logs
```

### 检查后端

```bash
ls -l /tmp/wc_app.sock
pgrep -af '[w]ebrtc_engine_main'
ls -lt /tmp/wc_app_logs | head
tail -50 /tmp/wc_app_logs/webrtc_engine_*.log
```

启动成功时日志会有：

```
unix socket: /tmp/wc_app.sock, signal server: 120.79.210.6:8888
```

冒烟：

```bash
runuser -u elf -- env XDG_RUNTIME_DIR=/run/user/1000 \
  /home/elf/wc_app/webrtc_engine_smoke
# 输出：webrtc_engine_smoke: all pass
```

---

## 3. 启动 UI

### 3.1 无头 / 性能测试（offscreen）

```bash
cd /home/elf/wc_app
./run_ui.sh
# 或后台：
nohup ./run_ui.sh > /tmp/wc_app_ui.log 2>&1 &
```

UI 默认连接 `/tmp/wc_app.sock`。

### 3.2 有屏幕（Wayland）

先确认 Wayland socket：

```bash
ls -l /run/user/1000/wayland-0
```

启动：

```bash
cd /home/elf/wc_app
QT_QPA_PLATFORM=wayland WAYLAND_DISPLAY=wayland-0 ./run_ui.sh
```

如果 Wayland 不可用，可以试 X11（板卡有 `/tmp/.X11-unix/X1`）：

```bash
DISPLAY=:1 QT_QPA_PLATFORM=xcb ./run_ui.sh
```

### 3.3 旧生产 UI（可选）

```bash
runuser -u elf -- env XDG_RUNTIME_DIR=/run/user/1000 \
  QT_QPA_PLATFORM=wayland WAYLAND_DISPLAY=wayland-0 \
  /home/elf/wc_app/ui_rk
```

`ui_rk` 依赖 Qt5 Widgets/OpenGL/GLES/EGL 和板卡 Mali 驱动；`ldd` 已确认无缺失库。

---

## 4. 验证通话与媒体

### 4.1 通过 UI

1. 打开 `qt_console`；
2. socket 填 `/tmp/wc_app.sock`，点“连接”；
3. 填注册名（如 `board01`）、服务端 `120.79.210.6:8888`，点“注册”；
4. 等 roster 出现对端（PC 的 daemon 注册名）；
5. 选中对端 → 呼叫；
6. 视频 tab：选 USB 摄像头 → `video_on`；音频 tab：`audio_on`；
7. 对端应收到视频/音频；状态栏可看 fps/rtt/level。

### 4.2 手动 IPC（不依赖 UI）

```bash
nc -U /tmp/wc_app.sock
```

一行一条命令，事件是一行一个 JSON：

```text
peer_connection_status
register board01
get_roster
get_video_devices
set_video_device v4l2:usb-fc880000.usb-1.2
set_video_profile 640 480 30
video_on
get_video_status
get_audio_devices
audio_on
get_audio_status
quit
```

常用验证：

```bash
# 摄像头
v4l2-ctl --list-devices
ls -l /dev/video*

# 音频（必须用 elf + XDG_RUNTIME_DIR）
runuser -u elf -- env XDG_RUNTIME_DIR=/run/user/1000 pactl info
runuser -u elf -- env XDG_RUNTIME_DIR=/run/user/1000 pactl list short sources
runuser -u elf -- env XDG_RUNTIME_DIR=/run/user/1000 pactl list short sinks
```

板卡音频设备：

- 采集：`alsa_input.platform-nau8822-sound.stereo-fallback` 等
- 播放：`alsa_output.platform-nau8822-sound.stereo-fallback` / HDMI / DP

---

## 5. 停止与清理

```bash
# 停 UI
pkill -f '/home/elf/wc_app/qt_console' || true

# 停后端
pkill -f -- '--socket_path=/tmp/wc_app.sock' || true
rm -f /tmp/wc_app.sock

# 确认无残留
pgrep -af '[w]ebrtc_engine_main'
```

如果使用 `nohup ./run_daemon.sh` 启动，`pkill` 会杀掉 daemon；`runuser` 父进程会随之退出。

---

## 6. H.264 / H.265 说明

当前板卡二进制：

- **H.264**：MPP 硬编/硬解，板卡↔PC 已验证；
- **H.265**：MPP 硬编/硬解，板卡↔板卡已验证；PC 目前没有 H265 解码器；
- H264/H265 协商由 SDP 自动选择，默认 H264 优先；
- 板内做 H265 验证时可设置环境变量：

```bash
WEBRTC_PREFER_CODEC=h265 ./run_daemon.sh
```

（两个板内 daemon 都要设置；PC 端不要设置 H265，除非已有 H265 解码器。）

---

## 7. 常见问题

| 现象 | 处理 |
|---|---|
| `pa_context_connect() failed: Connection refused` | 没用 `elf` 或没设 `XDG_RUNTIME_DIR=/run/user/1000`；用 `run_daemon.sh` 或显式 `runuser` |
| UI 连不上 daemon | 确认 socket 路径一致；`ls -l /tmp/wc_app.sock`；daemon 是否启动 |
| Wayland 启动失败 | 用 `QT_QPA_PLATFORM=offscreen` 做无头测试；或试 `DISPLAY=:1 QT_QPA_PLATFORM=xcb` |
| 摄像头打不开/被占用 | `v4l2-ctl --list-devices`；同一摄像头不能被两个 daemon 同时独占；换设备或 synthetic |
| PC 收不到板卡 H264 | PC 需要 H264 解码（x64 构建需 `rtc_use_h264=true` + `ffmpeg_branding="Chrome"`） |
| PC→板卡 720p 被降到 320×180 | PC 端 QualityScaler/码率限制；换 release 构建或提高码率 |
| relay 重呼一直失败 | 云端 coturn 残留 allocation，重启 coturn 或等待过期 |
| 更新二进制提示 `Text file busy` | 先停旧 daemon，或上传为 `.new` 后 `mv` 覆盖 |

---

## 8. 从本机部署/更新的完整命令

```bash
# 后端
scp out/webrtc_client_arm64/webrtc_engine_main \
  root@192.168.1.121:/home/elf/wc_app/
scp out/webrtc_client_arm64/webrtc_engine_smoke \
  root@192.168.1.121:/home/elf/wc_app/

# 新控制台 UI（qmake shadow build 产物）
scp apps/ui/qt_console/build-arm64/qt_console \
  root@192.168.1.121:/home/elf/wc_app/

# 旧 UI（可选）
scp apps/ui/qt_ui_arm64/build-arm64/ui_rk \
  root@192.168.1.121:/home/elf/wc_app/

# 修正属主/权限
ssh root@192.168.1.121 '
  cd /home/elf/wc_app &&
  chown elf:elf * .env &&
  chmod +x webrtc_engine_main webrtc_engine_smoke qt_console ui_rk run_daemon.sh run_ui.sh &&
  chmod 644 .env'
```

> 约束：本仓库不做 git 提交；板卡上的部署文件也不在 git 中。
