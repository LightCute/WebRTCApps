# 工程程序与主要文件汇总（2026-12-11）

本仓库（`src/apps`）包含三部分程序：**信令服务器**、**PC/安卓客户端**、**机器人客户端**。
下面按程序列出入口、主要源码、构建方式、产物与部署位置。

```
                 ┌────────────────────────────┐
                 │ 信令服务器 signaling_server │  WebSocket: 120.79.210.6:8888
                 └──────────┬─────────────────┘
        register/call/answer/candidate/roster │
     ┌───────────────┬───────────────────────┴──────────────┐
     │ PC/板卡 daemon │                                      │ 安卓控制台
     │ webrtc_engine  │                                      │ com.webrtc.console
     └──────┬────────┘                                      └──────┬───────┘
            │ IPC /tmp/wc_app.sock / SHM / DMA                      │ WebRTC + DataChannel
     ┌──────┴────────┐                                             │
     │ Qt 控制台      │  ← 板卡同时跑 RobotAgent                     │
     │ qt_console     │──── /dev/ttyS9 ──→ MCU 固件（机器人底盘） ←─┘（DC robot 协议）
     └───────────────┘
```

---

## 一、信令服务器

| 项 | 内容 |
|---|---|
| 目录 | `signal_server_26_11_3/` |
| 程序 | `signaling_server` |
| 入口 | `main.cc` |
| 构建 | `./build.sh`（x64）、`./build_arm64.sh`；产物 `build/signaling_server` |
| 部署 | 云服务器 `120.79.210.6:8888`；TURN `:3478`（coturn） |

主要文件：

| 文件 | 作用 |
|---|---|
| `main.cc` | 命令行参数（端口、ping 间隔）、启动服务 |
| `signaling_server.cc/.h` | WebSocket 会话、`register/call/answer/candidate/leave/reoffer/switch_ice` 转发、roster 广播、心跳 |
| `registry.cc/.h` | 在线客户端表：会话级数字 id 分配、名字唯一、忙线/配对状态 |
| `messages.cc/.h` | 线上 JSON 协议构造/解析（welcome、roster、error 等） |
| `logger.cc/.h`、`common.h` | 日志与公共定义 |
| `test/`、`test_client/` | 服务器单测与命令行测试客户端 |

> 目前是**内存注册**，服务器重启后 id 重新分配；持久 ID/"最近设备"尚未实现。

---

## 二、PC / 板卡客户端

### 2.1 引擎 / daemon（`webrtc_engine_main`）

| 项 | 内容 |
|---|---|
| 目录 | `webrtc_client-26-11-4/` |
| 入口 | `src/main.cc` |
| 构建 | `./build_x64.sh` / `./build_arm64.sh`，或 `ninja -C out/webrtc_client_x64 webrtc_engine_main`；产物 `out/webrtc_client_x64|arm64/webrtc_engine_main` |
| 部署 | PC 直接使用 `out/webrtc_client_x64`；板卡 `/home/elf/wc_app/webrtc_engine_main` |
| 启动 | PC `deploy/pc/wc_app.sh`；板卡 `/home/elf/wc_app/run_daemon.sh`（板卡 `wc_app.sh` 调用） |
| 依赖 | 上层 WebRTC 源码树（`src/` 根）、`third_party/`（jsoncpp、websocketpp 等）、x64 需 ffmpeg/NVIDIA，arm64 需 MPP/GStreamer/RGA/libdrm |

主要文件：

