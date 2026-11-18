# webrtc_engine 客户端测试报告

日期：2026-11-05（第 1–13 节）；2026-11-13 追加第 14–27 节（ICE 切换 / 视频全链路 / 抗压 / 断网）
状态：全部通过

> **2026-11-18 目录重构**：测试已按 `engine/`（信令/通话/重连/ICE-TURN）、`media/{video,audio}`、
> `network/`（弱网/断网）、`integration/`（压测/组合/UI E2E）分组，入口见 `test/README.md`。
> 第 2/3/4/5/12/29 节及 `sigkill` 专项的文件已移到 `test/_archive/2026-11-18-removed/`，
> 覆盖由 IPC/JSON 压测 / `audio_config_test.py` / `ipc_disconnect_test.py` 等替代；正文保留为历史记录。

模块：`webrtc_engine`（经典三线程 WebRTC 客户端：signaling / worker / network），
上层通过 unix_socket（`ipc_test26_10_26` 的 `UnixSocketServer` + `EngineController`）交互。
命令方向为纯文本，事件方向为 JSON（每行一个对象）。

构建：`bash build_x64.sh` → 产物在 `out/webrtc_client_x64/`。

## 1. 冒烟测试 `webrtc_engine_smoke`

```bash
out/webrtc_client_x64/webrtc_engine_smoke
```

| 覆盖内容 | 结果 |
|---|---|
| 三线程启动 + `PeerConnectionFactory` + `PeerConnection` + `DataChannel` 创建，断言各「已创建」标志 | 通过 |
| 反复创建/销毁 20 次（含工厂/PC/DC），验证析构顺序安全、无泄漏崩溃 | 通过 |

输出：`webrtc_engine_smoke: all pass`。

## 2. 信令集成测试 `webrtc_engine_signaling_test`

```bash
bash test/_archive/2026-11-18-removed/signaling_integration_test.sh   # 起真信令服务器(9799) + 本测试二进制
```

| 覆盖内容 | 结果 |
|---|---|
| 连真信令服务器并 `signed_in`，`my_id` 有效 | 通过 |
| 回调确实运行在 signaling 线程（`callback_on_signaling_thread`） | 通过 |

输出：`signaling integration ok: my_id=1`。

## 3. 通话集成测试 `webrtc_engine_call_test`

```bash
bash test/_archive/2026-11-18-removed/call_integration_test.sh   # 起真信令服务器(9899) + 本测试二进制
```

进程内起 offerer / answerer 两个引擎，走完整 offer/answer 闭环：

| 覆盖内容 | 结果 |
|---|---|
| 双方注册 → `call` → offer/answer + candidate → PC `connected` | 通过 |
| `DataChannel` 双端 `open` | 通过 |
| `SendDataChannelMessage("hello")` → 对端 `last_received_message() == "hello"` | 通过 |

输出：`call integration ok: connected, DataChannel open, message delivered`。

## 4. 挂断 / 掉线清理测试 `webrtc_engine_teardown_test`

```bash
bash test/_archive/2026-11-18-removed/teardown_integration_test.sh   # 起真信令服务器(9898) + 本测试二进制
```

| 场景 | 覆盖内容 | 结果 |
|---|---|---|
| 通话中 A 主动 `leave` | 双方 `is_connected()==false` 且 PC 已清理（`is_peer_connection_created()==false`） | 通过 |
| 通话中 A 掉线（断信令） | B 收到 `peer_gone`，`is_connected()==false` 且 PC 已清理 | 通过 |

输出：`leave cleanup ok` / `peer_gone cleanup ok` / `teardown integration ok`。

## 5. 多轮通话测试 `webrtc_engine_multicall_test`

```bash
bash test/_archive/2026-11-18-removed/multicall_integration_test.sh   # 起真信令服务器(9897) + 本测试二进制
```

登录一次，重复 20 次：`call` → PC connected → DC open → 发消息（每轮消息不同）→ `leave` → 双方清理。

| 覆盖内容 | 结果 |
|---|---|
| 20 轮通话/挂断，无状态残留、无崩溃 | 通过 |

输出：`multicall integration ok: 20 rounds`。

## 6. IPC 集成测试 `ipc_integration_test.py`

```bash
python3 test/engine/call/ipc_integration_test.py
```

起真信令服务器(9896) + 两个 `webrtc_engine_main` 进程，各连各的 unix_socket，
用文本命令驱动、按 JSON 事件断言：

| 覆盖内容 | 结果 |
|---|---|
| 连接成功收到握手 `{"event":"ipc.connected","commands":[...]}`，命令清单含全部 10 条 | 通过 |
| `register` → `signed_in`（id=1/2） | 通过 |
| `get_roster` → roster 带两人且含 `state`（idle） | 通过 |
| `peer_connection_status` → `signed_in=true` | 通过 |
| `call 2` → 双方 `peer_connection.state=connected` + 对端 `data_channel.state=open` | 通过 |
| `data_channel_msg hello-from-ipc-test` → 对端 `data_channel_msg.text` 一致 | 通过 |
| `get_stats` → `stats` 快照（data_channel 状态/计数、transport、candidate_pair RTT） | 通过 |
| `leave` → 双方 `peer_connection.state=closed` | 通过 |
| `quit` → 两个引擎进程正常退出 | 通过 |

输出：`ipc integration ok: register/call/msg/leave/quit via unix_socket (json)`。

## 7. IPC 多轮通话测试 `ipc_multicall_test.py`

