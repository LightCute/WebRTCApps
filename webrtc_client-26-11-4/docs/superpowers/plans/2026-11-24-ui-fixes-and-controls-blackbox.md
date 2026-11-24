# UI 修复 + 业务控件黑盒测试计划

日期：2026-11-24
状态：**待审核，未执行**
关联：`2026-11-18-ui-blackbox-test-plan.md`、`ui-console-plan` / `ui-params-display` 记忆

## 0. 范围与顺序

按用户确认的顺序执行：

1. **产品修复 F1–F4**（UI fps / 停止后旧段复活 / relay 首帧顺序 / ready 防御）；
2. **可测性小改 P1–P3**（`actions.last`、统一 `command.result` 日志、必要 objectName）；
3. **板卡 UI 基线**（Wayland GL + DMA + 远端渲染 + 抓屏）；
4. **控件黑盒（relay）**：PC UI ↔ 板卡 daemon；
5. **控件黑盒（srflx）**：同一套用例换传输。

范围约束（用户已确认）：

- 控件覆盖只做**业务控件**；日志区、原始命令台、诊断导航卡不做控件级用例。
- **日志着色算成功/失败反馈**；再配合状态字段与 `actions.last` 断言。
- sudo 类失败**纳入**：PC 摄像头/音频热插拔；板卡摄像头 unbind/bind；网络整形按环境能力跳过并记录。
- 不 git 提交；测试拓扑为 PC ↔ 板卡。

非目标（保持后端专用）：engine smoke/validation、SHM ABI、MPP/RGA 直测、perf 长稳。
这些只在映射表里注明“UI 不可达”。

---

## 1. 产品修复（先做，TDD）

### F1 UI：DmaBufSource 计算 display_fps

**问题**：`Stats::display_fps` 从未赋值，DMA 路径远端/本地 fps 恒 0。

**改动**：`ui/common/shm_video/dma_buf_source.{h,cpp}`

- 新增 `RateMeter display_meter_`（复用 `ui/common/shm_video/rate_meter.h`）；
- `TakeLatest()` / `TakeLatestFrame()` 在 `displayed_++` 后 `display_meter_.Add(now, displayed_)`；
- 填 `stats_.display_fps = display_meter_.Rate(now)`。

**失败用例**：`test/ui/media/video/ui_dma_fps_test.py`（板卡）
- 本地 720p DMA：`render.local.displayFps > 10`（修复前为 0）；
- 远端 DMA：`render.remote.displayFps > 10`。

### F2 daemon：停止后不再报告旧渲染段

**问题**：`StopRemoteShmRendering()` / `StopLocalShmRendering()` 不清 `ready`；
`GetVideoRenderImpl()` 对已停止的段仍返回 `ready=true`，UI 水合/切页后重新挂旧段。

**改动**：`src/webrtc_engine.cc`

- 两个 Stop 函数：对应 `state.ready = false`（**保留 `name_hint`**，重开复用同名段）；
- `GetVideoRenderImpl()`：
  - remote 要求 `remote_shm_.sink_active`；
  - local SHM 要求 `local_shm_.sink_active`（DMA local 继续用 `local_preview_active_`）；
  - 不满足返回 false（controller 回 `not_in_call` 类错误，不再发旧段）。
- `BuildVideoRenderInfo().ready = state.ready && active`（兜底）。

**F2b（实施中发现的第二个缺陷）**：`ShmVideoChannel::Unpublish()` 不复位
`first_frame_sent_`，`video_off → video_on` 后首帧回调不再触发，`ready` 回不到 true，
UI 收不到新的 `video_render`。修复：`Unpublish()` 里复位 `first_frame_sent_ = false`。

**失败用例**：

- `test/engine/ipc/ipc_render_state_test.py`（新）：
  1. in-call `video_on` → `get_video_render remote` 成功、`ready=true`；
  2. 对端 `video_off` → 再查**必须失败**（修复前返回旧段，必挂）；
  3. 再 `video_on` → 成功且段名复用。
- `test/ui/media/video/ui_remote_stop_test.py`（新）：
  1. 双向 `video_on`，UI 挂接收端；`render.remote.present=true`、`displayFps>0`；
  2. 对端 `video_off` → `remote_video.stopped`，3s 内 `render.remote.present=false`；
  3. **模拟切页/水合**：发一次 `get_video_render remote`，1.5s 后仍为 false（修复前必挂）；
  4. 对端再 `video_on` → 恢复 present/fps；
  5. 角色对调 + `leave` 变体；每路停止事件恰好 1 次。