| 文件 | 作用 |
|---|---|
| `src/main.cc` | 读 `.env`/命令行、日志、IPC server、自动注册、远端音频 tap 创建、主循环 |
| `src/webrtc_engine.cc/.h` | PeerConnection/DataChannel、offer/answer、ICE、音视频轨、摄像头/音频设备、SHM/DMA 渲染、统计、重建 PC |
| `src/engine_controller.cc/.h` | IPC 命令分发（`register/call/video_on/audio_on/...`）、事件 JSON 广播、自动注册 tick |
| `src/engine_observer.h` | 引擎 → 控制器事件接口 |
| `src/signaling/ws_signaling_client.cc/.h` | WebSocket 信令客户端（register/call/answer/candidate/roster 等） |
| `src/ipc/unix_socket_server.cc/.h` | 多客户端 Unix socket（行协议 IPC；新增 `BroadcastRaw()` 供 PCM 裸流） |
| `src/ipc/command_spec.h` | IPC 命令参数规范 |
| `src/audio_tap.cc/.h` | **远端音频 tap**：收到的远端 PCM → 16k mono → `/tmp/wc_remote_audio.sock`（ASR 字幕用） |
| `src/media/video_source.*`、`video_device*`、`video_codec.*` | 采集源/设备枚举/编码器抽象 |
| `src/media/shm_video_*` | SHM 视频段（ABI v7）写入与统计 |
| `src/media/rockchip/*` | 板卡链路：`rk_mpp_codec`（MPP H264）、`gst_helper_capture`（MJPEG/GStreamer）、`rga_converter`、`dma_buf_pool`、`i420_dma`、`nv12_dma`、`remote_dma_relay` |
| `src/media/nvidia/*`、`src/media/h265/*` | x64 NVIDIA NVENC/NVDEC 与 ffmpeg H265（历史路径，产品默认 H264） |
| `src/media/audio_*`、`pulse_query.*` | PulseAudio 设备枚举、静音、音频处理参数 |
| `src/rtc_log_sink.*` | WebRTC 日志落盘 |
| `BUILD.gn` | 目标：`webrtc_engine`、`webrtc_engine_main`、`shm_probe`、测试可执行等 |
| `deploy/pc/wc_app.sh`、`deploy/board/wc_app.sh` | 一键启动/单实例/退出清理 |
| `.env` | 信令/STUN/TURN/ICE、视频编码、自动注册、音频 tap 等配置 |

运行时路径：`/tmp/wc_app.sock`（IPC）、`/dev/shm/wc_video_remote_*`、`/dev/shm/wc_video_local_*`（SHM）、`/tmp/wc_remote_audio.sock`（音频 tap）、`/tmp/wc_remote_*.dma`（DMA socket）。

### 2.2 Qt 控制台（`qt_console`，PC 与板卡 UI）

| 项 | 内容 |
|---|---|
| 目录 | `ui/qt_console/`（共享视频组件 `ui/common/shm_video/`） |
| 入口 | `src/main.cpp` |
| 构建 | PC：`make -C build -j8`；板卡：`make -C build-arm64 -j8`（aarch64 sysroot） |
| 产物 | `ui/qt_console/build/qt_console`（PC）、`build-arm64/qt_console`（板卡） |
| 部署 | PC 直接用 build 产物；板卡 `/home/elf/wc_app/qt_console` |
| 运行模式 | 板卡额外设置 `WEBRTC_UI_ROBOT_AGENT=1`、`WEBRTC_UI_REMOTE_AGENT=1`；黑盒测试可加 `--state-json <path>` |

主要文件：

| 文件 | 作用 |
|---|---|
| `src/main.cpp` | 参数（`--socket`、`--auto-connect`、`--state-json` 等）、启动窗口 |
| `src/main_window.cpp/.h` | 总装：会话栏、视频区、Tab（板卡含「助手」）、日志、命令发送、事件分发、字幕收发、ASR/语音助手子进程与 QLocalServer |
| `src/video_stage.cpp/.h` | 视频舞台：远端/本地 PiP、交换、渲染源管理、**字幕覆盖层与字幕输入条** |
| `src/app_state.cpp/.h` | 后端事件合并成状态、`state-json` 快照（含字幕） |
| `src/backend_client.cpp/.h` | 与 daemon 的 Unix socket IPC 客户端 |
| `src/command_registry.cpp/.h` | 命令表与参数构造 |
| `src/session_bar.cpp/.h` | 顶部状态条（信令/DC/视频/音频/扬声器） |
| `src/panels/*` | 连接/视频/音频/远端设备/诊断面板 |
| `src/remote/remote_agent.*`、`remote_controller.*`、`remote_protocol.*` | 被控端 rc agent / 控制端 rc 请求 / 协议 |
| `src/robot/robot_agent.*`、`robot_controller.*`、`robot_protocol.*`、`robot_serial.*` | 机器人 DC 协议 ↔ `/dev/ttyS9` 串口（板卡 agent；PC 控制端） |
| `src/stats_controller.*`、`sparkline.*`、`event_log_model.*`、`raw_console.*` | 统计、曲线、日志、原始命令 |
| `src/theme.*`、`device_label.*`、`script_runner.*` | 主题、设备标签、脚本执行 |
| `qt_console.pro` | qmake 工程（新增源文件需加入 SOURCES/HEADERS） |
| `ui/common/shm_video/*` | `shm_video_reader/source`（SHM 读）、`dma_buf_source`（DMA-BUF 读）、`video_canvas`（软件/OpenGL 画布与 PiP）、`video_widget`/`video_gl_widget` |
| `ui/material-dark.qss` | 主题样式 |

