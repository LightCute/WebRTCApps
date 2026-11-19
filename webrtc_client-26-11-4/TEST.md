# webrtc_engine 客户端测试报告

日期：2026-11-05 初版；2026-11-13 扩充视频/ICE/抗压；**2026-11-18 按 `test/` 目录重组并完成全量回归**
状态：全部通过；已归档的冗余测试见 §6

> 运行前置条件、环境变量与命令示例见 [test/README.md](test/README.md)。
> 本次回归使用 2026-11-18 19:57 构建的本地 daemon，并已同步到云端 `/root/stun_test/webrtc_engine_main`。

---

## 1. `engine/` —— WebRTC 引擎

### 1.1 `engine/ipc/` —— 控制通道与命令协议

#### `ipc_json_test.py`

| 覆盖 | 结果 |
|---|---|
| 文本命令路径表征（重构前后 golden） | 通过 |
| JSON 信封 `{id,cmd,params}`、`command.result` 回执 | 通过 |
| 参数类型（string/int/on-off）、缺参/多参/坏 JSON | 通过 |
| `peer_connection_status.name` 字段 | 通过 |

#### `ipc_fault_events_test.py`

测试专用隐藏命令 `__test_fault <code>` 注入失败事件，覆盖：

| 覆盖 | 结果 |
|---|---|
| `engine.error` 缺失的 3 个 code：`peer_connection_factory_failed` / `sdp_create_failed` / `set_local_desc_failed` | 通过 |
| 失败事件：`video_switched` / `audio_switched` / `video_profile` / `audio_device` / `speaker_state` / `ice_switched` / `reconnected` = failed | 通过 |

> `__test_fault` 不进入 `command_spec`/`ipc.connected.commands`，仅用于测试事件形状，不改变真实状态。

#### `ipc_signaling_test.py`

| 覆盖 | 结果 |
|---|---|
| `register <name> [ip] [port]` 指定服务器 | 通过 |
| `register` 切换服务器 | 通过 |
| `signal_msg` 转发 / 离线对端 `signal_client.error` | 通过 |
| `signal_disconnect` → disconnected 且状态清理 | 通过 |
| 断开后重新 `register` | 通过 |
| 空闲 `peer_connection_status` 回显 | 通过 |

### 1.2 `engine/call/` —— 通话构建、DataChannel、多轮

#### `ipc_integration_test.py`

| 覆盖 | 结果 |
|---|---|
| 握手 `ipc.connected.commands`（41 条） | 通过 |
| register → signed_in（id 1/2） | 通过 |
| get_roster（含 state=idle） | 通过 |
| call → 双方 PC connected + DC open | 通过 |
| `data_channel_msg` 双向送达 | 通过 |
| `get_stats` 快照（DC/transport/candidate_pair） | 通过 |
| leave → 双方 closed | 通过 |
| quit → 进程退出 | 通过 |

#### `ipc_multicall_test.py`

| 覆盖 | 结果 |
|---|---|
| 登录一次，20 轮 call → DC open → 发消息 → leave → closed | 通过（20/20） |
| 无状态残留、进程存活 | 通过 |

> 本次修复：首轮 `call` 前补 roster 刷新，避免缓存未更新被 `peer_offline` 拒绝。

### 1.3 `engine/reconnect/` —— 断连后的通话重建

#### `reconnect_integration_test.py`

2 方向（本地/云端分别当 offerer）× 8 项断连方式 × 5 遍：

| 断连方式 | 覆盖 | 结果 |
|---|---|---|
| leave / signal_disconnect / quit / SIGKILL × offerer/answerer | 每次断开后重新 connected、状态复位 | **16/16 项通过，268s** |

#### `ipc_disconnect_test.py`

| 覆盖 | 结果 |
|---|---|
| 通话中 `peer_connection_status` | 通过 |
| `signal_disconnect` → 本端 PC/DC 拆除 | 通过 |
| 对端掉线（peer_gone）→ B 的 `peer_connection_status.connected=false` | 通过（由原 C++ teardown 合并而来） |
| 信令服务器崩溃 → 双方 disconnected + PC closed | 通过 |

