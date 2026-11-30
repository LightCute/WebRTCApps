# qt_console

WebRTC daemon（`webrtc_engine_main`）的桌面控制台：通过 unix socket 用 JSON/文本双通道控制信令、通话、视频、音频与设备；远端/本地视频直接从后端 SHM 段读帧渲染（SHM 读取模块与 `qt_shm_viewer` 共用）。

机器人底盘串口协议（远端客户端 → 板卡 → 单片机，含 MCU 解析/电机驱动参考实现）见 [docs/robot_serial_protocol.md](docs/robot_serial_protocol.md)。

## 构建

```bash
mkdir -p apps/ui/qt_console/build
cd apps/ui/qt_console/build
qmake ../qt_console.pro
make -j$(nproc)
```

产物在 `build/qt_console`，源码目录不落构建文件。

## 运行

```bash
./qt_console --socket /tmp/webrtc_engine.sock
```

默认打开窗口，不自动连接。会话栏填 socket 路径后点“连接”；daemon 已在运行时状态会自动水合（不会重新注册，避免挂断正在进行的通话）。

常用参数：

| 参数 | 说明 |
|---|---|
| `--socket <path>` | 预填 unix socket 路径 |
| `--server <ip:port>` | 预填信令服务器 |
| `--name <n>` | 预填注册名 |
| `--auto-connect` | 启动后自动连接 socket |
| `--auto-register` | 握手后自动注册（仅当 daemon 未登录） |
| `--script <file>` | 运行测试脚本后退出 |
| `--screenshot <png> --screenshot-after-ms <n>` | 定时截图 |
| `--exit-after-ms <n>` | 定时退出（测试兜底） |
| `--size <WxH>` | 初始窗口尺寸（测试用） |
| `--tab <n>` | 启动时切到指定 tab（测试用） |
| `--diag-page <n>` | 诊断页启动时选中第 n 张导航卡（测试用） |
| `--state-json <path>` | 状态变化时原子写 AppState 快照（测试用） |
| `--command-log <path>` | 追加 UI 实际发出的命令（JSONL，测试用） |
| `--reconnect-delay-ms <n>` | socket 断线重连延迟（测试用，默认 2000） |

## 命令面板

- 通栏会话栏：只保留连接点、socket 路径、连接/断开、五个状态胶囊（信令/DC/视频/音频/扬声）。
- 连接 tab：链路状态条（断开重试/同步中 + 立即重连）、当前通话状态、信令注册/注销、在线名单（刷新/呼叫/挂断）、ICE（模式/应用/ICE 重连）、数据通道/信令消息。
  - ICE 应用按钮文字随状态切换：“设为下次呼叫模式”（`set_ice_transports`，空闲）/“立即切换并重连”（`switch_ice`，通话中）。
  - 后端 IPC 断开时保留最后已知通话并显示“通话状态未知（后端断开）”；自动重试期间状态条显示重试次数与倒计时。
- 视频 tab：两段平铺。采集设置（开关、设备、名称/ID/合成标记、采集档位、采集格式、码率/帧率/降级、强制关键帧、**远端渲染/本地渲染开关**，默认都开启）+ 渲染（remote/local 段名、格式、分辨率、槽大小/槽数、ready）。周期统计与 `get_stats` 切片只在诊断页；视频页无手动刷新按钮，切页自动补查参数与渲染段。
- 左侧视频舞台：覆盖式 PiP——主画面铺满，另一路悬浮右下角（宽 26%，16:9，细边框），可点「交换」互换主/副（远端也可以是 PiP）；底部状态条显示主画面分辨率/帧率，右上角提供「复制段名」。直接读 SHM 渲染（约 60fps，latest-frame 自动丢帧）；关闭对应开关即停止读段，`video_off` 后显示“无信号/stale”。开关持久化到用户配置。
- 音频 tab：三段平铺。音频设置（开关、录音/播放设备、当前设备信息、运行采样率/立体声、麦克风静音、ADM 不可用警告）+ 扬声器（硬开关/软静音/音量）+ 音频处理（AEC/NS/AGC）。麦克风静音是软件静音（采集帧清零、RTP 继续发静音包，设备不关闭）；无手动刷新按钮，切页自动补查。
- 诊断 tab：在右侧常规区域显示（视频占位保持可见）。顶部窄栏：最近错误、快照时间、刷新全部（12 条单次查询）、抓取性能快照（`get_stats`）、复制快照。左侧四张导航卡（连接 / 视频 / 音频 / 原始数据），右侧为选中页详情：
  - **连接**：连接状态、ICE 配置（含 TURN 密码）、传输与候选对、候选表、RTP 三张表、最近 SDP/候选。
  - **视频**：参数全量、设备清单（默认档位）、能力完整表、渲染通道、周期统计（开关/间隔/状态）、快照切片。
  - **音频**：状态、配置（source/pending、APM 树只读）、设备完整表、周期统计、快照切片。
  - **原始数据**：41 条接口清单、状态快照 JSON。
  - 切到诊断 tab 自动拉取全部单次查询；参数区显示“更新于”，快照显示“采集于”。三层口径：
  - 状态/参数：`peer_connection_status`/`get_ice_config`/`get_video_status`/`get_audio_status`/`get_audio_config`/设备列表。
  - 性能快照：`get_stats`，按“本机接收/本机发送/远端反馈”展示（视频含 `frames_decoded/frames_dropped`）。
  - 周期性能：`set_video_stats`/`set_audio_stats`，页首动作区开关 + 间隔 + 状态（未开启/等待通话/收集中/过期）。