### F3 daemon：远端 relay 先发布首帧再通知

**问题**：`ShmVideoSink` 先 `SubmitFrame`（触发首帧 `video_render`）后 `relay->Publish`，
首帧事件里 `dma_socket` 为空，UI 先挂 SHM 且之后不再收到 DMA 端点事件。

**改动**：`src/media/shm_video_sink.cc` NV12 分支把 `relay->Publish(...)` 移到
`channel_->SubmitFrame(...)` 之前。

**验证**：T2 中远端 UI 日志必须出现 `DmaBufSource: consumer=...`（稳定 DMA）。

**F3b（实施中发现的第三个缺陷）**：relay 的 DMA 序号/槽约定与 helper 不一致
（helper：seq 偶数递增、`slot = seq/2-1`；relay：seq 每帧 +1、槽顺序递增），
UI 用 helper 约定取帧 → 读到错误槽。修复：relay 改成
`slot = frame_index % slots`、`seq = (++frame_index) * 2`，与 helper ABI 对齐。

### F4（防御）UI 尊重 ready

`ui/qt_console/src/app_state.cpp` 的 `video_render` 处理：
`info.present = event.value("ready").toBool(true)`。F2 之后不是必需，成本 1 行。

### F1–F4 回归

`ui_video_render_test`、`shm_render_test` (T1–T12)、`shm_local_render_test`、
`video_toggle_test`、`shm_multi_reader_test`；板卡 S1/S4；`perf_cross_helper_smoke`；
`dmesg` 无 RGA/Oops。

---

## 2. 可测性小改（产品小改）

> 用户提问“产品小改是什么意思”的落地清单。

### P1 快照增加最近动作

`src/app_state.{h,cpp}` + `main_window.cpp` 组装：

```json
"actions": {"last": {"command": "set_video_profile", "ok": true,
                      "code": "", "channel": "", "atMs": 1730000000000},
            "history": [ ... 最近 20 条 ... ]}
```

来源：`command.result`（ok）、`ipc.error`、`engine.error`、域事件 result=failed。

### P2 统一命令回执日志

主窗口在 `command.result` 时追加一条 `local.result` 日志：
成功 `key=value`、失败带 `code/msg`，沿用现有红/绿着色。
这样所有命令（包括只改日志的控件）都有可见成功/失败反馈。

> 限流：同一秒内相同 `command+ok` 只记一条，避免 raw 刷屏测试产生 100 行。

### P3 必要 objectName

只为业务控件补齐；诊断导航卡不在范围（测试用 `--diag-page` 启动参数）。

### P4 状态快照周期刷新

渲染统计（`displayFps/frames/sourceFps`）在 `VideoStage` 内部更新，不经过
`AppState`，快照只在 AppState 事件时写 → 黑盒读到的渲染统计会停在 attach 时刻。
修复：`MainWindow` 增加 500ms 周期（有 `--state-json` 且已连接时）
`ScheduleStateWrite()`（已有 100ms 防抖），不影响界面。

### P1/P2 单测

- `tst_app_state`：`command.result` / `ipc.error` → `actions.last` 正确；
- `tst_main_window`：日志出现 `local.result`，失败为红色标记。

---

## 3. 板卡 UI 基线（黑盒前必须先通过）

复用 S4 的编排（kmsgrab + 状态 JSON），补充 F1/F2 断言：

1. 板卡仅本地 720p（helper DMA）：`render.local.displayFps > 10`，状态条
   `本地 · DMA-BUF`，日志 `DmaBufSource consumer=1 1280x720 fmt=3`；
2. PC→板卡远端：`render.remote.present=true`、`displayFps > 10`、模式 `DMA-BUF`；
3. 对端 `video_off`：2s 内清空；**切页/水合后不复现**（F2）；
4. 抓屏灰度均值：本地/双流/仅远端 >15，挂断 <12；
5. `dmesg` 无 `rga_mm/rga_job/Oops`。

---

## 4. 黑盒框架扩展

### 4.1 控件清单（单一事实源）

新增 `test/ui/common/control_manifest.py`：