```bash
python3 test/engine/call/ipc_multicall_test.py
```

起真信令服务器(9895) + 两个 `webrtc_engine_main`，unix_socket 登录一次后，
重复 20 次：`call` → connected → DC open → `data_channel_msg`（每轮不同）→ `leave` → closed。

| 覆盖内容 | 结果 |
|---|---|
| 登录一次，20 轮通话/挂断走 IPC，无残留、无崩溃 | 通过 |

输出：`ipc multicall ok: 20 rounds (login once)`。

## 8. IPC 信令控制测试 `ipc_signaling_test.py`

```bash
python3 test/engine/ipc/ipc_signaling_test.py
```

起两个信令服务器(9893/9892) + 两个 `webrtc_engine_main`，覆盖无需通话的信令控制与转发：

| 覆盖内容 | 结果 |
|---|---|
| `register <name> <ip> <port>` 显式指定服务器 | 通过 |
| `peer_connection_status`（空闲）→ `signed_in=true`、`connected=false` | 通过 |
| `signal_msg <peer_id> <text>` 经信令服务器转发（无通话） | 通过 |
| `signal_msg <离线id>` → `signal_client.error` code=offline | 通过 |
| `register` 切换服务器 | 通过 |
| `signal_disconnect` → `disconnected` 且状态清理 | 通过 |
| 断开后 `register` 重连 | 通过 |

输出：`ipc signaling ok: register(ip/port)/switch/disconnect/reconnect/status/signal_msg`。

## 9. IPC 断开清理测试 `ipc_disconnect_test.py`

```bash
python3 test/engine/reconnect/ipc_disconnect_test.py
```

起真信令服务器(9891) + 两个 `webrtc_engine_main`，覆盖通话中的信令断开清理：

| 覆盖内容 | 结果 |
|---|---|
| 通话中 `peer_connection_status` → `connected=true`、`data_channel_open=true` | 通过 |
| 通话中 `signal_disconnect` → 本端 disconnected + 双方 `peer_connection.state=closed` | 通过 |
| 通话中 kill 信令服务器 → 双方 disconnected + `peer_connection.state=closed` | 通过 |

输出：`ipc disconnect ok: signal_disconnect + server crash teardown`。

## 10. 受理校验 + engine.error 单测 `webrtc_engine_validation_test`

```bash
out/webrtc_client_x64/webrtc_engine_validation_test
```

| 覆盖内容 | 结果 |
|---|---|
| bool 语义：未建 DC `SendDataChannelMessage` 返回 false；未连服务器 `SendSignalMessage` 返回 false | 通过 |
| engine.error：无 factory 建 PC → `peer_connection_failed`；无 PC 建 DC → `data_channel_failed`；非法远端 offer → `set_remote_desc_failed` | 通过 |

输出：`validation ok: bool semantics + engine.error`。

## 11. 命令失败返回 IPC 测试 `ipc_failure_test.py`

```bash
python3 test/_archive/2026-11-18-removed/ipc_failure_test.py
```

起真信令服务器(9890) + 三个 `webrtc_engine_main`（第三个指向无服务监听的 9889），断言各命令的失败返回：

| 覆盖内容 | 结果 |
|---|---|
| 连接不可达 `register` → `signal_client.error` code=`connect` | 通过 |
| 未通话 `data_channel_msg` → `data_channel_not_open` | 通过 |
| 未注册 `signal_msg` → `signal_send_failed` | 通过 |
| 未注册 `get_roster`/`leave`/`call`/`signal_disconnect` → `not_signed_in` | 通过 |
| 已登录但不在通话 `leave` → `not_in_call` | 通过 |
| 通话中再 `call` → `already_in_call` | 通过 |

输出：`ipc failure ok: connect/data_channel_not_open/signal_send_failed/not_signed_in/not_in_call/already_in_call`。

## 12. STUN 候选收集测试 `webrtc_engine_stun_test`

```bash
bash test/_archive/2026-11-18-removed/stun_integration_test.sh   # 本机 answerer+offerer 双角色
```

测试拆成两个角色（`--role=answerer|offerer`），各连同一信号服务器，配谷歌 STUN + `srflx` 模式（屏蔽 host），验证 srflx 候选收集：

| 覆盖内容 | 结果 |
|---|---|
| `--role=answerer`：连信号服务器 → 等来电 → 自动应答 → 收集候选 | 通过 |
| `--role=offerer`：连信号服务器 → 从 roster 找 answerer → call → 收集候选 | 通过 |
| 双方 `get_stats` 的 `local_candidates` 含 `srflx`（谷歌 STUN 可达） | 通过 |
| srflx 端到端连通 | 环境相关（同 LAN 同 NAT 需 hairpin；需不同网络才能真连通） |

输出：`[role] ok: srflx candidate gathered`。

> 跨机跑：把 `webrtc_engine_stun_test` 拷到远端（可用 `apps/mcp_ssh` 的 MCP 工具），远端跑 `--role=answerer --server=<本机LAN IP>`，本机跑 `--role=offerer`。

## 13. 跨 NAT 断开/重连抗压测试 `reconnect_integration_test.py`

```bash
python3 test/engine/reconnect/reconnect_integration_test.py                  # 全量：2 方向 × 8 项 × 5 遍
python3 test/engine/reconnect/reconnect_integration_test.py --direction A --items offer_leave --cycles 1  # 冒烟
```

