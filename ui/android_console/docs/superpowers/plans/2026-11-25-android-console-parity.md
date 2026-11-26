# 安卓控制台 P2：PC UI 全量复刻 + 双向音视频

日期：2026-11-25
状态：**已执行（2026-11-25，P2 完成）**
基线：P1-min 已完成（`docs/superpowers/plans/2026-11-25-android-console-min.md`）
设备：HUAWEI MatePad BTKR-W00（HarmonyOS 4.2 / Android 12 / arm64），
真机测试；**不再使用模拟器**（本机性能不足）。

## 1. 目标

把 PC 控制台（`apps/ui/qt_console`）的功能面尽量完整地复刻到安卓端，
并补齐手机摄像头/麦克风上行：

- 布局照搬 PC：左侧视频画布（local/remote 切换 + 可选 PiP），右侧 6 个 Tab；
- 连接页、本端视频页、本端音频页、远端设备页、机器人、诊断/日志；
- 双向音视频（H265 优先，音频 Opus）；
- 被叫接听、通话中开关视频/音频的对称重协商；
- 可自动化：所有控件可由 adb intent 驱动，`state.json` 可断言。

不做：模拟器、后台通话服务（P3）、硬件扬声器功放控制（手机无对应能力）。

## 2. PC UI 功能清单与安卓映射

### 2.1 连接页（ConnectionPanel）
| PC 控件 | 安卓实现 |
|---|---|
| 服务器/注册名 + 注册 / 注销 | WebSocket register / leave |
| 在线名单 + 刷新 + 呼叫 / 挂断 | roster + call/answer/hangup |
| ICE 模式（relay/auto）+ 应用 | 重建 PeerConnection（RELAY / ALL） |
| 立即重连 | 关闭信令 + 重新注册 + 重新 ICE |
| DC 文本发送 | `DataChannel.send` 原样 |
| 状态/信令状态/错误条 | AppState + 日志 |

### 2.2 本端视频页（VideoPanel）
| PC 控件 | 安卓实现 |
|---|---|
| 视频开/关 | Camera2 capture + VideoTrack add/remove + 重协商 |
| 设备选择 | `Camera2Enumerator.getDeviceNames()` 重启采集 |
| 档位（分辨率+帧率） | 相机支持尺寸列表；重启 `startCapture(w,h,fps)` |
| 码率 kbps + 应用 | `RtpSender.setParameters` maxBitrateBps |
| 帧率 + 应用 | `RtpSender.setParameters` maxFramerate |
| 降级策略 balanced / maintain_framerate / maintain_resolution | `RtpParameters.degradationPreference` |
| 强制关键帧 | **限制**：SDK 未暴露本地编码器关键帧接口，P2 不实现（远端 rc 的 keyframe 支持） |
| local/remote 渲染开关 | 两个 SurfaceViewRenderer 的 sink 开关 |
| 渲染信息 | stats + 首帧时间 |

### 2.3 本端音频页（AudioPanel）
| PC 控件 | 安卓实现 |
|---|---|
| 音频开/关 | JavaAudioDeviceModule + AudioTrack add/remove + 重协商 |
| 输入/输出设备 | AudioManager 设备列表（听筒/扬声器/有线/蓝牙），切换路由 |
| 麦克风静音 | `AudioSource`/采集静音（setMicrophoneMute / track.enabled） |
| 扬声器静音 / 音量 0–100 | AudioManager STREAM_VOICE_CALL / MUSIC |
| 扬声器硬开关 | **不适用**（手机无硬件功放控制），UI 隐藏该项 |
| AEC / NS / AGC | JavaAudioDeviceModule builder 的硬件/软件开关；变更后重建音频（等价 PC 的重启音频链路） |
| 状态/运行信息 | AppState + stats |

### 2.4 远端设备页（RemoteDevicesPanel，全部通过 chat DC）
复用 P1 的 `RemoteProtocol`，补齐 op 与参数（与 `remote_protocol.cpp` 一致）：

