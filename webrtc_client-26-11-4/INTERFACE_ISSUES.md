# 后端接口问题清单（待修复）

日期：2026-11-19
范围：`webrtc_client-26-11-4` 的 41 条 IPC 命令、事件与错误语义
来源：`src/ipc/command_spec.h`、`IPC_PROTOCOL.md`、`src/engine_controller.cc`、
`src/webrtc_engine.cc` 的代码审计；测试结果见 `TEST.md`

> 结论：41 条命令均已实现，没有"完全缺失的命令"。问题集中在事件语义、失败码
> 一致性、跨通话状态保持和少数功能缺口。状态均为"待修复"，按 P0/P1/P2 排序。

## P0 —— 会影响前端正确性

### IF-01 `register` 在通话中没有保护

- **现状**：`ConnectToServer` 直接重连信令，会关闭现有连接并触发 `ClosePeerConnection()`；
  没有 `already_in_call` 拦截。
- **期望**：通话中拒绝重新注册（返回 `ipc.error already_in_call`），或明确文档"重注册会挂断"。
- **影响**：前端误点"注册"会静默挂断正在进行的通话。
- **位置**：`src/engine_controller.cc` 的 `register` 分支；`webrtc_engine::ConnectToServer`。

### IF-02 音频设备切换失败被误报为 `device_not_found`

- **现状**：`set_audio_device` / `set_audio_output_device` 在"设备存在但切换失败"时
  返回 false，controller 统一回 `ipc.error device_not_found`；同时 engine 还会发
  `audio_device` / `audio_output_device` 的 `result=failed` 事件。
- **期望**：设备不存在 → `device_not_found`；切换失败 → `audio_device failed` /
  `audio_output_device failed`（不要同时回两个错误）。
- **影响**：前端会显示错误的错误码，并收到重复报错。
- **位置**：`EngineController::Dispatch` 的 `set_audio_device`/`set_audio_output_device`；
  `SetAudioDeviceImpl`、`SetAudioOutputDeviceImpl`。

### IF-03 `audio_on` AddTrack 失败时事件与状态相反

- **现状**：`AudioOnImpl` 失败时把 `audio_enabled_` 置回 false，却发
  `audio_switched{enabled:true,result:failed}`。
- **期望**：失败时 `enabled` 应为实际状态（false），或统一为"受理成功、执行失败"的字段语义。
- **影响**：UI 会显示"音频已开"但实际未开。
- **位置**：`webrtc_engine::AudioOnImpl`。

### IF-04 输出设备选择不跨通话保持

- **现状**：`audio_output_device_id_` 只保存；新 call 创建的新 ADM playout 不会自动
  重新应用，可能回到系统默认 sink。
- **期望**：新通话 `OnAddTrack` / playout 初始化后重新应用已选 sink，失败再回退 `default`。
- **影响**：前端选了扬声器，下一通可能走默认设备。
- **位置**：`webrtc_engine::CreatePeerConnection`/`ApplySpeakerPlayoutState` 一带。

## P1 —— 协议完整性与语义一致性

### IF-05 `data_channel_msg` 没有送达确认

- **现状**：只保证进入 SCTP 发送队列；成功/失败都没有事件，`data_channel_not_open`
  只覆盖"未打开"。
- **期望**：增加发送结果事件（如 `data_channel_sent{ok}`）或应用层 ack；至少在文档中明确"无 ack"。
- **位置**：`SendDataChannelMessage`、`EngineController::dispatch`。

### IF-06 `signal_msg` 没有发送方确认

- **现状**：发送方只得到"已发服务器"；对端收到才有 `signal_client.message`。
- **期望**：增加 `signal_sent` 事件，或明确文档语义。
- **位置**：`SendSignalMessage`。

### IF-07 `audio_output_devices_changed` 在惰性路径缺失

- **现状**：USB/netlink 路径会发 `audio_output_devices_changed`；虚拟 sink（null/pipe）
  卸载走 `get_audio_output_devices` 的惰性检查，只发 `audio_output_device_lost` +
  回退，不发 changed。