### 2.3 安卓控制台（`com.webrtc.console`）

| 项 | 内容 |
|---|---|
| 目录 | `ui/android_console/` |
| 入口 | `app/src/main/java/com/webrtc/console/MainActivity.kt` |
| 构建 | `cd ui/android_console && gradle -PappRole=controller|call :app:assembleDebug`（Gradle 8.7） |
| 产物 | `app/build/outputs/apk/debug/app-debug.apk` |
| 角色 | `controller`（控制端，6 Tab）/ `call`（被控端，4 Tab）；`BuildConfig.APP_ROLE` |
| 依赖 | `app/libs/libwebrtc.jar` + `app/src/main/jniLibs/{arm64-v8a,x86_64}/libjingle_peerconnection_so.so`（`scripts/build_webrtc_android.sh` 构建） |

主要文件：

| 文件 | 作用 |
|---|---|
| `MainActivity.kt` | 三屏（首页/通话/调试）、通话流程、自动媒体、信令断开收尾、字幕收发、调试 intent |
| `WebRtcSession.kt` | PeerConnection/DC、SDP/ICE、摄像头/音频、统计解析（含候选 ip:port）、缩略图、切换 ICE |
| `AppState.kt` | 全局状态与 `files/state.json`（含网络统计、字幕、缩略图标记） |
| `HomeView.kt` | 首页设备卡片网格（缩略图/在线状态/高级入口） |
| `CallPanels.kt` | 通话悬浮球（网络/设置/字幕/调试/挂断）、网络表格、设置面板、字幕输入 |
| `StrokeTextView.kt` | 字幕白字黑边 |
| `CaptionProtocol.kt` | DataChannel 字幕协议（`cap` text/asr） |
| `ThumbStore.kt` | 首页缩略图存取 |
| `Tabs.kt` | 旧 6 Tab（连接/视频/音频/远端/机器人/诊断）与 `UiActions` |
| `CameraController.kt`、`AudioController.kt` | 摄像头枚举/前置/档位、音频设备/音量/静音 |
| `SignalingClient.kt`、`SignalingMessages.kt` | WebSocket 信令与消息协议 |
| `RemoteProtocol.kt`、`RobotProtocol.kt`、`RobotController.kt` | 远端控制 rc、机器人 DC 协议与摇杆控制 |
| `JoystickView.kt`、`SessionBarView.kt`、`UiKit.kt`、`StatusChips.kt`、`ProfileUtil.kt`、`SessionDebug.kt`、`EventLog.kt`、`CommandBus.kt` | UI 组件、档位、调试开关、日志 |
| `res/layout/activity_main.xml`、`res/values/strings.xml` | 布局与资源 |

运行时：`state.json`/`events.log`/`thumbs/` 在 app `filesDir`（`run-as com.webrtc.console` 可读）。

---

## 三、机器人客户端

机器人客户端由三部分组成：**板卡侧代理（Qt）**、**MCU 固件**、**控制端（安卓 / PC）**。

### 3.1 板卡侧机器人代理（随 Qt 控制台运行）

| 文件 | 作用 |
|---|---|
| `ui/qt_console/src/robot/robot_agent.cpp/.h` | 通过 DataChannel 接收控制端的 robot 请求/心跳，转发到串口，回 ack/状态 |
| `ui/qt_console/src/robot/robot_serial.cpp/.h` | 串口（默认 `/dev/ttyS9`，115200）读写、断线重连 |
| `ui/qt_console/src/robot/robot_protocol.cpp/.h` | DC 上的 robot JSON 协议（`robot` 信封：move/stop/speed/emergency 等） |
| `ui/qt_console/src/robot/robot_controller.*` | PC 侧机器人控制端（发送侧） |

运行条件：板卡 UI 需 `WEBRTC_UI_ROBOT_AGENT=1`；通话建立且 DC open 后才允许启用。

### 3.2 MCU 固件（`mcu_code/`）

| 项 | 内容 |
|---|---|
| 平台 | STM32H750 + HAL（C99），Keil MDK 工程（工程文件在外部 `MDK-ARM/MPU6050H7.uvprojx`，本仓库为源码快照） |
| 入口 | `App/main.c` |
| 机器人主逻辑 | `App/mode_robot.c/.h`（前进/后退/转向/速度、遥控指令处理） |
| 串口协议 | `BSP/f32c_protocol.c/.h`（与板卡 `/dev/ttyS9` 的帧协议：命令/心跳/ack） |
| 驱动 | `BSP/tb6612.*`（直流电机）、`emm_v5.*`（步进/云台电机）、`gimbal_driver.*`、`tracking.*`（循迹）、`mpu6050.*`（IMU）、`OLED.*` |
| HAL/CMSIS | `Core/`、`Drivers/`、`HAL/`、`Adapters/` |

