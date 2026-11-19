# 测试目录

按测试方向分组；`TEST.md` 保留详细用例说明与历史结果。

```
test/
├── common/                          # paths.py（路径常量）、harness.py（Daemon/等待/断言）
├── engine/                          # WebRTC 引擎
│   ├── ipc/                         # 控制通道/命令协议（ipc_json、ipc_signaling、ipc_fault_events）
│   ├── call/                        # 通话构建/多轮（ipc_integration、ipc_multicall）
│   ├── reconnect/                   # 断连重建（reconnect_integration、ipc_disconnect）
│   ├── transport/                   # ICE/TURN（ice_switch、turn_local）
│   └── native/                      # 进程内冒烟/校验（smoke、validation）
├── media/
│   ├── video/
│   │   ├── basic/                   # video_test / toggle / params / stats
│   │   ├── devices/                 # device / profile / dual_camera
│   │   ├── hotplug/                 # video_hotplug_test
│   │   ├── rendering/               # shm_render / multi_reader / viewer_adapt / local_render + shm_probe.cc
│   │   └── stress/                  # video_media_stress_test
│   └── audio/
│       ├── basic/                   # audio_test / config / mute_volume / stats
│       ├── devices/                 # audio_device_switch / audio_hotplug / audio_output_hotplug
│       └── playback/                # audio_render_test
├── network/                         # 网络模拟：weaknet（tc）、netdrop（iptables）
├── integration/                     # 综合
│   ├── stress_text_test.py          # 文本通道压测
│   ├── stress_json_test.py          # JSON 通道压测（与文本版同源）
│   ├── ui_console_e2e_test.py       # qt_console 端到端
│   └── stress_combo_test.py         # 组合与命令风暴
└── _archive/2026-11-18-removed/     # 已归档的冗余测试（保留备查）
```

## 前置条件

| 类别 | 需要 |
|---|---|
| `engine/ipc`、`engine/call`、`engine/native`、`integration/*` | 本地信令服务器（脚本/测试自己启动） |
| `engine/transport`、`media/*`、`network/*`、`engine/reconnect/reconnect_integration` | 云信令 `120.79.210.6:8888` + `.env` 里的 TURN；本地 daemon |
| `media/video/hotplug`、`media/audio/devices/audio_hotplug`、`media/audio/devices/audio_output_hotplug`、`network/*`、`media/video/stress` | 额外 `SUDO_PASS=<密码>`（临时改 sysfs/tc/iptables，脚本 finally 恢复） |
| `media/video/devices/video_dual_camera` | ≥2 个真实摄像头 |
| `media/video/stress/video_media_stress` | 3 个真实摄像头 |
| `media/audio/*` | PulseAudio/PipeWire + 麦克风；`audio_render` 用 null-sink/pipe-source |
| `engine/reconnect/reconnect_integration` | 云端 daemon（`/root/stun_test/`）且版本与本地一致 |
| `media/video/rendering/*`、`integration/ui_console_e2e_test.py` | `shm_probe`、`qt_shm_viewer`、`qt_console` 已构建 |

## 常用命令

```bash
# 协议 / 通话
python3 test/engine/ipc/ipc_json_test.py
python3 test/engine/call/ipc_integration_test.py

# 引擎冒烟
out/webrtc_client_x64/webrtc_engine_smoke
out/webrtc_client_x64/webrtc_engine_validation_test

# ICE / TURN
python3 test/engine/transport/ice_switch_test.py
python3 test/engine/transport/turn_local_test.py

# 媒体
python3 test/media/video/basic/video_test.py
python3 test/media/audio/basic/audio_test.py
python3 test/media/video/rendering/shm_render_test.py

# 网络模拟 / 综合
python3 test/network/video_weaknet_test.py        # 需 SUDO_PASS
python3 test/integration/stress_text_test.py
python3 test/integration/stress_json_test.py
python3 test/integration/ui_console_e2e_test.py
```

`SUDO_PASS`、`SHM_TEST_READERS`、`WC_TEST_ENV`、`CLOUD_BIN` 等环境变量沿用各测试原有语义。
已归档测试仅作历史参考，其路径/import 不再保证可运行。