驱动真实 `webrtc_engine_main`（本地 + 云端各一个，走 unix socket IPC），反复「建立通话 → 断开 → 重连」。覆盖 **8 种断开方式 × 2 个角色方向 × 每项 5 遍**：

| 断开方式 | 重连机制 |
|---|---|
| `leave` | 同进程再 call |
| `signal_disconnect`（软断信令） | 同进程重连信令再 call |
| `quit`（进程优雅退出） | 重启进程 |
| `SIGKILL`（强杀） | 重启进程 |

| 覆盖内容 | 结果 |
|---|---|
| 16 项（2 方向 × 8 项）全部通过 | 通过 |
| 每项 1 初始建立 + 5 次断连 = 6 次 connected | 通过 |
| 断开/失败后 busy 状态正确清理、可再连 | 通过 |

> 前置：云端信令服务器 8888 + 云端 daemon `.env`（`WEBRTC_MIN_PORT/MAX_PORT=50000/50019`）+ 阿里云安全组放行 8888(TCP)、50000–50019(UDP)。
> 固定端口是为让 srflx 跨 NAT 打洞（云端端口保留型 NAT 把本机固定端口原样映射到公网）。手动复现见 [MANUAL_TEST.md](MANUAL_TEST.md)。

## 14. ICE 模式切换 / 重连 `ice_switch_test.py`

```bash
python3 test/engine/transport/ice_switch_test.py     # 两个本地 daemon + 云端信令/coturn
```

| 覆盖内容 | 结果 |
|---|---|
| `get_ice_config` 回显 | 通过 |
| `switch_ice host`（offerer relay→host）：重建 PC、旧 relay 候选消失、对端 mode 不变 | 通过 |
| `switch_ice relay`（host→relay） | 通过 |
| answerer 被命令 `switch_ice relay`（对端发起重建） | 通过 |
| `reconnect`（offerer / answerer 双向，复用旧候选、mode 不变） | 通过 |
| 空闲 `switch_ice` → `not_in_call` | 通过 |

输出：`ice switch ok`。

## 15. 视频传输冒烟 `video_test.py`

```bash
python3 test/media/video/basic/video_test.py          # 两个本地 daemon（合成设备）+ 云端信令
```

| 覆盖内容 | 结果 |
|---|---|
| 空闲 `video_on`/`video_off` → `video.state`（开/关采集 + local 预览） | 通过 |
| `call` 后双方 `remote_video.started` + `connected` | 通过 |
| 远端帧计数日志（`Remote video frame #N WxH`）持续增长 | 通过 |

输出：`video test ok`。

## 16. 通话中视频开关 `video_toggle_test.py`

```bash
python3 test/media/video/basic/video_toggle_test.py
```

| 覆盖内容 | 结果 |
|---|---|
| 默认关视频时 `call` 正常 | 通过 |
| offerer `video_on` → 对端 `remote_video.started`；answerer `video_on` 同理 | 通过 |
| 双向 `video_off` → 对端 `remote_video.stopped` | 通过 |
| 关后**再开**（T5/T6）正常 | 通过 |

输出：`video toggle ok`。

## 17. 视频参数控制 `video_params_test.py`

```bash
python3 test/media/video/basic/video_params_test.py
```

| 覆盖内容 | 结果 |
|---|---|
| `video_on` → `video_switched(success)` | 通过 |
| `set_bitrate 500` / `set_framerate 15` / `set_degradation` → `video_switched` + `video_params` 回显 | 通过 |
| `video_off` → `video_switched(enabled=false)` + 对端 stopped | 通过 |
| 空闲 `set_bitrate` → `not_in_call` | 通过 |

输出：`video params ok`。

## 18. 视频统计 + 强制关键帧 `video_stats_test.py`

```bash
python3 test/media/video/basic/video_stats_test.py
```

| 覆盖内容 | 结果 |
|---|---|
| `set_video_stats on 1000` 后周期 `video_stats`，`bytes_sent` 递增、`fps>0` | 通过 |
| `request_keyframe` → `keyframe_requested(success)` 且 `key_frames_encoded` 增长 | 通过 |
| `set_video_stats off` 后不再推送 | 通过 |
| 视频关闭时 `request_keyframe` → `failed` | 通过 |

输出：`video stats test ok`。

## 19. 视频设备选择 / 通话中切换 `video_device_test.py`

```bash
python3 test/media/video/devices/video_device_test.py
```

| 覆盖内容 | 结果 |
|---|---|
| `get_video_devices` 枚举真实摄像头 + `synthetic`/`synthetic_hd` | 通过 |
| 空闲 `set_video_device` 选择真实摄像头 | 通过 |
| 真实摄像头 640x480 画面传输 | 通过 |
| 通话中切到 `synthetic_hd`（1280x720，**无重协商**） | 通过 |
| 真实↔合成来回切 10 次不崩 | 通过 |
| 切换后 `video_off` / 再 `video_on` | 通过 |
| `set_video_device nonsense` → `device_not_found` | 通过 |

输出：`video device ok`。

## 20. 双摄像头通话 `video_dual_camera_test.py`

```bash
python3 test/media/video/devices/video_dual_camera_test.py     # 本机接 2 个 USB 摄像头
```

| 覆盖内容 | 结果 |
|---|---|
| 枚举到 2 个真实摄像头，两 daemon 各用一个 | 通过 |
| 双向收流（5 秒各 120 帧） | 通过 |
| 日志核对两边确实用了不同摄像头 | 通过 |
| 通话中切到空闲合成设备、切回原摄像头 | 通过 |
| 切到**对端正在用**的摄像头（驱动允许多开时成功；独占时 `failed` 并保留原设备） | 通过 |