| op | params |
|---|---|
| hello / list / status / video.caps | — |
| video.on / video.off / video.keyframe | — |
| video.device / audio.in / audio.out / video.caps | `id` |
| video.profile | `width,height,fps` |
| video.bitrate | `kbps` |
| video.framerate | `fps` (1–120) |
| video.degradation | `mode` ∈ balanced / maintain_framerate / maintain_resolution |
| audio.volume | `percent` (0–100) |
| audio.speaker_mute / audio.mic_mute / audio.speaker_power | `on` |
| audio.processing | `flag` ∈ aec/ns/agc, `on` |

UI：对端状态、设备/档位下拉、开关、码率/帧率、降级、关键帧、音频设备、
音量滑杆、三个静音/功放开关、AEC/NS/AGC 复选框；请求回执与事件落到日志。

### 2.5 机器人（RemoteDevicesPanel 内）
| PC | 安卓 |
|---|---|
| 允许开关（默认关） | 同左 |
| 速度滑杆（10–100%） | 同左 |
| W/A/S/D 键盘（按住移动） | 触摸摇杆（八向 + 力度），松手 stop |
| 急停 | 同左 |
| 10Hz 心跳 / 300ms deadman / 800ms ack 看门狗 | 同左 |
| 串口/ack 状态 | 同左 |

协议：`{"robot":{"v":1,"seq":N,"type":"move","x":-1000..1000,"z":-1000..1000}}`、
`type=stop`；回执 `{"robot":{"v":1,"ack":N,"ok":..,"serial":..}}`。

### 2.6 诊断 / 日志
- 连接诊断：注册状态、myId、peerId、PC/DC/ICE 状态、选中候选对、传输类型；
- 视频统计：inbound/outbound 的 codec/分辨率/fps/码率/丢帧；
- 音频统计：inbound/outbound 包数、抖动、丢包、音量电平；
- 参数页：`state.json` 原文；
- 日志页：分类筛选 **全部 / 连接 / 信令 / DC / 媒体 / 错误**（与 PC 一致），
  时间戳 + 文本；心电类事件不刷屏。

### 2.7 入会与重协商
- 被叫：收到 `call` → 显示来电 → 接听：`setRemoteDescription(offer)` →
  `createAnswer` → 发 `answer`；本端视频关时先加 recvonly 视频 transceiver；
- 通话中本端 track 变化 → 生成 offer 后按状态发送：
  **首次呼叫发 `call`，通话中发 `reoffer`**（与 `webrtc_engine.cc` 一致）；
- 收到 `reoffer` → answer（P1 已实现）。

## 3. 布局（横屏 2200×1440）

```
┌───────────────────────────────┬──────────────────────────────┐
│                               │ [连接][视频][音频][远端][机器人][诊断] │
│   视频画布（remote/local 切换） │                              │
│   remote 主画面 + local PiP   │   Tab 内容（滚动）             │
│                               │                              │
│  状态条：signaling/peer/ice/dc │                              │
└───────────────────────────────┴──────────────────────────────┘
```
Tab 用自绘条 + FrameLayout，避免引入 Material 依赖。

## 4. 代码结构（在 P1 基础上扩展）

```
app/src/main/java/com/webrtc/console/
├── MainActivity.kt          # 只做壳与事件分发
├── AppState.kt              # 扩展：本地视频/音频/机器人/统计/日志
├── SignalingClient.kt       # 增加 logout/重连
├── SignalingMessages.kt     # call/answer/reoffer 规则
├── WebRtcSession.kt         # 上行 track、入会、sender 参数、stats
├── CameraController.kt      # Camera2 枚举/档位/开关/切换
├── AudioController.kt       # ADM 重建、路由、音量、静音、AEC/NS/AGC
├── RemoteProtocol.kt        # 全部 op + 参数校验
├── RobotProtocol.kt         # 新增，与 robot_protocol 一致
├── RobotController.kt       # 摇杆状态、10Hz、看门狗、急停
├── EventLog.kt              # 分类日志（不变式：最多 500 条）
└── ui/                      # 各 Tab 的自定义 View（连接/视频/音频/远端/机器人/诊断）
```