### 3.3 控制端（安卓 / PC）

| 端 | 文件 |
|---|---|
| 安卓 | `RobotController.kt`（DC 机器人协议封装、看门狗/ack）、`RobotProtocol.kt`、`JoystickView.kt`（摇杆）、`Tabs.kt` 的 RobotTab |
| PC | `ui/qt_console/src/robot/robot_controller.*` + RobotTab（`panels`/`Tabs`） |

数据链路：摇杆/按键 → DataChannel `{"robot":...}` → 板卡 Qt RobotAgent → `/dev/ttyS9` → MCU `f32c_protocol` → 电机/云台。

---

## 四、辅助程序与共享代码

| 目录/文件 | 作用 |
|---|---|
| `voice_assistant/` | 板卡语音能力（语音对话机器人、远端音频字幕、共享 ASR 服务）；目录与文件清单见下方「voice_assistant/ 目录」 |
| `ui/common/shm_video/` | Qt 与 daemon 共享的 SHM/DMA 视频读取、画布与 PiP/字幕显示基础 |
| `webrtc_client-26-11-4/test/` | 引擎 IPC/信令/通话/重连/媒体/网络/UI/perf 测试（Python + C++） |
| `webrtc_client-26-11-4/test/perf/` | host/relay × 分辨率回归、双向音视频、长稳脚本与结果 |
| `ui/android_console/test/` | 安卓黑盒测试（adb intent + `state.json` + uiautomator） |
| `signal_server_26_11_3/test*` | 信令服务器单测/测试客户端 |
| `third_party/` | jsoncpp、websocketpp、libyuv 等第三方库 |
| `patches/` | WebRTC 源码补丁 |
| `deploy/`（在 `webrtc_client-26-11-4/` 下） | PC/板卡启动脚本与桌面图标 |

### voice_assistant/ 目录（板卡 `/home/elf/voice_assistant/`，2026-12-15 整理）

| 子目录/文件 | 作用 |
|---|---|
| **入口（根目录，Qt 硬编码路径，勿移动）** | `voice_chat.py`：语音对话机器人（唤醒词 + ASR + LLM + 流式 TTS，Qt「助手」Tab 拉起/控制）；`remote_asr_caption.py`：远端音频实时字幕服务（Qt 启动，读引擎 tap）；`asr_server.py`：共享 ASR 服务（单实例 SenseVoice，字幕与助手共用，客户端按需拉起）；`run_voice_chat.sh`：手动启动助手；`config.json`：模型/音源/TTS 配置；`keywords_zh.txt`：唤醒词（默认「你好小伴 / 小伴小伴」） |
| `asr/` | `asr_sensevoice.py`：SenseVoiceSmall RKNN 封装；`asr_client.py`：共享 ASR 客户端（自动拉起/重连，二进制帧协议）；`audio_utils.py`：静音裁剪、FSMN/能量分段、流式 `EnergyVadSegmenter` |
| `llm/` | `llm_client.py`：云端 DeepSeek（stdlib SSE）+ 分句/token 估算；`local_llm_client.py`：本地 RKLLM helper 客户端；`rkllm_stream.cpp`：helper 源码（板卡原生编译 → `/home/elf/wc_app/rkllm_stream`） |
| `tts/` | `tts_engine.py`：引擎工厂；`tts_sherpa.py`：sherpa-onnx VITS zh-ll 封装；`tts_play.py`：流式播放（`pacat --raw`）/wav 保存 |
| `wake/` | `wake_word.py`：唤醒词检测（sherpa-onnx KWS fp32） |
| `tools/` | `mic_asr_terminal.py` + `run_terminal.sh`：终端 ASR/TTS 演示；`record_local.py` + `record_board.sh` + `sentences_zh.txt`：测试录音 |
| `tests/` | `test_asr_server.py`（共享 ASR 7 项）、`test_voice_chat.py`（助手集成 9 项）、`test_voice_chat_soak.py`（长稳）、`test_wake_word.py`、`test_tts_stream.py`、`test_asr_wav.py`、`test_pulse_recorder.py`、`testdata/asr_manifest.json` |
| `docs/` | `VOICE_CHAT_2026-12-11.md`、`TTS_2026-12-01.md`、`EVAL_2026-12-01.md`；入口说明见 `voice_assistant/README.md` |
| 板卡运行期（不入库） | `llm.env`（权限 600，云 LLM 配置，勿打印内容）；`sessions/`（会话持久化 `current.json`） |