### 1.4 `engine/transport/` —— ICE / TURN

#### `ice_switch_test.py`

| 覆盖 | 结果 |
|---|---|
| `get_ice_config` 回显 | 通过 |
| `switch_ice host`：旧 relay 候选释放、对端 mode 不变 | 通过 |
| `switch_ice relay` | 通过 |
| answerer 被命令 `switch_ice relay` | 通过 |
| `reconnect` offerer / answerer 双向（mode 不变） | 通过 |
| **T4.7 `switch_ice srflx`**（原 STUN 专项覆盖） | 通过（selected srflx/prflx） |
| 空闲 `switch_ice` → `not_in_call` | 通过 |

#### `turn_local_test.py`

| 覆盖 | 结果 |
|---|---|
| 本地 coturn `192.168.1.151:3478` relay 端到端 | 通过（selected=relay） |

### 1.5 `engine/native/` —— 进程内冒烟/校验

| 测试 | 覆盖 | 结果 |
|---|---|---|
| `webrtc_engine_smoke` | 三线程 + factory/PC/DC 创建/销毁 ×20 | 通过 |
| `webrtc_engine_validation_test` | bool 语义 + `engine.error`（PC/DC/SDP 失败路径） | 通过 |

---

## 2. `media/video/` —— 视频

### 2.1 `media/video/basic/`

| 测试 | 覆盖 | 结果 |
|---|---|---|
| `video_test.py` | 空闲 video_on/off、call 后 remote_video、远端帧计数 | 通过 |
| `video_toggle_test.py` | 通话中双向 on/off/再开 | 通过 |
| `video_params_test.py` | bitrate/framerate/degradation + video_params 回显；空闲报 `not_in_call` | 通过 |
| `video_stats_test.py` | 周期 video_stats 递增、request_keyframe、关闭后停推、视频关时 failed | 通过 |

### 2.2 `media/video/devices/`

| 测试 | 覆盖 | 结果 |
|---|---|---|
| `video_device_test.py` | 枚举、空闲/通话中切换、真实↔合成 10 次、非法 id | 通过 |
| `video_profile_test.py` | 能力查询（MJPG/YUYV、selectable）、空闲/通话中切档、unsupported | 通过 |
| `video_dual_camera_test.py` | 两 daemon 各占一个摄像头、双向收流、切设备/档位、抢占失败保留原设备 | 通过 |

> 本次修复：双方同时 `video_on` 会触发 glare（`have-local-offer`，当前引擎不做 rollback）；
> 测试改为错开重协商，验证的是"两个摄像头并发通话"而不是同时重协商。

### 2.3 `media/video/hotplug/`

| 测试 | 覆盖 | 结果 |
|---|---|---|
| `video_hotplug_test.py` | 拔当前摄像头 → device_lost + 关视频轨 + 对端 stopped；插回只通知；重新 video_on 恢复；空闲预览拔插 T5 | 通过（需 `SUDO_PASS`） |

### 2.4 `media/video/rendering/`

| 测试 | 覆盖 | 结果 |
|---|---|---|
| `shm_render_test.py` | ABI v2、video_render 事件、probe 帧、慢读者、video_off/on 同段、switch_ice、重呼、720p、viewer+probe 双读者 | 通过（T1–T12） |
| `shm_multi_reader_test.py` | 单/多读者、慢读者 skipped、卡住读者隔离、SIGKILL 恢复、中途 attach、无读者、4/8 读者 ×3 | 通过（T1–T8） |
| `shm_viewer_adapt_test.py` | RateMeter 单测、显示节拍、fps 10↔30、分辨率切换、NO SIGNAL/恢复 | 通过（T0–T4） |
| `shm_local_render_test.py` | 空闲 video_on 预览、video_off 停采集、通话中 off/on、挂断/重开同段、720p、viewer local | 通过（T1–T7） |