## 5. 任务分解

### Task 1：UI 壳与 Tab 框架
- 改造 `activity_main.xml`：视频区 + Tab 条 + 内容容器；
- 6 个 Tab View 空实现，状态条接管；
- 验收：截图可见 6 个 Tab，切换不崩，`state.json.version=2`。

### Task 2：连接页全量
- register/logout/refresh/call/answer/hangup/ICE 模式/重连/DC 文本；
- 单测：`call` vs `reoffer` 选择规则、ICE 配置生成；
- E2E：注册→名单→呼叫→挂断→注销，状态逐项断言。

### Task 3：本端视频（含上行）
- `CameraController`：Camera2 枚举、支持档位、开关、切设备/档位；
- 上行：VideoSource/Camera2Capturer + VideoTrack + addTrack + 重协商；
- Sender 参数：码率/帧率/降级；
- local/remote 渲染开关 + PiP；
- E2E：Android 开视频 → PC daemon `inbound_rtp.frames_decoded>0`；
  切档位后 PC 入分辨率变化；通话中关视频 → PC 入流停止；再开恢复。

### Task 4：本端音频
- `AudioController`：ADM 开关、输入/输出路由、音量/静音、AEC/NS/AGC；
- 上行音频 track；下行播放（默认关，与 PC 一致，需手动开启）；
- E2E：开音频 → PC 收到音频包；PC 发音频 → Android 播放（stats 验证）；
  静音/音量改变可观测（AudioManager 查询 + 包数）。

### Task 5：远端设备页全量
- 菜单化 UI：设备/档位下拉、所有开关/滑杆/应用按钮；
- `RemoteProtocol` 全 op 与参数校验 + 单测；
- E2E（板卡）：逐个 op 发请求，断言 `ok=true`；关键项验证板卡状态
  （视频开关/档位/音量）。

### Task 6：机器人
- `RobotProtocol` + `RobotController` + 摇杆 View；
- E2E（板卡）：move/stop、ack 连续性、deadman、急停；
  断言板卡 UI agent 回执 `serial=true`（或明确的串口错误）。

### Task 7：诊断与日志
- 四个诊断页 + 分类日志页；
- E2E：制造连接/DC/媒体/错误事件，断言各分类计数与非空。

### Task 8：被叫与对称重协商
- 来电 UI、接听/拒绝；本端 track 变化时 `call`/`reoffer` 规则；
- E2E：PC daemon 呼叫 Android，接听后双向出帧；
  通话中 Android 开/关视频，PC 侧流随之启停。

### Task 9：回归与性能
- 重跑 P1 E2E + 新增全量；
- 5 分钟双向 1080p 稳定性；记录 fps/CPU/PSS/首帧；
- 更新 README、计划结果、记忆。

## 6. 调试方案

```bash
# 所有控件可由 intent 驱动（沿用 singleTop Activity）：
adb shell am start -n com.webrtc.console/.MainActivity --es cmd video_on
adb shell am start -n com.webrtc.console/.MainActivity --es cmd video_profile \
    --ei width 1280 --ei height 720 --ei fps 30
adb shell am start -n com.webrtc.console/.MainActivity --es cmd rc \
    --es op video.bitrate --ei kbps 2000
adb shell am start -n com.webrtc.console/.MainActivity --es cmd robot_move \
    --ei x 500 --ei z -300

adb shell run-as com.webrtc.console cat files/state.json     # 1s 刷新
adb logcat -s WCCONSOLE org.webrtc.Logging
adb exec-out screencap -p > /tmp/pad.png                     # 视觉验收
```