> Qt 控制台（`ui/qt_console/src/main_window.cpp`）固定调用
> `/home/elf/voice_assistant/voice_chat.py`、`remote_asr_caption.py` 与 `sessions/`；
> 内部模块按包组织（`asr.` / `llm.` / `tts.` / `wake.`），根目录需在 `sys.path`。

### 运行时 socket / 段

| 路径 | 用途 |
|---|---|
| `/tmp/wc_app.sock` | daemon ↔ Qt 控制台 IPC（行 JSON） |
| `/dev/shm/wc_video_remote_*`、`wc_video_local_*` | 视频 SHM（ABI v7） |
| `/tmp/wc_remote_*.dma` | 板卡远端 DMA-BUF 传递 socket |
| `/tmp/wc_remote_audio.sock` | 引擎远端音频 tap → ASR（16k mono s16le 裸流） |
| `/tmp/wc_subtitle.sock` | ASR 服务 → Qt 字幕（QLocalServer，行 JSON） |
| `/tmp/asr_server.sock` | 共享 ASR 服务（`asr_server.py`）↔ 字幕/助手客户端（二进制帧） |
| `/tmp/voice_chat.sock` | 语音助手控制接口（Qt ↔ voice_chat，行 JSON） |

---

## 五、构建与产物总表

| 程序 | 构建命令 | 产物 | 部署位置 |
|---|---|---|---|
| 信令服务器 | `signal_server_26_11_3/build.sh` | `build/signaling_server` | 云服务器 `120.79.210.6:8888` |
| 引擎 x64 | `webrtc_client-26-11-4/build_x64.sh` 或 `ninja -C out/webrtc_client_x64 webrtc_engine_main` | `out/webrtc_client_x64/webrtc_engine_main` | PC |
| 引擎 arm64 | `build_arm64.sh` / `ninja -C out/webrtc_client_arm64 ...` | `out/webrtc_client_arm64/webrtc_engine_main` | 板卡 `/home/elf/wc_app/` |
| Qt 控制台 x64 | `make -C ui/qt_console/build -j8` | `ui/qt_console/build/qt_console` | PC |
| Qt 控制台 arm64 | `make -C ui/qt_console/build-arm64 -j8` | `build-arm64/qt_console` | 板卡 `/home/elf/wc_app/qt_console` |
| 安卓 APK | `cd ui/android_console && gradle -PappRole=controller|call :app:assembleDebug` | `app/build/outputs/apk/debug/app-debug.apk` | 手机/平板 |
| 安卓 libwebrtc | `ui/android_console/scripts/build_webrtc_android.sh arm64` | `app/libs/libwebrtc.jar` + jniLibs | 随 APK |
| MCU 固件 | Keil MDK（外部工程文件） | `.hex` | STM32H750 烧录 |
| 语音助手 / 字幕 / 共享 ASR | 无需编译（Python，板卡 conda `tts` 环境） | `voice_assistant/`（入口 `voice_chat.py`、`remote_asr_caption.py`、`asr_server.py`） | 板卡 `/home/elf/voice_assistant/`（保持子目录结构） |
| 本地 LLM helper | 板卡原生 `g++` 编译 `voice_assistant/llm/rkllm_stream.cpp` | `/home/elf/wc_app/rkllm_stream` | 板卡 `/home/elf/wc_app/` |

---

## 六、目录中未参与当前产品链路的代码

以下目录为历史/实验代码，当前产品构建与部署不依赖，阅读时注意区分：

- `client_x64_linux/`、`client_arm64_linux/`、`webrtc_engine/`：早期引擎/示例快照；
- `ui/qt_ui_x64/`、`ui/qt_ui_arm64/`、`ui/ui_mainwindow.h`：旧 Qt 界面；
- `ui/qt_shm_viewer/`：独立 SHM 查看器（调试工具，非产品）；
- `platform_windows/`、`peerconnection/`：旧平台/旧测试工程；
- `mcu_code` 中 Keil 工程文件不在仓库内，需要外部 MDK 工程导入这些源码。

> 文档对应代码状态：2026-12-15（含 H264 默认、自动注册、安卓 UI 收敛、板卡 PiP 修复、双向文本字幕、共享 ASR 服务与 `voice_assistant/` 目录整理）。