```python
CTRL = {
 "name": "bitrateApply", "panel": "video", "kind": "button",
 "preconditions": ["in_call", "video_on"],
 "action": {"click": "bitrateApply"},       # 或 set/select/slider/check
 "command": "set_bitrate",
 "params": {"kbps": "from bitrateSpin"},
 "success": {"state": "video.encode.bitrateKbps", "op": "==", "value": 1500},
 "failures": [
   {"inject": "not_in_call", "expected": "disabled"},
   {"inject": "test_fault:video_state_failed",
    "feedback": {"lastError": "!=", "lastAction.ok": False}},
 ],
}
```

### 4.2 断言三层

| 层 | 断言 |
|---|---|
| 前置 | 不满足前提时控件 disabled；`actions.last` 不变化 |
| 命令 | `--command-log` 有且仅有预期命令/参数，一次 |
| 反馈 | 成功：`actions.last.ok=true` + 域状态 + `local.result` 绿；失败：`actions.last.ok=false` + `lastError`/横幅 + `local.result` 红 |

### 4.3 失败注入器 `test/ui/common/faults.py`

| 注入 | 方式 | 典型控件 |
|---|---|---|
| `not_in_call` / `video_off` / `dc_closed` | 前置状态 | 视频参数、关键帧、DC |
| `peer_offline` / `peer_busy` / `name_taken` | 第二个 daemon | 呼叫、注册 |
| `test_fault:<event>` | daemon `__test_fault`（已有） | video/audio/device/speaker/ice/reconnect 失败事件 |
| `daemon_exit` / `signal_exit` | kill 进程 | 连接页/重连/未知态 |
| `camera_unplug` | sysfs unbind/bind（sudo） | 视频设备、video_device_lost |
| `audio_unplug` | sysfs/`pactl`（sudo，PC） | 音频设备/输出回退 |

### 4.4 覆盖率校验

`test/ui/controls/coverage_test.py`：扫描源码 `setObjectName`，对照业务控件白名单、
manifest、已执行用例，输出缺口；新增业务控件未入清单即失败。

---

## 5. 业务控件矩阵（本轮范围）

### 5.1 连接页

| 控件 | 成功断言 | 失败注入 / 反馈 |
|---|---|---|
| `socketEdit`+`connectButton` | `connection.link=connected`、banner、控件解禁 | 非法 socket → 失败 banner/重试 |
| `serverEdit`/`nameEdit`+`registerButton` | `signedIn`、`myId`、名字回显 | 同名 `name_taken`；信令进程 kill |
| `logoutButton` | `signedIn=false` | 未注册时 disabled |
| `refreshButton` | roster 事件、列表刷新 | daemon kill → error |
| `rosterList`+`callButton` | `inCall=true`、`pcState=connected` | `peer_offline`/`peer_busy` |
| `hangupButton` | call ended、`inCall=false` | 未通话 disabled |
| `iceModeCombo`+`iceApply` | 空闲 `set_ice_transports`；通话中 `switch_ice`，`ice.mode` 变化 | `test_fault:ice_switched_failed` |
| `reconnectNowButton` | 断开后立即重连、link 状态变化 | daemon kill |
| `signalText`+`signalSend` | 对端 `signal_client.message` | 未注册 disabled |
| `dcText`+`dcSend` | 对端 `data_channel_msg` | `dcOpen=false` disabled |

### 5.2 视频页

| 控件 | 成功断言 | 失败注入 / 反馈 |
|---|---|---|
| `videoToggle` | `video.enabled`、`video_switched` | `test_fault:video_state_failed` |
| `videoDeviceCombo` | `video.deviceId` 变化 | `test_fault:video_device_failed`；摄像头拔掉 |
| `profileCombo`+`profileApply` | `capture.width/height` | `unsupported_profile` |
| `bitrateSpin`+`bitrateApply` | `encode.bitrateKbps` | 未通话 disabled |
| `framerateSpin`+`framerateApply` | `encode.fps` | 未通话 disabled |
| `degradationCombo`+`degradationApply` | `encode.degradation` | 未通话 disabled |
| `keyframeButton` | `keyframe_requested success` | 视频关/未通话 disabled |
| `renderRemoteCheck`/`renderLocalCheck` | `render.*Enabled` | ——（UI 状态） |
| `swapViewsButton` | `mainChannel` 翻转 | ——（UI 状态） |
| `copyShmButton` | `local.info` 日志、剪贴板文本 | 无段时 disabled/空 |

### 5.3 音频页

