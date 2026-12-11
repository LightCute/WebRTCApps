# Android UI 收敛 + 启动自动连信令（计划，2026-12-10）

## 背景与已定结论

- 产品默认 H264：H265 在本项目 WebRTC 构建接收路径不可用
  （`no GoP` 丢帧、3 秒关键帧请求；PC/Android 均复现）。
- 板卡 MPP `SetRates` 触发 IDR 风暴已用 bps-only 修复（默认，`=0` 回退）。
- 板卡/PC 已部署 H264 默认；Android debug APK 已装。

## 阶段 A：启动自动连信令（PC + board）——已完成（2026-12-10）

- **开关用命令行 flag `--auto_register`**（由启动脚本传入），不用 `.env` 布尔值：
  测试引擎默认加载 CWD `.env`，若开关写在 `.env` 会把测试 daemon 注册到生产信令。
- `.env` 只放身份/节奏：
  - `WEBRTC_REGISTER_NAME=elf`（板卡）/ `pc`（PC）
  - `WEBRTC_REGISTER_RETRY_MS=5000`（可选，默认 5000，下限 1000）
- daemon 启动即连接信令并注册；失败每 5s 重试（signaling 线程内
  `PostDelayedTask`，无额外线程；`attempt_pending` 防重入）。
- UI 仅 `--auto-connect` 连本机 daemon；已登录不重复注册（沿用现有水合逻辑）。
- 手动 `signal_disconnect` 暂停自动重连（尊重 UI"断开信令"按钮），
  手动 `register` 或重启 daemon 恢复。
- 测试 `test/engine/ipc/ipc_auto_register_test.py`（6 项）全部通过；
  回归 `ipc_signaling_test.py`、`ipc_disconnect_test.py`、`ui_connect_test.py` 通过。
- 实测：板卡 `elf`、PC `pc` 启动即在线，roster 互见。

## 字幕功能（2026-12-11，阶段一 + 阶段二已实现）

### 协议
DataChannel JSON：`{"cap":{"v":1,"seq":N,"text":"...","kind":"text|asr"}}`
- `text`：输入框字幕 → 对端**顶部**显示（30s 隐藏）；
- `asr`：对端 ASR 对"我"说话的识别回显 → 对端**底部**显示（"识别："前缀、85% 透明，30s 隐藏）；
- ≤200 字符、≤2KB、非法忽略；与 rc/robot 并存（cap 优先解析）。

### Android
- 通话页第 5 个功能球「字幕」→ 输入面板，发送 + 本端顶部回显；
- `StrokeTextView`（白字黑边），顶部/底部两个槽位，30s 各自隐藏；
- `state.json ui.caption{top,bottom}`；调试 intent `cmd=subtitle` / `cmd=caption_show`。

### Qt（板卡 + PC）
- `SubtitleLabel`（QPainterPath 描边），顶部 text / 底部 asr；视频页「字幕」按钮 + 输入条；
- `data_channel_msg` 里解析 cap；`--state-json` 输出 `subtitle{top,bottom}`；ui.log 记录 `subtitle <kind> <text>`；
- 本地 `QLocalServer /tmp/wc_subtitle.sock` 接收 ASR 结果，显示底部并通过 DC 回传对端（kind=asr）。

### 引擎远端音频 tap（阶段二）
- 环境变量 `WEBRTC_REMOTE_AUDIO_TAP=/tmp/wc_remote_audio.sock`（板卡 .env 已加，PC 默认关）；
- `RemoteAudioTap` 挂远端 AudioTrack sink：downmix 单声道，48k→16k 分组平均（整数比），
  其它比率线性插值；1s 环形缓冲；
- 复用 `UnixSocketServer`，新增 `BroadcastRaw()`（原始字节、MSG_DONTWAIT、无客户端跳过）；
- 只在收到的远端音频轨上挂/摘，本地麦克风/播放不进 tap（已实测板卡本地播放不产生字幕）。

### ASR 服务
- `voice_assistant/remote_asr_caption.py`：读 PCM socket → 能量 VAD（0.3s 尾静音、9.5s 上限、250ms 下限）
  → SenseVoice RKNN（模型沿用 `ai_demo/sensevoice_rknn`）→ 字幕 socket；
- 纯标点/噪声结果过滤；Qt 启动时常驻空闲（模型按需加载）。