输出：`dual camera test ok`。

## 21. 采集能力查询 + 档位切换 `video_profile_test.py`

```bash
python3 test/media/video/devices/video_profile_test.py
```

| 覆盖内容 | 结果 |
|---|---|
| `get_video_device_capabilities` 返回 MJPG/YUYV + 各尺寸/帧率；`selectable` 标记（HD→MJPG、SD→YUYV） | 通过 |
| 空闲 `set_video_profile 1280 720 30` → 通话后远端收 1280x720 | 通过（初次发 720p 时 QualityScaler 可能先降到 960x540 再回升，测试等待窗口已放到 40s） |
| 通话中切 `640x480@30`（**无重协商**），远端分辨率跟着变 | 通过 |
| `set_video_profile 640 480 60` → `unsupported_profile` | 通过 |
| `get_video_status` 回显 device_id/device_name/capture_format | 通过 |

输出：`video profile ok`。

## 22. 摄像头热插拔 `video_hotplug_test.py`

```bash
SUDO_PASS=<密码> python3 test/media/video/hotplug/video_hotplug_test.py    # 用 sysfs 解绑/重绑模拟拔插
```

| 覆盖内容 | 结果 |
|---|---|
| 通话中拔掉在用摄像头 → `video_device_lost` + `video_switched(false)` + 对端 `remote_video.stopped` | 通过 |
| `video_devices_changed(reason=device_removed)` | 通过 |
| 插回 → `device_added`（**不自动开视频**） | 通过 |
| 重新 `video_on` → 画面恢复 | 通过 |

输出：`hotplug test ok`。

## 23. 弱网自适应 `video_weaknet_test.py`

```bash
SUDO_PASS=<密码> python3 test/network/video_weaknet_test.py    # tc netem 只整形 dport 3478
```

| 场景 | 实测 | 结果 |
|---|---|---|
| S0 基线 | 29fps / 1700kbps / RTT 26ms | 通过 |
| S1 丢包 10% | lost 178、nack 155，码率降到 774kbps | 通过 |
| S2 带宽 500kbit | target 321kbps | 通过 |
| S3 延迟 200ms | RTT 424ms | 通过 |
| S4 恢复 | RTT 回落 27ms、码率回升 | 通过 |

输出：`weaknet test ok`。

## 24. 网络断开 `video_netdrop_test.py`

```bash
SUDO_PASS=<密码> python3 test/network/video_netdrop_test.py   # iptables 独立链 WEBRTC_TEST
```

| 场景 | 期望 | 结果 |
|---|---|---|
| N1 媒体瞬断 6s | `disconnected` → 恢复后**自动重连**、画面继续 | 通过 |
| N2 媒体断 45s | `failed` → 双方 `call_ended`、状态复位、进程存活 | 通过 |
| N2b 恢复后直接重呼（**不重启 coturn**） | 成功（端口窗口轮换避开旧 TURN 分配） | 通过 |
| N3 信令断（TCP 8888） | `signal_client.disconnected` → 恢复后重新 register + call 成功 | 通过 |

> 说明：长时断网按设计**挂断**（不做应用层自动重拨）；短时断网由 WebRTC ICE 自动恢复。
> 信令 `disconnected` 需等服务端 `ping_timeout`（默认 30s）判定。

输出：`netdrop test ok`。

## 25. 接口全覆盖 + 反复抗压 `stress_test.py`

```bash
python3 test/integration/stress_text_test.py                       # 接口覆盖 + 双向抗压 ×5
python3 test/integration/stress_text_test.py --interface-only      # 只跑接口覆盖
python3 test/integration/stress_text_test.py --cycles 100          # 抗压 100 遍（曾实跑通过）
```

| 覆盖内容 | 结果 |
|---|---|
| **37 个命令（含音频）**的成功事件 + 运行事实核对 | 通过 |
| **11 个 `ipc.error`**：usage / not_signed_in / already_in_call / not_in_call / data_channel_not_open / signal_send_failed / self_call / peer_offline / peer_busy / device_not_found / unsupported_profile | 通过 |
| 第三个"备用 daemon"覆盖 `name_taken` / `peer_busy` | 通过 |
| 运行事实：`video_stats` 字节递增、`target_bitrate`/`fps` 真受限、`key_frames_encoded` 增长、切设备后画面继续、旧 relay 候选消失 | 通过 |
| 音频 idle：`get_audio_devices`（id 唯一/available/硬件采样率）、`get_audio_config`、`set_audio_config`（ns 等级/mic_muted/speaker_volume）、`set_audio_device`、`audio_on`、`get_audio_status` | 通过 |
| 音频 in-call：本地发送端出包、`set_audio_stats` send 递增 + opus + APM 字段、运行时改 AGC 模式、`mic_muted`、通话中切设备、`audio_off/on` | 通过 |
| 音频错误：`usage`（未知 key/非法值/非法 stats/缺 device id）、`device_not_found` | 通过 |
| **云端无音频设备（dummy ADM）**：只断言本地发送端出包 + 云端 `remote_audio.started`；不在云端调用 `get_stats`（dummy ADM 下会卡） | 通过 |
| 双向（本地/云端 offerer）× call/leave、switch_ice、reconnect 各 5 遍 + `audio on/off + mute` 各 3 遍，音频在 PC 重建后继续，状态复位、进程存活 | 通过 |