- **期望**：两条路径都发 changed（reason=device_removed），保持事件一致。
- **位置**：`webrtc_engine::CheckAudioOutputDevice`。

### IF-08 校验失败与运行时失败的事件语义不统一

- **现状**：文档 §4 为部分命令同时列了"失败事件"，但实现里：
  - `set_video_device` 设备不存在 → 只回 `ipc.error device_not_found`，不发 `video_device failed`；
  - `set_audio_device` 设备不存在 → 只回 `ipc.error`；
  - `set_video_profile` 不支持档位 → 只回 `ipc.error unsupported_profile`；
  - 运行时切换失败才发 `*_failed` 事件。
- **期望**：统一规则——参数/设备校验失败走 `ipc.error`；运行时失败走事件 failed；
  或者两者都发，并在文档中写清楚。
- **影响**：前端无法用统一逻辑处理"失败"。

### IF-09 `set_degradation` / ICE mode 非法值未校验

- **现状**：
  - `set_degradation` 只校验非空，非法值被接受并回显（`StringToDegradation` 兜底）；
  - 文本 `set_ice_transports`/`switch_ice` 只校验非空，非法 mode 被 `ParseIceTransports`
    兜底成 auto；JSON 通道会被枚举校验拦成 `bad_request`。
- **期望**：文本通道也校验白名单，返回 `usage`；或修改文档说明"未知值按 auto 处理"。
- **位置**：`EngineController::Dispatch`、`ParseIceTransports`、`StringToDegradation`。

### IF-10 `video_on` AddTrack 失败语义

- **现状**：保持 `video_enabled_=true`，发 `video_switched{enabled:true,result:failed}`；
  采集/预览继续，后续 `video_on` 可重试。
- **期望**：要么失败时 `enabled=false`，要么增加明确的 `pending` 状态，避免 UI 误判。
- **位置**：`webrtc_engine::VideoOnImpl`。

### IF-11 `get_stats` 在 dummy ADM（云端）可能卡住

- **现状**：已知环境问题：云端无音频设备回退 dummy ADM 时，`get_stats` 可能长时间无响应。
- **期望**：dummy ADM 下跳过音频统计或加超时，总是返回快照。
- **影响**：云端/无音频环境下前端调用 `get_stats` 会卡。

### IF-12 `set_bitrate/framerate/degradation` 在"通话中但视频关"时没有明确错误

- **现状**：只校验 `in_call`，不校验视频是否开启/是否有 sender；会走
  `video_switched(enabled:false,result:failed)`。
- **期望**：增加明确的错误码（如 `video_not_enabled`），或文档说明该事件语义。
- **位置**：`EngineController::Dispatch`、`ApplyRtpParameters`。

## P2 —— 体验与长稳

### IF-13 `set_video_stats` / `set_audio_stats` 没有受理回执

- **现状**：受理后静默，只能等周期 `video_stats`/`audio_stats`；非法参数才回 `usage`。
- **期望**：增加 `stats_state{enabled,interval_ms}` 事件，前端可立即回显。

### IF-14 `quit` 没有协议层事件

- **现状**：文本通道无事件；JSON 有 `command.result`；进程关闭 socket。
- **期望**：可选增加 `ipc.bye`，让前端区分"主动退出"和"崩溃"。

### IF-15 视频 >1080p（>4MB/槽）不支持

- **现状**：sink 丢失超大帧，`dropped_frames` 未计。
- **期望**：ABI v3/动态槽，或明确限制并在 `set_video_profile` 前拒绝。

### IF-16 A/V 同步未实现

- **现状**：音频在 daemon ADM、视频在 SHM viewer，时间轴未对齐。
- **期望**：固定 `--av-delay-ms` 或使用 RTP/SHM 时间戳对齐。

### IF-17 `get_video_render local` 的 ready/stale 语义不完整