- 事件日志：全部/信令/媒体/错误过滤，暂停/清空；每行显示关键字段，tooltip 为完整 JSON。成功事件绿色、失败红色、普通灰色；错误过滤器同时覆盖 `local.error` 与 `result=failed`。
- 设备下拉统一显示 `名称 · 稳定短标识`（视频为端口链，音频为短哈希）；诊断页设备表显示完整 ID 与可用/默认标记。
- 原始命令台：JSON/文本切换、历史（↑↓）、命令名补全；41 条命令全部可发。

原始命令台 JSON 模式输入命令行（如 `call 42`、`set_audio_device USB MIC Mono`），由共享参数表编码成 JSON；整行以 `{` 开头时按完整 JSON 原样发送。文本模式整行原样发送。

## 测试脚本 DSL

```
wait 500
cmd video_on
cmdtext get_video_status
expect state.video.enabled == true
expect state.roster.0.name == beta
set rawConsoleEdit get_video_status
click rawSendButton
select rosterList beta
slider volumeSlider 60
check aecCheck off
dumpstate /tmp/state.json
screenshot /tmp/ui.png
exit 0
```

- `click <objectName>`：按钮/复选框走 click()，其他控件发送鼠标事件（含诊断导航卡）；`tab <n>` 切换主 tab。
- `set` 填 QLineEdit/QPlainTextEdit；`select` 选 QComboBox/QListWidget（文本/数据/索引）；`slider` 设 QSlider/QSpinBox；`check` 设勾选。
- `dumpstate <path>` 立即写状态快照；`expect` 支持数组下标，路径来自 `AppState::snapshot()`（`state.` 前缀可省略），默认 5 秒超时。
- 退出码：0 成功，2 脚本/命令错误，3 expect 超时，4 截图失败。

## 测试

```bash
# 后端 JSON 通道 + 文本回归
cd apps/webrtc_client-26-11-4
python3 test/engine/ipc/ipc_json_test.py

# UI 单元/控件测试（test/build 下逐个构建）
cd apps/ui/qt_console/test/build
qmake ../tst_command_registry.pro && make -j && QT_QPA_PLATFORM=offscreen ./tst_command_registry
# 同法：tst_backend_client / tst_app_state / tst_event_log / tst_panels /
#       tst_video_stage / tst_script_runner / tst_main_window /
#       tst_device_label / tst_diagnostics / tst_stats_controller

# 端到端 / JSON 接口覆盖
cd apps/webrtc_client-26-11-4
python3 test/integration/ui_console_e2e_test.py   # UI E2E（2 daemon + qt_console）
python3 test/integration/stress_json_test.py      # JSON 41 命令/错误码/风暴（3 daemon）

# UI 黑盒脚手架冒烟（Phase 0：state-json / command-log / 脚本动词）
python3 test/ui/smoke/ui_smoke_test.py

# UI 黑盒 Phase 1：连接/注册/重连、呼叫/来电/错误/消息
python3 test/ui/call/ui_connect_test.py
python3 test/ui/call/ui_call_test.py

# UI 黑盒 Phase 2：视频/音频面板（设备/档位/开关/参数/统计/渲染）
python3 test/ui/media/video/ui_video_test.py
python3 test/ui/media/audio/ui_audio_test.py
```

`ui_console_e2e_test.py` 只覆盖 UI E2E（连接/注册/呼叫/音视频/截图/attach 不重注册）；
`stress_json_test.py` 是 `stress_text_test.py` 的 JSON 版本（41 命令、全部确定性错误码、
信封错误、name_taken/connect/quit、视频开关与 bitrate 刷屏、100 条非法命令、
双客户端定向回执、call/leave 循环），运行约 1–2 分钟。
`test/ui/smoke/ui_smoke_test.py` 验证 UI 黑盒脚手架：状态快照、命令日志、脚本动词，
以及运行中注册新客户端时的 roster 变化。

## 已知限制

- 不管理 daemon 进程：只连接已在运行的实例。
- 不内嵌视频渲染：`VideoStage` 只显示 SHM 段名并支持复制；画面用 `qt_shm_viewer`。
- 面向桌面 1080p；未做 1024×600 板卡布局与触摸适配。
- 单会话；不支持同时连接多个 daemon。
- `set_audio_config` 全量键与视频能力树仍走原始命令台。
- 命令行受 daemon 8 KB 行上限约束。