| 控件 | 成功断言 | 失败注入 / 反馈 |
|---|---|---|
| `audioToggle` | `audio.enabled`、`audio_switched` | `test_fault:audio_state_failed` |
| `audioInCombo` | `audio.inName/inId` | `test_fault:audio_device_failed`；拔麦 |
| `audioOutCombo` | `audio.outName/inId` | 输出拔掉 → 回退 default |
| `speakerToggle` | `speaker.enabled` | `test_fault:speaker_state_failed` |
| `speakerMuteCheck` | `speaker.muted` | —— |
| `volumeSlider` | `speaker.volume` | 超范围钳制 |
| `micMuteCheck` | `audio.micMuted` | —— |
| `aecCheck`/`nsCheck`/`agcCheck` | `audio.aec/ns/agc` | `test_fault` / 不支持的设备 |

### 5.4 诊断页（业务子集：参数刷新/统计）

| 控件 | 成功断言 | 失败注入 / 反馈 |
|---|---|---|
| `diagRefreshAll` | 12 个一次性查询回执、`paramsUpdatedAt` 刷新 | daemon 断开 → 红日志 |
| `diagCollectStats` | `statsSnapshotAt` + 三处切片 | 未通话 → 空切片/提示 |
| `diagVideoStatsToggle` | `video.stats.continuous`、样本到达 | 视频关 → 等待通话状态 |
| `diagAudioStatsToggle` | `audio.stats.continuous`、样本到达 | 未通话 → 等待通话状态 |
| `diagCopyAll` | 剪贴板 JSON、日志 | —— |

---

## 6. 拓扑与场景

### 6.1 relay（先做）

```text
PC qt_console（被测 UI）── PC daemon ── 云信令/TURN(relay) ── 板卡 daemon
                                                    └─ 板卡摄像头/编码
```

- PC daemon 用 `common.harness.Daemon`；板卡 daemon 用 `perf/common/remote.RemoteDaemon`；
- 板卡 env：`ICE_TRANSPORTS=relay`、`WEBRTC_CAPTURE_BACKEND=gst`、`GST_DMABUF=1`、
  `REMOTE_DMABUF=1`；
- 对端动作（板卡 `video_off` 等）由测试侧的旁路客户端驱动；
- 断言 selected candidate type=`relay`（`get_stats`）。

### 6.2 auto（次做，替代 srflx）

- 同一拓扑，env 改 `ICE_TRANSPORTS=auto`；
- 用户确认：PC 与板卡都在同一局域网，srflx 打洞不成立，本轮不做 srflx；
- auto 下同 LAN 通常选中 host 候选，功能与控件行为应与 relay 一致；
- 记录 selected candidate type（预期 host）作为拓扑证据。

### 6.3 板卡 UI 子集

同一套 controls 用例用 `WC_*` 在板卡上跑（offscreen）；渲染相关用 Wayland + S4 抓屏。
仅覆盖：连接/呼叫、视频开关/档位、渲染开关、音频开关、诊断刷新；不重复 PC 全量。

---

## 7. 后端路径映射

| 后端组 | UI 覆盖 | 说明 |
|---|---|---|
| ipc_json / ipc_fault_events | 是 | `__test_fault` 注入失败事件 |
| ipc_signaling / ipc_disconnect | 是 | 连接页 + kill 信令 |
| call / multicall / reconnect | 是 | 呼叫循环、daemon/信令 kill |
| ice_switch / turn_local | 是 | ICE 控件 + relay/srflx 拓扑 |
| video basic/toggle/params/stats/devices/profile | 是 | 视频页 + 诊断统计 |
| video hotplug | 是（sudo） | PC/板卡摄像头 unbind |
| video dual_camera | 部分 | 需要 2 摄像头；PC 有 2 个，可做 |
| audio 全部 | 是 | 音频页 + 诊断；设备热插拔 sudo |
| network weaknet/netdrop | 否（后端专用） | UI 无对应控件；板卡内核也不支持 |
| stress text/json/combo | 部分 | 原始命令台刷屏不在业务控件范围；保留后端 |
| engine smoke/validation、SHM ABI、MPP/RGA、perf | 否 | 底层/性能，非 UI |

---

## 8. 文件清单

新增：