### 2.5 `media/video/stress/`

| 测试 | 覆盖 | 结果 |
|---|---|---|
| `video_media_stress_test.py` | 3 摄像头枚举/能力、依次切换、档位遍历、占用冲突、不可读设备、5 轮反复切换、合成↔真实 | 通过（需 3 摄像头 + `SUDO_PASS`） |

---

## 3. `media/audio/` —— 音频

### 3.1 `media/audio/basic/`

| 测试 | 覆盖 | 结果 |
|---|---|---|
| `audio_test.py` | 设备枚举/空闲选择、audio_on/off、双向收流、ICE 重建后恢复、非法设备 | 通过 |
| `audio_config_test.py` | 全量 APM 配置、冲突裁决、非法 key/值、旧 `set_audio_processing` 别名、源参数 pending、设备可用性 | 通过 |
| `audio_mute_volume_test.py` | mic_muted（RTP 继续、对端 level≈0）、speaker_volume/muted 回显、无重协商 | 通过 |
| `audio_stats_test.py` | remote_audio.started、周期 audio_stats、switch_ice 后统计链、audio_off stopped、非法参数 | 通过 |

### 3.2 `media/audio/devices/`

| 测试 | 覆盖 | 结果 |
|---|---|---|
| `audio_device_switch_test.py` | 空闲选择、通话中切设备（收流恢复）、非法设备保留原设备继续收流 | 通过 |
| `audio_hotplug_test.py` | 拔当前麦克风 → device_lost + 关音频轨 + 通话保持；插回只通知；重新 audio_on 恢复 | 通过（需 `SUDO_PASS`） |
| `audio_output_hotplug_test.py` | 拔当前 USB 输出 sink → `audio_output_devices_changed(device_removed)` + lost + 回退 default；插回 `device_added`；重新选择恢复 | 通过（需 `SUDO_PASS`，netlink 路径） |

### 3.3 `media/audio/playback/`

| 测试 | 覆盖 | 结果 |
|---|---|---|
| `audio_render_test.py` | ADM 自动播放、输出设备切换、音量/静音回显、playout 统计、硬停/启 `speaker_on/off`、软静音 `speaker_mute`、跨通话保持、输出 sink 丢失回退 | 通过（A1–A8） |

**环境说明**：本机 Pulse 由 PipeWire 承载，null-sink monitor 的 `parec` 不稳定；A1 以 RTP
`audio_level` + ADM `playout.delay_ms/playing` + 输出设备/音量/静音状态验收。

---

## 4. `network/` —— 网络模拟

### 4.1 `video_weaknet_test.py`（tc netem，只整形 dport 3478）

| 场景 | 实测 | 结果 |
|---|---|---|
| S0 基线 | 30fps / 1700kbps / RTT 15ms | 通过 |
| S1 丢包 10% | target 降至 599kbps、lost 175 / nack 171 | 通过 |
| S2 限速 500kbit | target 237kbps | 通过 |
| S3 延迟 200ms | RTT 420ms | 通过 |
| S4 恢复 | RTT 回落 16ms | 通过 |

### 4.2 `video_netdrop_test.py`（iptables 独立链 `WEBRTC_TEST`）

| 场景 | 结果 |
|---|---|
| N1 媒体瞬断 6s → disconnected → 自动重连、画面恢复 | 通过 |
| N2 媒体断 45s → failed → call_ended、状态复位、进程存活 | 通过 |
| N2b 不重启 coturn 直接重呼（端口窗口轮换） | 通过 |
| N3 信令断 6s → signal_client.disconnected → 恢复后重新 register + call | 通过 |

---

## 5. `integration/` —— 综合测试

### 5.1 `stress_text_test.py`（文本通道）