- **现状**：段保留，停止写入后 `video_render_stopped` 只发一次；查询可能拿到旧段信息。
- **期望**：明确 `ready` 字段在停止后的值，或增加 `writing` 状态。

### IF-18 `speaker_on/off` 在无 ADM 时返回成功

- **现状**：无 ADM 时只记状态并回 `speaker_state(success)`；`speaker_mute` 在 ADM
  不可用时回 failed。
- **期望**：两者行为一致（要么都记为 pending，要么都回 failed）。

### IF-19 音频音量/静音在部分 sink 上不可用的兜底

- **现状**：部分 HDMI/虚拟 sink 的 ADM 音量/静音不可用；`audio_config` 有
  `speaker_volume_available`/`speaker_mute_available`，但设置路径没有 Pulse 兜底。
- **期望**：不可用时明确回 failed，或用 Pulse 级音量兜底。

### IF-20 首帧 / stopped 竞态

- **现状**：`video_render` 首帧与 `video_render_stopped` 在极短时间内翻转时，前端可能
  先收到 stopped 再收到首帧。
- **期望**：事件带 `seq` 或状态版本，前端按版本归并。

### IF-21 `video_params.width/height` 不随 `set_video_profile` 更新

- **现状**：切到 720p/1080p 后，`video_params` 的 `capture_width/height` 正确，但
  `width/height`（编码参数）仍回显 640×480；对端 SHM `video_render` 的实际分辨率已是
  720p/1080p。
- **期望**：`width/height` 反映实际编码分辨率，或明确文档说明它只是"建轨时的初始编码参数"，
  前端应以 `video_render`/`get_stats` 为准。
- **影响**：UI/测试若用 `video_params` 判断实际分辨率会得到错误结论；跨机参数测试已据此改
  用对端 SHM 校验。
- **位置**：`webrtc_engine::GetVideoStatusImpl`（`state.width/height` 来源）；
  `SetVideoProfileImpl` 切档后未同步编码参数回显。

## 已知功能/环境缺口（非接口 bug）

- **板卡**：1024×600/arm64、nau8822/HDMI 输出、物理扬声器、硬件输出 sink 热插拔仍未实测。
- **云端 dummy ADM**：只能收不能发；压测避免在云端调用 `get_stats`。
- **本机 Pulse 实为 PipeWire**：null-sink monitor 的 `parec` 不稳定，播放类断言以
  RTP/ADM 状态为准。

## 测试覆盖现状

- 成功路径：41/41 命令均有覆盖（`stress_json_test.py` + `stress_text_test.py`）。
- `ipc.error` 11 个错误码均有触发；按命令的 `usage` 分支已补
  （`ipc_json_test.py` 的 `usage edges`）。
- 失败事件形状由 `ipc_fault_events_test.py` 覆盖（测试专用 `__test_fault`）：
  - `engine.error` 6/6（3 个由 `validation_main.cc`，3 个由注入）；
  - `video_switched` / `audio_switched` / `video_profile` / `audio_device` /
    `speaker_state` / `ice_switched` / `reconnected` = failed；
  - `audio_output_device failed` 由 `stress_json_test.py` 覆盖。
- 真实失败触发条件仍有限：AddTrack 失败、ICE 失败、SDP 失败主要靠注入；
  后续出现可复现条件时再补 E2E。
- `audio_output_devices_changed` 的 netlink 路径由
  `media/audio/devices/audio_output_hotplug_test.py` 覆盖；惰性路径缺失见 IF-07。

## 建议修复顺序

1. **P0**：IF-01 注册保护、IF-02 音频失败语义、IF-03 音频开关一致性、IF-04 输出设备持久化。
2. **P1**：IF-05/06 发送确认、IF-07 changed 事件、IF-08 失败语义统一、IF-09 校验。
3. **P2**：IF-13 统计回执、IF-14 quit 事件、IF-15~20 功能/长稳。

每项修复后补对应用例，并更新 `TEST.md` 与 `IPC_PROTOCOL.md`。