输出：`全部通过 ✅（不崩 + 事件正确 + 不卡死）`。曾按 **每项 100 遍**实跑：846 PASS / 0 FAIL。

## 26. 媒体压测（3 摄像头）`video_media_stress_test.py`

```bash
SUDO_PASS=<密码> python3 test/media/video/stress/video_media_stress_test.py
```

| 覆盖内容 | 结果 |
|---|---|
| 枚举 3 个真实摄像头 + 能力 | 通过 |
| 三摄像头依次切换（画面继续） | 通过 |
| 每个摄像头遍历 selectable 档位（320x240/352x288/640x480/960x540，共 12 次），远端都收到对应分辨率 | 通过 |
| 占用冲突：驱动允许多开时成功且 offerer 画面不受影响；`chmod 000` 造不可读设备 → 优雅失败保留原设备 | 通过 |
| 三摄像头 × 5 轮反复切换不崩 | 通过 |
| 合成 ↔ 真实切换 | 通过 |

输出：`media stress ok`。

## 27. 组合与命令风暴 `stress_combo_test.py`

```bash
SUDO_PASS=<密码> python3 test/integration/stress_combo_test.py
```

| 类别 | 用例 | 结果 |
|---|---|---|
| 组合 | A1 视频中 `switch_ice`（host↔relay）画面/音频继续 | 通过 |
| 组合 | A2 视频中 `reconnect` ×3 画面/音频继续 | 通过 |
| 组合 | A3 切设备后立刻切档位 | 通过 |
| 组合 | A4 视频中热插拔（拔→关视频→插回→再开） | 通过 |
| 组合 | A5 `leave` 后立刻 `call`，画面/音频继续 | 通过 |
| 风暴 | B1 `switch_ice` 三连发 → 最终 mode 正确、不崩 | 通过 |
| 风暴 | B2 `video_on` + `switch_ice` 冲突连发 → 仍 connected | 通过 |
| 风暴 | B3 `video_on/off` 抖动 → 最终 enabled=true | 通过 |
| 风暴 | B4 `set_bitrate` ×20 刷屏 → 回显最后值 | 通过 |
| 风暴 | B5 100 条非法命令（含音频 key/device）→ 之后正常 `call` 仍成功 | 通过 |
| 风暴 | B6 **双客户端**：任一端可控制、事件双端可见（含 `audio_config` 广播）、断开不影响另一端 | 通过 |
| 风暴 | B7 `audio_on/off` 抖动 → 最终 enabled=true、音频继续、不崩 | 通过 |
| 风暴 | B8 `set_audio_config` ×20 刷屏 → 回显最后值 moderate、不崩 | 通过 |

输出：`combo stress ok`。

## 28. 音频第一期 `audio_test.py`

```bash
python3 test/media/audio/basic/audio_test.py          # 两个本地 daemon（PulseAudio）+ 云端信令
```

前置：本机 PulseAudio/PipeWire 可用且有可用麦克风；**已应用 WebRTC 补丁**
`patches/webrtc-1c7365e-pulse-adm-quit-reset.patch`（否则 A3b 会失败）。

| 覆盖内容 | 结果 |
|---|---|
| A5 `get_audio_devices` 枚举真实录音源（monitor 伪设备已过滤） | 通过 |
| A6 空闲 `set_audio_device` + `get_audio_status` 回显 | 通过 |
| A8 非法设备 → `device_not_found`；非法处理参数 → `usage` | 通过 |
| A1 空闲 `audio_on`（双方）+ `call` → 双向 audio/opus 收流且包数增长 | 通过 |
| A7 通话中 `set_audio_device` → `unsupported_in_call` | 通过 |
| A2 `audio_off` → 对端停止收流 | 通过 |
| A3 `audio_on` 恢复（重新加轨产生新 SSRC） | 通过 |
| A3b 音频开启时 `switch_ice host`/`relay` 重建 PC → 音频自动恢复 | 通过（依赖 WebRTC 补丁） |

输出：`audio test ok`。

## 29. 音频处理开关 `audio_processing_test.py`

```bash
python3 test/_archive/2026-11-18-removed/audio_processing_test.py
```

| 覆盖内容 | 结果 |
|---|---|
| 默认 `aec=false, ns=true, agc=true` | 通过 |
| `set_audio_processing aec on` / `ns off` / `agc off` → `audio_processing` 回显 + `audio_status` 同步 | 通过 |
| 切换期间无重协商（无新的 `signal_client.local_sdp`） | 通过 |
| 切换期间音频流不断（入向包数持续增长） | 通过 |

输出：`audio processing test ok`。

## 30. 音频配置 `audio_config_test.py`

```bash
python3 test/media/audio/basic/audio_config_test.py
```

| 覆盖内容 | 结果 |
|---|---|
| `get_audio_config` 默认值（aec=off/ns=high/agc=adaptive_analog/hpf=on/瞬态=off） | 通过 |
| 逐项 `set_audio_config`（NS 等级、AGC 模式/目标电平、HPF、瞬态、前置增益、AEC 子项） | 通过 |
| 冲突裁决：开 AGC2 关 AGC1；开 `capture_level_adjustment` 关 `pre_amplifier` | 通过 |
| 非法 key/值（未知 key、枚举、越界）→ `usage` | 通过 |
| 旧 `set_audio_processing` 别名 | 通过 |
| 配置变更无重协商、音频流持续 | 通过 |
| 源参数 `source.*` pending → `audio_off/on` 后生效并清空 | 通过 |
| 设备 `available` / `hardware_sample_rate` / ADM `recording_sample_rate` 回显 | 通过 |