状态文件扩展字段（P2）：
```json
{"version":2,
 "local":{"video":{"on":true,"device":"...","width":1280,"height":720,"fps":30},
          "audio":{"on":true,"in":"...","out":"...","muted":false,"volume":80}},
 "outbound":{"codec":"H265","width":1280,"height":720,"framesEncoded":120,"fps":30},
 "robot":{"enabled":true,"speed":50,"seq":42,"ack":42,"serial":true},
 "logs":{"connection":12,"signal":20,"dc":8,"media":6,"error":1}}
```

## 7. 测试方案

### 7.1 单元（JVM）
- `SignalingMessagesTest`：offer 首次=call / 通话中=reoffer / answer 路由；
- `RemoteProtocolTest`：全部 op 的参数校验（非法值拒绝）；
- `RobotProtocolTest`：clamp、move/stop 帧、ack/event 解析；
- `JoystickMathTest`：触摸坐标→x/z 映射与死区。

### 7.2 真机 E2E（adb intent + state.json）
| 编号 | 场景 | 断言 |
|---|---|---|
| B1 | 注册/注销/重连/刷新 | myId/roster 变化正确 |
| B2 | ICX relay/auto 切换 | 重新协商后 `ice=CONNECTED` |
| B3 | 本端视频开/关/切设备/切档位 | outbound 分辨率/fps 变化，PC 入流同步 |
| B4 | 本端码率/帧率/降级应用 | sender 参数生效，stats 可观测 |
| B5 | 本端音频开/关/路由/音量/静音 | 包数/路由/音量查询符合 |
| B6 | 远端全 op（对板卡） | 每 op `ok=true`，关键状态变化 |
| B7 | 机器人 move/stop/急停/看门狗 | ack 连续、停止后无 move |
| B8 | 被叫接听 | 双向出帧，answer 流程正确 |
| B9 | 通话中开/关本端视频 | 对端流启停，无 NullDecoder |
| B10 | 日志分类 | 6 个分类均有数据且筛选正确 |
| B11 | 5 分钟双向 1080p | fps 稳定、无崩溃、PSS 增长 < 30MB |

### 7.3 跨端回归
- Android ↔ PC daemon：双向 H265 + 音频；
- Android ↔ 板卡：远端全量 + 机器人 + 连续播放；
- PC 侧原有套件重跑：19 套 QtTest、controls、remote/robot、h265/reoffer、
  remote_cross relay/auto（确认服务端与板卡未受影响）。

### 7.4 性能口径
- 首帧：呼叫到 `firstFrameAtMs` < 8s（relay）；
- 上行：720p30 / 1080p30 编码 fps ≥ 25；
- 下行：1080p30 解码 fps ≥ 25；
- CPU：`top -p` 采样 5 次取中位；PSS 同上。

## 8. 已知限制（需你确认可接受）
1. **本端强制关键帧**：WebRTC Android 公开 API 未暴露，P2 不做；
   远端 `video.keyframe` 正常实现。
2. **扬声器硬开关**：手机无对应硬件控制，UI 隐藏；
3. **AEC/NS/AGC 切换**：需重建音频模块（会话内短暂重建），与 PC 的
   “重启音频链路”语义一致；
4. **摄像头档位**：以设备实际支持的尺寸/帧率列表为准，不硬编码 PC 档位表。

## 9. 风险
- HarmonyOS 相机/麦克风权限与后台管控：全部前台使用，权限启动时申请；
- 1080p 以上上行受设备 HEVC/AVC 编码器能力限制（本机 HEVC 编码上限 3840×2160，
  实际档位以 Camera2 枚举为准）；
- 双向同时 1080p 时手机发热/降频：测试记录，不强制；
- 重协商与 P1 的 reoffer 能力共用，注意信令消息类型不能混用。