### 实测（2026-12-11）
- 文本双向：安卓→板卡、板卡→安卓均显示正确（顶部/底部、30s 隐藏）；
- ASR 端到端：PC 虚拟麦克风（null-sink + remap source）播放 zh05.wav → 板卡识别
  `播放一首。` / `周杰伦的歌。`，板卡底部显示且 PC UI 收到 `subtitle "asr"`；
- 板卡本地播放同一 wav 不产生 ASR 字幕（tap 只取远端音频）。
- 确定性测试方法：
  `pactl load-module module-null-sink sink_name=captest` +
  `module-remap-source master=captest.monitor source_name=captest_mic` →
  `set_audio_device captest_mic` → `paplay --device=captest zh05.wav`；测试后恢复 `default` 并卸载模块。

## 板卡 UI 本地 PiP 修复（2026-12-10）

- 根因 1：板卡 Qt 设置持久化 `ui/renderLocal=false`，本地预览源从未启动。
  修复：`main_window.cpp` 改用 `ui/renderLocal2` / `ui/renderRemote2`（默认 true），
  PC/板卡 qt_console 重建，板卡已部署。
- 根因 2：自动媒体 glare（安卓本地媒体 reoffer 与板卡 rc 触发的 reoffer 相撞，
  双方互相拒绝），媒体协商卡死。修复：先完成本端 renegotiation，延迟 1.5s 再发 rc。
- 验证：板卡 GL `pip=738,342,264x148 pipOn=1 active=1/1`，local/remote 均 draw ok。

## 阶段 B 第二轮（2026-12-10）：自动媒体 / 悬浮球布局 / 网络表格 / 信令断开

- **自动媒体（仅控制端）**：`APP_ROLE != call` 且 DC open 时每通电话一次：
  本端前置 720p@30 + 音频；远端 480p@30 + 音频（rc 由本端发）。
- **默认摄像头**：`CameraController.frontDevice()`，启动即前置；设置面板默认选中前置。
- **悬浮球**：固定右上角，展开的 4 个球向下排；**PiP 可拖动**（8dp 阈值区分拖动/点击，
  点击仍切换主画面），位置写入 `ui.pipRect`。
- **ICE 默认 auto**，不持久化；测试可在空闲时切 relay/host/srflx 再呼叫。
- **网络窗口**：改为表格（通道 × 下行/上行/丢包，行：视频/音频/数据/总计）；
  新增本端/对端候选 `ip:port(type)`、relay 时的中继服务器地址、协议。
- **信令断开修复**：新增 `endCallLocally(reason)` 统一收口
  （挂断 / 对端离开 / signaling 断开 / ICE FAILED）：拆 PC、停音频、清媒体状态、
  关 DC、回首页；不做自动重连，首页"连接失败·点此重连"可手动重连。
  实测日志确认此前 bug 是 `Software caused connection abort` 后未收尾。
- **崩溃修复**：对已释放 `VideoTrack` 调 `removeSink/id` 会抛
  `IllegalStateException`，`closePeerConnection` / `attachRemote` / `applySenderParams`
  全部加 `runCatching`。
- **m-line 顺序**：`startCall` 固定为 `[video, audio, application]`（先建媒体
  transceiver，再建 DataChannel），使自动媒体后的 reoffer 顺序稳定。
- **已知限制**：通话中热切 ICE 仍可能在多次重协商（板卡新增 m-line）后失败——
  板卡按 JSEP 拒绝 m-line 顺序变化的 reoffer；测试请用"空闲切模式再呼叫"。
- 测试：`android_ui_converge_test.py` 31/31、`android_signal_loss_test.py` 8/8、
  `android_controls_test.py tablet` 30/30。

## 阶段 B：Android UI 收敛（crossdesk 风格）——第一版已完成（2026-12-10）

### 实现结果（as-built）

- 三屏：`home`（设备卡片）/ `video`（通话全屏，state 名沿用旧值兼容测试）/ `config`（旧 6 Tab）。
  默认启动进 home，启动即自动连信令（沿用上次服务器/名字，SharedPreferences 持久化）。
- 首页：`HomeView` 卡片网格（平板 3 列 / 手机 2 列），缩略图 + 名字 + 在线状态；
  卡片点击=呼叫；右上「刷新」「⚙ 高级」；来电全屏弹窗（接听/拒绝）。