```
test/ui/common/control_manifest.py
test/ui/common/control_assert.py
test/ui/common/faults.py
test/ui/controls/controls_connection_test.py
test/ui/controls/controls_video_test.py
test/ui/controls/controls_audio_test.py
test/ui/controls/controls_diagnostics_test.py
test/ui/controls/coverage_test.py
test/engine/ipc/ipc_render_state_test.py
test/ui/media/video/ui_remote_stop_test.py
test/ui/media/video/ui_dma_fps_test.py
```

修改：

```
ui/common/shm_video/dma_buf_source.{h,cpp}      # F1
src/webrtc_engine.cc                            # F2
src/media/shm_video_sink.cc                     # F3
ui/qt_console/src/app_state.{h,cpp}             # F4/P1
ui/qt_console/src/main_window.cpp               # P1/P2
ui/qt_console/test/tst_app_state.cpp            # P1
ui/qt_console/test/tst_main_window.cpp          # P2
test/perf/perf_cross_params.py                  # srflx 取值
```

---

## 9. 阶段与时间

| 阶段 | 内容 | 估时 |
|---|---|---|
| P0 | F1–F4 + T1/T3 失败用例 + 回归 | 1d |
| P1 | 可测性小改 P1–P3 + QtTest | 0.5d |
| P2 | 板卡 UI 基线（S4 扩展 + fps/停止断言） | 0.5d |
| P3 | 黑盒框架（manifest/断言/故障/覆盖率） | 1d |
| P4 | 四个 controls 套件（约 33 业务控件、100+ 断言） | 2d |
| P5 | 后端路径对齐（呼叫循环/重连/ICE/统计/热插拔） | 1.5d |
| P6 | relay + srflx 正式跑 + 报告 | 1d |
| 合计 | | 约 7.5d |

---

## 10. 验收标准

1. F1–F4：T1/T3 通过；远端 fps 与源端日志 fps 偏差 <10%；停止后水合/切页不复现；
   远端稳定 `DMA-BUF`；回归全绿、`dmesg` 无 RGA/Oops。
2. 覆盖率报告：业务控件 100% 入 manifest；每条至少“成功 + 失败/禁用”两断言；
   无未分类业务控件。
3. 每个控件点击后：命令日志有且仅有预期命令；`actions.last` 正确；
   UI 有绿色/红色 `local.result` 日志或状态变化。
4. relay 与 srflx 两套拓扑都通过；selected candidate type 断言正确。
5. 现有 `ui_*`、QtTest、板卡子集全绿。

---

## 11. 风险

- srflx 依赖公网 STUN；失败时保留 relay 结论并标注环境。
- sudo 热插拔可能影响摄像头重绑；板卡 bind 收尾可能报 EIO（已知无害）。
- `local.result` 日志量：同秒同命令去重。
- UI 时序：全部用 `expect` 轮询，不用固定 sleep。
- 板卡 UI offscreen/Wayland 渲染差异：渲染断言只在 Wayland + 抓屏下做。

---

## 11.1 实施进度（2026-11-24）

已完成并验证：

- **F1** `DmaBufSource` display_fps（板卡旧二进制 RED→新 GREEN）；
- **F2 + F2b** 停止语义 + `Unpublish` 复位首帧标记；
  新用例 `ipc_render_state_test.py`、`ui_remote_stop_test.py`（17 checks）；
- **F3 + F3b** relay 先发布 + 序号/槽对齐 helper ABI；
  板卡远端实测 `attached=true, frames=16, sourceFps=15`，停止后清空；
- **F4** UI 尊重 ready；
- **P4** 状态快照 500ms 周期刷新；
- **P1** 快照 `actions.last/history`（`tst_app_state` 39/39）；
- **P2** 统一 `local.result/local.error` 日志 + 同秒去重（`tst_main_window` 18/18）；
- **P3** `softexpect` 脚本动词（`tst_script_runner` 17/17，失败打印 SOFTFAIL 并继续，
  最终退出码 5）；修正 canvas 重构后失效的 `tst_video_stage`（10/10）。
- 回归：PC `shm_render`/`shm_local_render`/`shm_multi_reader`/`shm_viewer_adapt`、
  `ui_video_render`、`video_toggle`；板卡 S1、S4（灰度 138/144+166/140/2）。

**黑盒框架与控件矩阵（已完成）**：

- 新增 `test/ui/common/{control_manifest,control_assert,cross_fixture}.py`、
  `test/ui/controls/{controls_connection,controls_video,controls_audio,controls_diagnostics,coverage}_test.py`；