输出：`audio config test ok`。

## 31. 软件静音 + 扬声器 `audio_mute_volume_test.py`

```bash
python3 test/media/audio/basic/audio_mute_volume_test.py
```

| 覆盖内容 | 结果 |
|---|---|
| `mic_muted on`：RTP 继续、接收端 `audio_level≈0` | 通过 |
| `mic_muted off` 恢复 | 通过 |
| `speaker_volume 30` / `speaker_muted on` 回显（ADM 不支持时 `*_available=false`） | 通过 |
| 静音/音量操作不触发重协商 | 通过 |

输出：`audio mute volume test ok`。

## 32. 通话中切音频设备 `audio_device_switch_test.py`

```bash
python3 test/media/audio/devices/audio_device_switch_test.py
```

| 覆盖内容 | 结果 |
|---|---|
| 空闲 `set_audio_device` 生效并回显 | 通过 |
| 通话中切到另一设备，对端收流短暂停滞后恢复 | 通过 |
| 通话中切非法设备 → `device_not_found`，原设备继续收流 | 通过 |

输出：`audio device switch test ok`。

## 33. 音频热插拔 `audio_hotplug_test.py`

```bash
SUDO_PASS=<密码> python3 test/media/audio/devices/audio_hotplug_test.py
```

用 USB 设备级 unbind/bind 模拟真实拔插。

| 覆盖内容 | 结果 |
|---|---|
| 当前麦克风被拔：`audio_devices_changed(device_removed)` + `audio_device_lost` + `audio_switched(enabled=false)`，通话仍 connected | 通过 |
| 插回：只发 `device_added`，不自动开音频 | 通过 |
| 插回后 `audio_on` 音频恢复 | 通过 |

输出：`audio hotplug test ok`。

## 34. 音频统计 + 远端事件 `audio_stats_test.py`

```bash
python3 test/media/audio/basic/audio_stats_test.py
```

| 覆盖内容 | 结果 |
|---|---|
| 双方 `remote_audio.started` | 通过 |
| `set_audio_stats on 1000`：`audio_stats` 递增、codec=opus、APM 字段存在 | 通过 |
| 通话中 `switch_ice` 重建 PC 后统计链不断 | 通过 |
| `audio_off` → 对端 `remote_audio.stopped` | 通过 |
| `set_audio_stats off` 停止推送；非法参数 → `usage` | 通过 |

输出：`audio stats test ok`。

## 34b. 远端音频播放 `audio_render_test.py`

```bash
python3 test/media/audio/playback/audio_render_test.py
```

Pulse null sink / pipe source，不依赖真实麦克风/扬声器。验证 ADM 自动播放、输出设备
选择（运行时）、音量/静音状态、playout 统计。

| 覆盖内容 | 结果 |
|---|---|
| A1 发送端 pipe source 1kHz tone → 接收端 RTP `audio_level>0`，ADM `playout.delay_ms>0` 且 `output_device=wc_sink2` | 通过 |
| A2 `set_audio_output_device wc_sink3` → 状态回显；`default` → 状态回显 | 通过 |
| A3 `speaker_volume 0/80`、`speaker_muted on/off` → `audio_config` 状态回显 | 通过 |
| A4 `audio_stats.playout` 含 `underruns/delay_ms/playing/output_device` | 通过 |
| A5 硬停/启 playout：`speaker_off` → `speaker_enabled=false`、`playout.playing=false`、`recv` 继续；`speaker_on` → `playing=true` | 通过 |
| A6 软静音：`speaker_mute on/off` → `speaker_state.muted` 切换，`playout.playing` 保持 true | 通过 |
| A7 硬开关跨通话：`speaker_off` → `leave` → 重呼 → 仍 `speaker_enabled=false`/`playing=false`；`speaker_on` 恢复 | 通过 |
| A8 输出 sink 消失：选中 `wc_sink2` 后 `pactl unload-module` 删除 → `get_audio_output_devices` 惰性检查 → `audio_output_device_lost` + 回退 `default`，`playout.playing` 继续 | 通过 |

输出：`audio render test ok`。

**环境说明**：本机 Pulse 由 PipeWire 承载，null sink monitor 的 `parec` 抓流不稳定；
本测试以 RTP `audio_level` + ADM `playout.delay_ms/Playing` + 输出设备/音量/静音状态作为
验收。物理扬声器/板卡 A5 与 A/V 同步 A6 按计划暂不做。

## 35. SHM 视频渲染 `shm_render_test.py`

```bash
python3 test/media/video/rendering/shm_render_test.py
# 云端 coturn 残留 allocation 导致 relay 437、连不上时，可用本地 coturn 隔离验证：
WC_TEST_ENV=/tmp/wc_local_turn.env python3 test/media/video/rendering/shm_render_test.py
```

两个本地 daemon + 云端信令：offerer 用合成源发视频，answerer 把远端帧写入 POSIX SHM
（`/dev/shm/wc_video_remote_*`，紧凑 I420，8 槽 × 4MB，ABI v2 多读者广播环）。测试用
`shm_probe`（C++、每槽 robust mutex + trylock）读环，并用 ctypes 直接解析控制块校验 ABI。