- 通话页：远端全屏 + 本端 PiP（260x150dp）；主悬浮球展开 4 个功能球
  （网络/设置/调试/挂断）；调试=切到旧 6 Tab。
- 网络窗口：视频/音频/数据/总计码率与丢包、帧率分辨率、视频延时
  （`totalProcessingDelay/framesDecoded`，标注"抖动缓冲+解码"）、RTT、直连/中继、
  DTLS-SRTP、被控端编码器固定显示 Rockchip MPP、控制端解码器
  `decoderImplementation`；数据通道丢包固定 0；码率柱状图（最近 40s）。
- 设置面板：音频一个开关（本端 `audio_on/off` + 远端 `audio.on/off`，开关显示本端状态）；
  本端视频 开关+摄像头+三档；远端视频 开关+摄像头+三档；码率只读"自动（WebRTC BWE）"。
- 缩略图：通话中每 10s 用 `VideoSink` 在解码回调里**立即降采样**成 NV21 → JPEG，
  存 `filesDir/thumbs/<设备名>.jpg`，挂断后首页立即显示。
  ⚠️ 不能 retain 解码帧：会占住解码器输出缓冲池，表现为 framesDecoded 恒为 1、
  framesDropped 暴涨（已踩坑并修复）。
- `AppState` 新增：`ui.screen/ballsOpen/overlay/homeCards`、`net`（全部网络字段）、
  `home.cards`（含 thumb 标记）；旧字段与 state 名保持兼容。
- 调试 intent：`cmd=screen home|video|config`、`balls on`、`overlay network|settings|none`、
  `thumb`（立即抓缩略图）；旧 intent 全部保留。
- 测试：新增 `test/android_ui_converge_test.py`（20 项，全过）；
  回归 `test/android_controls_test.py tablet`（30 项，全过，仅把"配置"角标点击改为
  `cmd=screen config`）。

### 原始计划

### 首页（连接）

- 在线设备用**卡片网格**展示（每用户一个框图）：缩略图、名称、在线状态；
- 缩略图：通话中周期性抓取远端最后一帧，按设备名保存；
- 点击卡片呼叫；来电弹窗接受/拒绝；⚙ 进入高级（旧 6 Tab）。

### 通话页

- 远端全屏；本端 PiP（本端视频开启时）；
- 主悬浮球展开 4 个功能球：

| 功能球 | 图标 | 动作 |
|---|---|---|
| 网络状态 | 柱状图 | 网络窗口 |
| 设置 | 滑块 | 音频/本端视频/远端视频/档位 |
| 调试 | 虫子 | 旧 6 Tab 全屏 |
| 挂断 | 红色电话 | hangup |

### 网络窗口

- 视频/音频/数据/总计：输入码率、输出码率、丢包率（datachannel 丢包显示 0）；
- 显示帧率、分辨率；
- 视频延时：`totalProcessingDelay/framesDecoded`（处理链路近似）；
- 连接延时：candidate-pair RTT；
- 连接模式：直连/中继；
- 加密：DTLS-SRTP（是）；
- 被控端编码器：**Rockchip MPP**；
- 控制端解码器：`decoderImplementation`。

### 设置面板

- 音频通话：一个开关同时控制本地 `audio_on` 与远端 `audio.on/off`；
- 本端视频：开/关 + 摄像头 + 档位（480p/720p/1080p）；
- 远端视频：开/关 + 摄像头 + 档位；
- 码率：自动（只读）。

### 代码扩展

- Android `WebRtcSession.parseStats` / `AppState` 补：
  bytes、packets、lost、nack、jitter、candidate 类型/RTT、
  decoderImplementation、totalProcessingDelay/framesDecoded；数据通道 bytes；
- 缩略图抓取/保存/加载；
- 遥控 ops 已支持：`video.on/off/device/profile`、`audio.on/off` 等。

### 工作量

- 阶段 A：1–1.5 天；
- Android UI + 统计/网络窗口 + 测试：约 5–7 天。

## 执行顺序

1. 阶段 A 自动注册 + 测试；
2. 首页卡片 + 缩略图；
3. 通话页 + 4 功能球 + 设置面板；
4. 网络窗口（含统计扩展）；
5. 调试页收纳；
6. 测试与回归。