| 覆盖 | 结果 |
|---|---|
| 37+ 命令接口覆盖 + 11 个 `ipc.error` | 通过 |
| 运行事实核对：video/audio 包与字节递增、bitrate/fps 真受限、关键帧增长、切设备画面继续、旧 relay 释放 | 通过 |
| 双向（本地/云端 offerer）× call/leave、switch_ice、reconnect 各 5 遍 + audio on/off/mute ×3 | 通过 |
| 结束后状态复位、双方进程存活 | 通过 |

### 5.2 `stress_json_test.py`（JSON 通道，与文本版同源）

| 覆盖 | 结果 |
|---|---|
| 41 命令 JSON 控制、全部确定性错误码、信封/参数错误 | 通过 |
| name_taken / connect / quit、双客户端定向回执 | 通过 |
| 视频开关抖动、bitrate ×20、非法命令 ×100、call/leave 循环 | 通过 |
| **159 项检查**（含输出设备失败事件） | 通过 |

### 5.3 `ui_console_e2e_test.py`

| 覆盖 | 结果 |
|---|---|
| qt_console 自动连接/注册、call/leave、video_on、audio_on、文本通道、截图 | 通过 |
| attach 到已登录 daemon 不重复注册 | 通过 |

### 5.4 `stress_combo_test.py`

| 类别 | 覆盖 | 结果 |
|---|---|---|
| A1–A5 | 视频中 switch_ice、reconnect ×3、切设备+档位、热插拔、leave 后立刻重呼 | 通过（需 `SUDO_PASS` 的部分已执行） |
| B1–B8 | switch_ice 连发、video_on+switch_ice 冲突、开关抖动、bitrate ×20、100 条非法命令、双客户端广播、audio 抖动、audio_config ×20 | 通过 |

---

## 6. 已归档的测试（`test/_archive/2026-11-18-removed/`）

| 文件 | 替代覆盖 |
|---|---|
| `ipc_failure_test.py` | `integration/stress_json_test.py`（全部确定性错误码，含 connect） |
| `audio_processing_test.py` | `media/audio/basic/audio_config_test.py`（别名 + 全量 APM + 无重协商 + 流持续） |
| `sigkill_test.py` | `reconnect_integration_test.py --items offer_sigkill,answer_sigkill --cycles 5` |
| `call_integration_main.cc/.sh`、`multicall_integration_main.cc/.sh` | `engine/call/ipc_integration_test.py`、`ipc_multicall_test.py` |
| `signaling_integration_main.cc/.sh` | `engine/ipc/ipc_signaling_test.py`、`ipc_integration_test.py` |
| `teardown_integration_main.cc/.sh` | `engine/reconnect/ipc_disconnect_test.py`（peer_gone 已并入） |
| `stun_integration_main.cc/.sh`、`STUN_TEST.md` | `engine/transport/ice_switch_test.py` T4.7（srflx） |
| `ui_console_test.py` | 已拆为 `integration/stress_json_test.py` + `ui_console_e2e_test.py` |
| `ice_failure_test.py` | 实验性 iptables 屏蔽 TURN 用例：PC 长时间停在 connecting，未稳定产生 `ice_switched failed`；改由 `ipc_fault_events_test.py` 覆盖 |

归档文件仅作历史参考，路径/import 不保证可运行。

---

## 7. 已知限制与环境

- **同时重协商（glare）**：双方同时 `video_on`/`audio_on` 时都会进入 `have-local-offer`，
  `SetRemoteDescription` 会失败；引擎当前没有 rollback。测试通过错开操作规避；生产 UI 应串行化重协商。
- **云端 dummy ADM**：云端无音频设备，只能收不能发；压测只断言本地发送端出包 + `remote_audio.started`。
- **A/V 同步**：音频在 daemon ADM、视频在 SHM viewer，本阶段不做同步。
- **板卡**：1024×600/arm64、nau8822/HDMI 输出、物理扬声器、硬件输出 sink 热插拔仍需板卡实测。
- **本机 Pulse 实为 PipeWire**：null-sink monitor 抓流不稳定，播放类断言以 RTP/ADM 状态为准。
- 约束：不做 git 提交；sudo 类测试临时改动均在 `finally` 恢复。