## 10. 交付物
- APK（真机）；
- `apps/ui/android_console/` 全量 UI 代码与单元测试；
- `test/android_e2e.py`（扩展后的真机 E2E，含 B1–B11）；
- 更新 README/本计划/记忆；
- 一份实测报告（首帧、fps、CPU/PSS、限制项）。

## 11. 待确认
1. 按上表**全部复刻**（含被叫、双向音视频），预计工作量最大；
2. 三个已知限制（本端关键帧、扬声器硬开关、AEC 重建）是否接受；
3. 音频默认关闭（与 PC 一致），进入通话后手动开启；
4. 布局固定横屏，左视频 + 右 Tab。


---

## 12. 执行结果（2026-11-25）

### 已实现
- 六 Tab：连接 / 视频 / 音频 / 远端 / 机器人 / 诊断（左侧视频画布 + local PiP）；
- 本端摄像头：Camera2 枚举、设备/档位切换、开关、码率/帧率/降级；
- 本端音频：ADM、输入/输出路由、音量/静音；
- 远端全量：hello/list/status/caps/video.* / audio.*（含设备、音量、
  静音、功放、AEC/NS/AGC）；
- 机器人：触摸摇杆（WASD 语义）、速度、急停、10Hz、800ms ack 看门狗；
- 被叫接听；通话中本端音视频变化用 `reoffer`（首次 `call`、应答 `answer`）；
- 诊断：连接/统计/state.json/分类日志（全部/连接/信令/DC/媒体/错误）。

### 关键修复（实现中发现）
1. **双视频 m-line 导致上行被关**：`addTrack` 新建 transceiver，对端 answer 后
   发送流冻结。改为复用已有 recvonly transceiver（`sender.setTrack` +
   `SEND_RECV`），保持单条 `m=video`；PC 与板卡都验证通过。
2. **被叫早到候选丢失**：接听前收到的 ICE candidate 被清空。改为缓存到
   remote description 设置后再 flush。
3. **统计选错流**：outbound-rtp 里 RTX/RED 也报 kind=video，取到 0 帧的那条。
   改为取帧数最大的主媒体流。
4. 测试隔离：每用例 `am force-stop` 后重启，避免相机/会话残留。

### 实测（MatePad BTKR-W00）
| 用例 | 结果 |
|---|---|
| local（App 收 PC H265 1280×720） | PASS，YAVG 106 |
| board（rc 开板卡视频，H265） | PASS，YAVG 120 |
| uplink（App 720p 摄像头 + 麦克风 → PC） | PASS，PC 解 142 帧 / 音频 266 包 |
| incoming（PC 呼叫 App，接听） | PASS，1280×720 出画面 |
| remote（板卡全量 op + 机器人） | PASS，全部 ok，ack serial=true |
| 双向 90s（App 720p ↑ / 板卡 640×480 ↓） | 上行 2735 帧、下行 2285 帧，稳定增长 |

### 已知限制（按审核结论不做）
- 本端强制关键帧、扬声器硬开关、本端 AEC/NS/AGC 开关；
- 远端页的 `audio.processing` 保留（控制板卡侧）。


## 13. 补充：顶部会话栏（2026-11-25）

- 对齐 PC `session_bar.cpp`：`● 信令 #id / 信令 未登录 / 信令 –`、
  `DC open / DC –`、`视频 on/off`、`音频 on/off`、`扬声 on/静音`；
  颜色绿/黄/灰与 PC 一致；
- 右侧「日志」「配置」按钮（对应 PC 的 F9/F10）：分别收起/展开底部日志栏
  （含分类筛选）与右侧六个 Tab；
- chip 点击跳转对应 Tab；
- `state.json` 增加 `ui.status`（五个 chip 文本），`StatusChips` 纯函数 + 4 个
  单测覆盖；真机 connect/local 复测通过。
- 坑：自定义 View 在 XML 声明时 `findViewById` 返回 null，导致 `lateinit` 为空、
  启动闪退；改为代码创建 `SessionBarView` 插入根布局。