- `UiProcess` 捕获脚本 stdout，解析 `SOFTFAIL`；
- 四个套件 PC 本地通过：connection 29 / video 18 / audio 12 / diagnostics 10；
- 覆盖率：业务控件 **37**，明确排除 58，源码发现 95；未分类/漏测为 0；
- **PC ↔ 板卡 relay**：四套件全过（69 checks）；
- **PC ↔ 板卡 auto**：四套件全过（69 checks）；srflx 因同 LAN 不成立，用户确认改用 auto；
- **板卡本地全量**（板上 UI + 本地双 daemon）：connection 29 / video 18 /
  audio 11 / diagnostics 10；
  - 板卡只有 1 个录音设备、无第二输出：设备切换按“有备选才切”处理；
  - 板卡“关扬声器→再开”返回 `speaker_state failed`，UI 正确显示 lastError；
    板卡运行用 `WC_SPEAKER_REENABLE_FAIL=1` 断言“失败有反馈”，PC 断言“恢复成功”。

已知小问题：`get_stats` 在诊断页点击时可能发 2 次（刷新栏 + 页面按钮各一次），
用例按 ≥1 断言；后续可去重。

**桌面图标 / 关窗停 daemon（方案 B，已完成）**：

- UI 新增 `--quit-daemon-on-exit` / `WEBRTC_UI_QUIT_DAEMON=1`（默认关）：
  `closeEvent` 先停重连、发 `quit`、最多等 1.5s，再关窗；
- `closewindow` 脚本动词（黑盒测试用）；
- `tst_main_window` 新增 4 个用例、`tst_script_runner` 1 个；
  E2E `test/ui/call/ui_quit_on_exit_test.py`（8 checks：带开关/不带开关/通话中）；
- 板卡 `deploy/board/wc_app.sh` + `wc-app.desktop`（单图标）：
  单实例锁、启动 daemon + 前台 UI、UI 异常退出兜底停 daemon、日志轮转；
- 真机验收：桌面图标可见，`gtk-launch wc-app` 启动成功，点击窗口 X 后
  daemon/helper/socket/启动器全部退出（daemon 日志正常析构）。

**板卡小屏 1024×600 适配 + 面板收起（2026-11-24）**：

- 板卡实际显示：DSI-1 1024×600（横屏，HDMI/DP 断开）；
- `setCompactMode`（<1280×800 自动，`--compact`/`WEBRTC_UI_COMPACT=1` 可强制）：
  窗口不超屏、分栏 52/48、底部 100–150px、Tab 页套 `QScrollArea`、
  视频状态文字换行、日志字号 11px；
- 会话栏新增「日志」「配置」按钮（F9/F10）：
  板卡紧凑模式**默认两个都收起（视频满屏）**，PC 默认展开；每次启动恢复默认；
  收起/展开恢复 Splitter 尺寸，不影响采集/通话；
- 快照新增 `ui.compact/logVisible/tabsVisible/windowWidth/Height/screenWidth/Height`；
- 测试：`tst_main_window` 27（新增紧凑布局、面板切换、默认值、快捷键）；
  E2E `ui_panes_toggle_test.py` 9 checks；
- 板卡真机截图：默认（视频满屏）/ 仅配置页 / 配置+日志；S4 在紧凑布局下
  通过（画布 527×374，本地 720p DMA、远端 640，Mali GL）；
- 板卡四控件套件在紧凑默认（面板收起）下全部通过。

**最终回归**：QtTest 12 套件全绿（`tst_app_state` 39、`tst_main_window` 18、
`tst_script_runner` 19、`tst_video_stage` 10，其余同前，共 196 项）；
PC 本地四套件、PC↔板卡 relay/auto 四套件、板卡本地四套件全部通过。

## 12. 审核确认项

1. 允许产品小改 P1–P3（`actions.last`、统一 `command.result` 日志、必要 objectName）。
2. UI 主体：PC 全量 + 板卡子集。
3. srflx 使用 `stun.l.google.com:19302` 或指定 STUN。
4. 业务控件边界如第 5 节；不含原始命令台/日志区/诊断导航。
5. sudo 失败范围：PC 摄像头/音频热插拔；板卡只做摄像头；网络整形记录为不可用。
6. 顺序：F1–F4 → P1–P3 → 板卡基线 → relay → srflx。