| 覆盖内容 | 结果 |
|---|---|
| T1 `video_render` 事件（段名/format/slot_size）+ ABI v2（magic/version/槽布局）+ probe 帧头/`frame_len` | 通过 |
| T2 probe 消费 30 帧：FPS、640x480、checksum 非全黑 | 通过 |
| T3 慢读者（`--slow-ms 80`）→ 本地 `skipped` > 0，后端不崩 | 通过 |
| T4 `video_off` → `video_render_stopped`、环清空不出帧；`video_on` → **同一段**恢复 | 通过 |
| T5 `switch_ice relay` 重建 PC → 同一段继续出帧 | 通过 |
| T6 `leave` + 重呼 → 同一段恢复（重呼前 drain，避免陈旧事件） | 通过 |
| T7 `get_video_render` 回显 | 通过 |
| T8 Qt viewer 无头读 30 帧、退出码 0、PPM 640x480 非全黑 | 通过 |
| T9 魔数/版本不匹配的段 → probe 拒绝（rc=4） | 通过 |
| T10 通话中切 720p → 帧头 1280x720，`get_video_render` 尺寸更新 | 通过 |
| T11 `video_off`/`video_on` × 8（慢读者并发）→ 两进程存活、恢复出帧 | 通过 |
| T12 Qt viewer 与 probe 同时读同一段（双读者）→ 两者都正常收帧 | 通过 |

输出：`shm render test ok`。

**背景（T11 的由来）**：曾出现 answerer 偶发 `SIGSEGV`（约 1/14 次）。core 显示崩溃在
`VideoBroadcaster::OnFrame` 的 sink 分发处，被调用的 sink 内存已被释放——`OnRemoveTrack`
里提前析构了帧计数 sink，但解码线程仍可能投递帧（use-after-free）。修复：所有挂在远端轨
上的 sink 在轨移除时只停用、不析构；帧计数 sink 跨轨复用；统一在引擎 `Stop()`
（PC/factory 销毁后）释放。同一场景专项压测 20/20 通过。

手动入口：
- 后端写帧验证：`out/webrtc_client_x64/shm_probe --shm-name <name> --frames 30 --timeout 10`（输出 JSON）。
- 前端渲染：`apps/ui/qt_shm_viewer/build/qt_shm_viewer --shm-name <name>`（构建见 `apps/README.md`）。
- 事件/ABI 字段见 [IPC_PROTOCOL.md](IPC_PROTOCOL.md) §2.7/§5。

## 36. SHM 多读者广播环 `shm_multi_reader_test.py`

```bash
python3 test/media/video/rendering/shm_multi_reader_test.py
# 调整并发读者数（默认 4）
SHM_TEST_READERS=8 python3 test/media/video/rendering/shm_multi_reader_test.py
```

两个本地 daemon + 云端信令，ABI v2 广播环（每槽 robust mutex + `latest_seq/latest_slot`）。
本套件只依赖 `shm_probe`，不依赖 Qt；验证任意数量读者可同时 attach、慢/卡住/崩溃读者
不拖累写端和其他读者。`SHM_TEST_READERS` 只是测试规模参数，不是协议上限。

| 覆盖内容 | 结果 |
|---|---|
| T1 单读者：ABI v2、640x480、`frame_len`、首读者 `skipped==0` | 通过 |
| T2 多读者并发（默认 4，`SHM_TEST_READERS` 可调）：各自都能收帧 | 通过 |
| T3 慢读者 + 快读者：慢读者 `skipped>0`，快读者不受影响 | 通过 |
| T4 卡住读者持槽锁 300ms：写端 `write_frames` 继续增长，快读者正常收帧且 `max_gap_ms<150` | 通过 |
| T5 读者持锁时被 SIGKILL ×3：写端/其他读者通过 robust mutex 恢复 | 通过 |
| T6 中途 attach：首帧交付，`skipped==0`（primed） | 通过 |
| T7 无读者 2s：写端持续写入、`dropped_frames` 不增长，之后 attach 正常收帧 | 通过 |
| T8 4/8 读者 ×3 轮并发压测：所有读者都能独立收帧 | 通过 |

输出：`shm multi reader test ok`。

## 37. Viewer 自适应渲染 `shm_viewer_adapt_test.py`

```bash
python3 test/media/video/rendering/shm_viewer_adapt_test.py
```

viewer 以 `QT_QPA_PLATFORM=offscreen` 运行，`--stats-json` 每 200ms 写快照；测试据此断言
显示节拍、滑动窗口 fps、分辨率变化和 NO SIGNAL。

| 覆盖内容 | 结果 |
|---|---|
| T0 `RateMeter` 纯逻辑单测：1s 窗口、长间隔恢复、稀疏 5fps、停流归零 | 通过 |
| T1 `--render-fps 5`（源 30fps）→ `display_fps≈5`、`source_fps≈30`、`skipped>0`、`pending≤1`、不 stale | 通过 |
| T2 `set_framerate 10` → 1s 窗口内 `source_fps≈10`；恢复 30 → `≈30` | 通过 |
| T3 切 `synthetic_hd` → stats 1280x720；切回 `synthetic` → 640x480 | 通过 |
| T4 `video_off` → stale 门限 1s（测试留 3s 余量），`source_fps`/`display_fps` 归零；`video_on` → `stale=false`、帧继续增长、`source_fps` 恢复 ≥20 | 通过 |

输出：`shm viewer adapt test ok`。

## 38. 本地视频渲染 `shm_local_render_test.py`

```bash
python3 test/media/video/rendering/shm_local_render_test.py
```

两个本地 daemon + 云端信令。只保留 `video_on`/`video_off`：空闲=开/关采集+local 预览并
设定下次通话开关；通话中=采集/预览 + AddTrack/RemoveTrack + 重协商。local 段名默认
`/wc_video_local_<socket FNV1a>`（`--shm_name_local`/`WEBRTC_SHM_LOCAL_NAME` 可覆盖）。

| 覆盖内容 | 结果 |
|---|---|
| T1 空闲 `video_on` → `video.state` + `video_render{local}`；probe 640x480；`get_video_render local` | 通过 |
| T2 空闲 `video_off` → `video.state` + `video_render_stopped{local}`；无帧；日志 `Video source released` | 通过 |
| T3 预览 + call → local 继续、remote 开始；两段同时 probe | 通过 |
| T4 通话中 `video_off`/`video_on` → local+remote 停/恢复；local 同名段复用 | 通过 |
| T5 挂断 → local 停止；空闲 `video_on` 复用同名段恢复 | 通过 |
| T6 预览中切 `synthetic_hd` → local 帧头 1280x720 | 通过 |
| T7 viewer 读 local 段 30 帧、PPM 640x480 非黑 | 通过 |

输出：`shm local render test ok`。

## 说明

- 集成测试均依赖真 `signal_server_26_11_3/build/signaling_server`，各测试使用独立端口（9799/9899/9898/9897/9896/9895/9893/9892/9891/9890），避免互扰。
- IPC 层已纳入断言的改动：连接握手 + 命令清单、roster 带在线用户状态、`register` 指定/切换服务器、`signal_disconnect`/崩溃拆 PC、信令转发 `signal_msg`、运行时状态快照 `get_stats`。
- 错误事件分三类 scope：`ipc.error`（受理拒绝）、`engine.error`（引擎内部异步失败）、`signal_client.error`（信令服务器返回），完整命令 ↔ 事件/错误码汇总见 [IPC_PROTOCOL.md](IPC_PROTOCOL.md)。
- `get_stats` 返回的 `stats` 事件含三块：`data_channel`（状态/计数/积压，同步采集）、`transport` + `candidate_pair`（字节/DTLS/ICE/RTT，来自 PeerConnection GetStats）。
- 事件协议（后端 → 上层）为 JSON，字段以 `event` 路由；命令（上层 → 后端）保持纯文本。
- **多客户端 IPC**：支持最多 16 个 unix socket 客户端；任意客户端都可发命令（signaling 线程串行执行）。`ipc.connected` 只发新连接，**其余事件广播给全部客户端**，因此客户端会收到非自己命令触发的事件——UI 应以状态为准。
- **第 14 节起的前置条件**：云端信令服务器（8888）与云端 daemon 必须是**与本机同版本**的二进制（含视频/统计/设备/热插拔能力）；本地需有可用摄像头（第 15–19、21、25、27 节可显式 `set_video_device synthetic` 规避抢占）。
- **需要 sudo 的测试**（`SUDO_PASS=<密码>`）：第 22 节（sysfs 解绑摄像头）、第 23 节（tc netem）、第 24 节（iptables 独立链 `WEBRTC_TEST`）、第 26/27 节的热插拔部分。所有临时系统改动均在 `finally` 中恢复。
- **视频类测试**注意：同一摄像头不能被两个本地 daemon 同时采集；测试均显式指定设备（合成或分工），避免相互抢占。
- **known 环境交互**：长时断网后若在 TURN 分配寿命内重呼，可能撞 coturn `437 Mismatched allocation`；引擎采用端口窗口轮换（49152–65535 切 256 组、每次建 PC 换组、进程启动随机起点）规避，第 24 节 N2b 已验证不重启 coturn 也能重呼。
- **音频测试前置**：本机需 PulseAudio/PipeWire 与可用麦克风；两个本地 daemon 共享同一音频设备（PulseAudio 允许多客户端），日志里的 `Can't query latency` 非致命。第 28 节的 A3b 依赖 WebRTC 补丁 `patches/webrtc-1c7365e-pulse-adm-quit-reset.patch`；未打补丁时音频开启状态下 `switch_ice` 后音频无法恢复。
- **跨机音频语义（第 25/27 节）**：云端没有音频设备，ADM 回退 dummy，**只能收不能发**。压测只断言本地发送端 `outbound_rtp` 出包 + 云端 `remote_audio.started`，**不在云端调用 `get_stats`**（dummy ADM 下会卡住）。`leave` 后立即重呼可能撞本地 roster 缓存的 `peer_busy`，`stress_test.py` 用 `call_with_retry` 重试。
- **音频 leave/重呼**：`ClosePeerConnection()` 会释放 `audio_source_/track_/sender_/adm_/apm_`，下次 call 由新 factory 重新创建；否则复用旧对象会崩溃。ADM/APM 的最后一个引用在 **worker 线程**销毁（线程亲和性），factory 仍在 signaling 线程销毁（移到 worker 会死锁）。
- **重协商串行化**：`switch_ice` 在 `video_on/off`、`audio_on/off`、`reconnect` 或上一次 switch 在途时，会存 `pending_switch_mode_`，等当前协商完成后经 signaling PostTask 再执行；否则重建 PC 会让在途 offer/answer 落到已关闭的 PC（组合测试 B2 覆盖）。
- **leave 后重呼的 roster 竞态**：本地 roster 缓存可能短暂仍显示 `peer_busy`，`stress_test.py` 用 `call_with_retry`、`stress_combo_test.py` 的 `call_and_video` 也带重试。
