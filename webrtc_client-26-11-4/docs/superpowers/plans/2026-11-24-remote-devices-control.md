# PC 端「远端设备」控制页（DataChannel 远程音视频控制）

日期：2026-11-24
状态：**已完成并验证（2026-11-24）**
关联：`2026-11-24-ui-fixes-and-controls-blackbox.md`、`ui-console-plan` 记忆

> **变更记录（2026-11-24 第二次方案调整，已获同意）**
> - 原“daemon 内实现 agent”的方案废弃：daemon/engine 回退为**零改动**。
> - 改为 **PC UI = controller，板卡 UI = agent**，复用现有 `data_channel_msg`
>   和全部现有 IPC 命令。
> - 上文“后端结构 / 阶段”和“附录 A”保留作历史记录，**已废弃**；
>   执行以“附录 B：UI Agent 完整方案”为准。
> - 能力表改为按需拉取（新增 `video.caps` op）；允许开关不持久化、默认开启。
> - **完成记录**：UI agent/controller、远端页、允许开关、板卡部署、relay/auto 跨机、
>   QtTest/Python 回归全部通过。后续扩展了码率/编码帧率/降级/关键帧、
>   音量/静音/扬声器硬开关、AEC/NS/AGC（同一套 robot 扩展之外的 `rc` op）。

## 已确认的决策

1. 页签名：**远端设备**；
2. 音频首版：开/关 + 输入/输出设备切换（不含音量/静音/处理）；
3. 视频首版：设备/档位/开关（不含码率/帧率/降级/关键帧）；
4. 板卡提供“允许远端控制”开关（默认允许）；
5. 复用现有 `chat` DataChannel + JSON 信封；
6. 该页仅 PC UI 显示，板卡 UI 隐藏（运行时环境变量控制）。

## 协议（DataChannel，文本 JSON）

```jsonc
{"rc":{"v":1,"id":7,"op":"list"}}
{"rc":{"v":1,"id":7,"ok":true,"video_devices":[...],
        "video_capabilities":{...},"audio_in":[...],"audio_out":[...],
        "status":{...}}}
{"rc":{"v":1,"ev":"devices_changed",...}}
```

op：`hello`、`list`、`video.on/off`、`video.device`、`video.profile`、
`audio.on/off`、`audio.in`、`audio.out`。

## IPC 命令 / 事件

命令：`remote_list`、`remote_status`、`remote_video_on/off`、
`remote_set_video_device`、`remote_set_video_profile`、`remote_audio_on/off`、
`remote_set_audio_device`、`remote_set_audio_output_device`、
`set_remote_control_allowed`。

事件：`remote_supported`、`remote_devices`、`remote_status`、
`remote_control.result`、`remote_devices_changed`、`remote_policy`。

## 后端结构

- `src/remote_control.{h,cc}`：controller（请求/响应、超时、id 匹配）与
  agent（执行本机 engine 操作、推状态）；
- engine：DC OnMessage 先尝试 rc 路由；DC open 时 hello；PC 关闭时 Reset；
- 设备/能力：视频用 `EnumerateVideoDevices/GetVideoDeviceCapabilities`，
  音频用 engine 缓存的设备列表；
- 线程：DC 回调 → `signaling_thread_->BlockingCall` 执行 engine 操作。

## PC UI

- 新页「远端设备」（追加在诊断之后，避免改现有 tab 索引）：
  摄像头（设备/档位/开关）、麦克风（输入设备/开关）、音频输出（设备）、
  状态与刷新；未通话/DC 未开时禁用；
- 板卡：诊断页增加「允许远端控制」复选框；
- 板卡 `run_ui.sh` 设置 `WEBRTC_UI_REMOTE_PAGE=0` 隐藏该页。

## 测试

- PC↔PC：协议成功/失败/超时/未知 op/普通消息互不影响/挂断清理；
- PC↔板卡 relay + auto：列表/能力/切设备/切档/开关/音频/热插拔/旧版不支持；
- UI 控件矩阵：远端页控件 + gating + 失败反馈；
- 回归：QtTest、四控件套件、面板切换、关窗停 daemon、跨机 smoke。

## 阶段

P0 协议 + 后端 + PC↔PC 测试 → P1 板卡 agent + 跨机 → P2 PC UI + 策略开关 →
P3 控件矩阵/热插拔/文档。

---

# 附录 A（已废弃：daemon agent 方案）：执行计划与测试方案（2026-11-24 第一次梳理）

> 上文 1–67 行为你已审核的范围与决策，保持原样。本附录只做执行细化，
> 不改变任何决策；如有冲突，以上文为准。

## A.0 对原文的修正点（重新梳理后）

| 原文描述 | 实际情况 / 修正 |
|---|---|
| “线程：DC 回调 → `signaling_thread_->BlockingCall`” | `OnMessage/OnStateChange` **本身就在 signaling 线程**，agent 直接调 engine 的线程安全包装即可；只有音频设备枚举必须走 `worker_thread_->BlockingCall` |
| “音频用 engine 缓存的设备列表” | engine 没有音频设备缓存；改为 `EnsureAudioReady()` 后实时 `EnumerateRecordingDevices/EnumeratePlayoutDevices` |
| `remote_control.cc` 现状 | 缺 `hello` 握手（`remote_supported` 永不成立）；2s 超时 lambda 捕获裸 `this`，有悬空风险 |
| 超时 2s | 板卡 Pulse/摄像头枚举可能偏慢，改为 **3s** |
| 板卡“允许远端控制” | 放在诊断页顶部动作栏**下方独立一行**（`remoteAllowRow`），避免 1024×600 挤压 |
| 原阶段 P0–P3 | 细化为 P0–P6，每个阶段都有可执行验收 |
| 事件 | 增加 agent 主动事件 `state` / `devices_changed`，用于板卡本地开关与热插拔回推 |

## A.1 阶段总览

```
P0 协议测试先行（RED）
 → P1 后端实现（GREEN + x64/arm64 编译）
 → P2 QtTest 先行 + PC UI 实现
 → P3 控件矩阵（PC↔PC 全绿）
 → P4 板卡部署 + 跨机 relay/auto + 热插拔
 → P5 回归
 → P6 文档与记忆
```

每个阶段结束必须给出命令输出证据；任何阶段发现计划错误，先记录偏差再继续，
不静默改范围。全程不 git 提交。

---

## P0 协议测试先行（RED）

**Files**
- Create: `test/engine/remote/remote_control_test.py`

**做法**
- 复用 `test/ui/common/ui_fixture.Cluster`（本地信令 + 两个 harness daemon）。
- 先只写用例，不改任何 C++。
- 运行：`python3 test/engine/remote/remote_control_test.py`
- **期望 RED**：`remote_list` 返回 `command.result ok=false code=unknown_command`
  （`command_spec.h` 有命令，但 `EngineController::Dispatch` 还没有分支）。

**用例（9 组）**
1. 注册/呼叫/`data_channel.state=open`；
2. `remote_list` → `remote_devices`：含 `synthetic`、能力表、`audio_in/out`；
3. 档位 `640×480@30` → agent `video_profile success`，controller `remote_status`；
4. 视频开/关 → agent `video.state` 与 controller `remote_status` 对称；
5. 音频开/关 → `audio.state` 对称；输入设备切换（无设备记 SKIP）；
6. agent `set_remote_control_allowed off` → controller 收
   `remote_control.result ok=false code=denied`；恢复 on；
7. 普通 `data_channel_msg` 仍原样到达，不被 rc 协议吞掉；
8. 超时：SIGSTOP agent → 3s 内收 `code=timeout`；SIGCONT 恢复；
9. 挂断后 `remote_list` → `command.result ok=false code=not_in_call`。

---

## P1 后端实现（GREEN）

### P1.1 `src/remote_control.{h,cc}` 修正
- 新增 `bool RequestHello();`；`OnDataChannelOpen()` 发 `hello`，成功回包后
  `remote_supported{supported=true,proto,allowed}` 并自动 `RequestList()`；
  失败（如旧版 `unknown_op`）发 `supported=false` + `reason`。
- 生命周期：`std::shared_ptr<std::atomic<bool>> alive_`；超时 lambda 捕获
  `alive_`，为 false 直接返回。
- 新增 `void Shutdown();`：置 `alive_=false`、清 pending、`engine_=nullptr`；
  所有入口先判 `engine_`。`Reset()` 在 `engine_==nullptr` 时直接返回。
- 新增 `void NotifyState();` / `void NotifyDevicesChanged();`
  （DC 打开且 `remote_supported_` 时才发）。
- 超时 `kRequestTimeoutMs = 3000`。
- `SetAllowed` 仅在值变化时广播 `remote_policy`。

### P1.2 `src/webrtc_engine.h/.cc`
- 成员 `std::unique_ptr<RemoteControl> remote_control_;`，构造函数创建。
- `Stop()` **最前面**：`if (remote_control_) remote_control_->Shutdown();`
  （signaling 线程仍在，可安全取消延时任务）；析构中 `remote_control_.reset()`。
- `OnStateChange()`：`kOpen → OnDataChannelOpen()`；`kClosed → OnDataChannelClosed()`。
- `OnMessage()`：先 `if (remote_control_ && remote_control_->HandleMessage(text)) return;`，
  再原逻辑（`last_received_message_` 仍记录原始文本）。
- `ClosePeerConnection()` / `ReleasePeerConnection()` 开始处 `remote_control_->Reset()`。
- 公有包装（全部 signaling 线程调用）：
  ```cpp
  bool RemoteList/RemoteStatus/RemoteVideoOn/Off();
  bool RemoteSetVideoDevice(const std::string&);
  bool RemoteSetVideoProfile(int,int,int);
  bool RemoteAudioOn/Off();
  bool RemoteSetAudioDevice/OutputDevice(const std::string&);
  void SetRemoteControlAllowed(bool); bool RemoteControlAllowed() const;
  bool RemoteInCall() const;   // peer_connection_ != nullptr
  bool RemoteDcOpen() const;   // data_channel_ && state()==kOpen
  void EmitRemoteEvent(const std::string&, const std::string&);
  void PostDelayedRemote(std::function<void()>, int ms);
  std::vector<webrtc_media::VideoDeviceInfo> RemoteVideoDevices();
  std::vector<webrtc_media::VideoFormatCapability> RemoteVideoCapabilities(const std::string&);
  std::vector<webrtc_media::AudioDeviceInfo> RemoteAudioDevices(bool output);
  RemoteControl::Status RemoteStatusSnapshot();
  ```
- 实现要点：
  - 视频设备/能力：`EnumerateVideoDevices`、`FindVideoDevice` + `GetVideoDeviceCapabilities`；
  - 音频：`EnsureAudioReady()`，然后 worker `BlockingCall` 枚举；`adm_` 空返回空；
  - 状态快照：`video_enabled_/current_device_id_（空则 pending）/
    capture_width_,height_,fps_/audio_enabled_/audio_device_id_,name/
    audio_output_device_id_,name`；设备名用 `FindVideoDevice` 补全。
- 主动通知：`VideoOn/OffImpl`、`AudioOn/OffImpl`、设备/档位切换成功 → `NotifyState()`；
  `OnVideoDevicesChangedImpl`、`HandleAudioDevicesChanged`、音频输入/输出设备切换成功
  → `NotifyDevicesChanged()`（内部自动判断 DC 是否打开）。

### P1.3 `src/engine_observer.h`
```cpp
virtual void OnRemoteControlEvent(const std::string& event,
                                  const std::string& json) {}
```

### P1.4 `src/engine_controller.{h,cc}`
- `OnRemoteControlEvent`：`Event(name)` + 合并 JSON 字段 + `Send`。
- `Dispatch`：
  - `remote_*` 先判 `!RemoteInCall() || !RemoteDcOpen()` →
    `Reject("not_in_call","no active remote data channel")`；
  - 设备/档位/音频设备的空参数 → `usage`；engine 返回 false →
    `device_not_found` / `unsupported_profile` / `remote_unavailable`；
  - `set_remote_control_allowed on|off` → `SetRemoteControlAllowed`
    （**不要求在通话中**）。
- `OnClientConnected`：`ipc.connected` 增加 `"remote_allowed"`.
- `kCommands[]` 补 11 条。

### P1.5 `BUILD.gn`
- `webrtc_engine` sources += `src/remote_control.cc/.h`；deps += `//third_party/jsoncpp`。

### P1 验收
```bash
cd /home/light/webrtc/checkout/src
ninja -C out/webrtc_client_x64 webrtc_engine_main
ninja -C out/webrtc_client_arm64 webrtc_engine_main
cd apps/webrtc_client-26-11-4
python3 test/engine/remote/remote_control_test.py   # P0 的用例转 GREEN
```

---

## P2 PC UI（QtTest 先行）

### P2.1 AppState（先写 `tst_app_state` 用例再实现）
- 新增结构（`app_state.h`）：
  ```cpp
  struct RemoteDeviceInfo { QString id,name; bool synthetic=false;
                            int width=0,height=0,fps=0; };
  struct RemoteAudioDevice { QString id,name,available;
                             int sampleRate=0,channels=0; bool isDefault=false; };
  struct RemoteStatusInfo { bool videoEnabled=false,audioEnabled=false;
    QString videoDeviceId,videoDeviceName,audioInId,audioInName,
            audioOutId,audioOutName; int width=0,height=0,fps=0; };
  struct RemoteInfo { bool supportedKnown=false,supported=false,allowed=true,present=false;
    QString reason; RemoteStatusInfo status;
    QVector<RemoteDeviceInfo> videoDevices;
    QHash<QString,QVector<VideoProfileOption>> capabilities;
    QVector<VideoProfileOption> profiles; QString profilesDeviceId;
    QVector<RemoteAudioDevice> audioIn,audioOut;
    bool lastOk=true; QString lastCmd,lastCode; };
  ```
- `AppStateData::remote`；`ipc.connected` 读 `remote_allowed`（缺省 true）。
- 事件归约：
  - `remote_supported` → supportedKnown/supported/reason；
  - `remote_devices` → 设备/能力/音频列表，`present=true`，重算 profiles；
  - `remote_status` → status + 重算 profiles；
  - `remote_policy` → allowed；
  - `remote_control.result` → lastOk/lastCmd/lastCode；失败写 `lastError` 与
    `RecordAction(cmd,false,code,"remote")`，成功也记录动作。
- `snapshot()["remote"]`：
  ```jsonc
  {"supportedKnown":true,"supported":true,"reason":"","allowed":true,
   "present":true,
   "status":{"videoEnabled":true,"videoDeviceId":"synthetic","videoDeviceName":"...",
             "width":640,"height":480,"fps":30,"audioEnabled":false,
             "audioInId":"","audioInName":"","audioOutId":"","audioOutName":""},
   "videoDevices":[{"id","name","synthetic","width","height","fps"}],
   "videoProfiles":[{"width","height","fps"}],
   "audioIn":[{"id","name","available","sampleRate","channels"}],
   "audioOut":[...],
   "lastResult":{"cmd":"remote_video_on","ok":true,"code":""}}
  ```
- profiles 规则：取 `capabilities[status.videoDeviceId]` 中 `selectable=true`
  的 尺寸+帧率；videoDeviceId 为空时取首个设备。

### P2.2 新面板 `ui/qt_console/src/panels/remote_devices_panel.{h,cpp}`
- objectName：
  `remoteStateLabel`、`remoteRefreshButton`、
  `remoteVideoDeviceCombo`、`remoteVideoProfileCombo`、`remoteVideoApply`、
  `remoteVideoToggle`、`remoteVideoStatus`、
  `remoteAudioInCombo`、`remoteAudioInApply`、`remoteAudioToggle`、
  `remoteAudioStatus`、`remoteAudioOutCombo`、`remoteAudioOutApply`。
- 交互：
  - 下拉选择**不自动发命令**，点“应用”才发；
  - `remoteVideoApply` → `remote_set_video_profile w h fps`；
  - `remoteVideoDeviceCombo` + `remoteVideoApply` → 若设备选择变化，
    先发 `remote_set_video_device`；
  - `remoteVideoToggle` / `remoteAudioToggle` 文本随状态切换；
  - 未通话 / DC 未开 / `supportedKnown && !supported` → 整页 disabled，
    `remoteStateLabel` 显示原因；
  - 收到 `remote_devices` 后设备下拉为空则选首个。

### P2.3 MainWindow / main / 诊断页
- 构造时读 `WEBRTC_UI_REMOTE_PAGE`（`0/false/off` → 关闭），再 `BuildUi()`。
- `BuildTabs()`：诊断页后 `add_scrolled(remote_panel_,"远端设备")`（索引 4）。
- 切页 index 4 → 发 `remote_list` + `remote_status`。
- `remote_devices_changed` → 发 `remote_list`。
- `remote_control.result` → 成功 `local.result`、失败 `local.error` 日志。
- 诊断页顶部动作栏下方独立一行：`QCheckBox remoteAllowCheck`
  （`remoteAllowRow`），`applyState` 用 `state.remote.allowed` 回显；
  变化发 `set_remote_control_allowed`。
- `.pro`：主工程 + `tst_main_window.pro` + `tst_panels.pro` 加新面板。
- `deploy/board/wc_app.sh`：`run_ui.sh` 的环境加 `WEBRTC_UI_REMOTE_PAGE=0`。

### P2.4 QtTest
- `tst_app_state`：6 个新用例（supported/devices+profiles/status/policy/
  result 失败/ipc connected remote_allowed）。
- `tst_panels`：5 个新用例（disabled gating、设备回填、应用命令与参数、
  开关文案、刷新）。
- `tst_main_window`：3 个新用例（默认有索引 4 页、env=0 时没有、
  devices_changed 触发 remote_list）。
- `tst_command_registry`：数量 41 → 52，编码校验。

### P2 验收
```bash
cd apps/ui/qt_console
make -C build -j8
# 12 个 QtTest 逐个构建运行，新增用例全绿
```

---

## P3 控件矩阵（PC↔PC）

- `test/ui/common/control_manifest.py` 新增 `remote` 分组（9 条业务控件，
  另列纯展示标签到 `EXCLUDED_OBJECTS`）：
  刷新、视频设备+应用、档位+应用、视频开关、音频输入+应用、音频开关、
  音频输出+应用。
- `coverage_test.py`：`SUITES` 加 `"remote": "controls_remote_test.py"`。
- 新增 `test/ui/controls/controls_remote_test.py`：
  1. 成功路径：注册/呼叫/`tab 4`/刷新 → 设备与状态出现 → 选 `synthetic` →
     档位 `640×480@30` → 开视频 → 关视频 → 开音频 → 关音频 → 音频输入/输出切换；
     每步 `softexpect` + `actions.last.command`；
  2. gating：未通话时点所有按钮，`assert_no_command` 无 `remote_*`；
  3. 拒绝：agent `set_remote_control_allowed off`，UI 点开视频 →
     `lastError` 非空、`actions.last.ok=false`、`code=denied`；
  4. 普通 `data_channel_msg` 仍到达 agent。
- 运行：
  ```bash
  python3 test/ui/controls/controls_remote_test.py
  python3 test/ui/controls/coverage_test.py
  ```

---

## P4 板卡与跨机（需要板卡在线）

1. 编译/部署：
   - `ninja -C out/webrtc_client_arm64 webrtc_engine_main`；
   - `make -C apps/ui/qt_console/build-arm64 -j8`；
   - 上传 `webrtc_engine_main`、`qt_console`、更新后的 `wc_app.sh` 到
     `/home/elf/wc_app/`（MCP SSH 用 `setsid --fork` 启动，不用 `&`）。
2. 板卡 UI 基线：4 页签（无远端设备）；诊断页 `remoteAllowCheck` 可见可切换。
3. 跨机用例（PC UI 驱动，板卡 daemon 为 agent）：
   ```bash
   WC_UI_CROSS=1 WC_TRANSPORT=relay python3 test/ui/controls/controls_remote_test.py
   WC_UI_CROSS=1 WC_TRANSPORT=auto  python3 test/ui/controls/controls_remote_test.py
   ```
   覆盖：设备表（真实摄像头/音频）、切档后板卡 `video_params` 变化、
   视频/音频开关、允许开关拒绝、摄像头 unbind/bind 后
   `devices_changed` → PC 页刷新。
4. 板卡掉线 → 暂停并等硬件复位；不重试、不绕过。

---

## P5 回归

| 类别 | 内容 |
|---|---|
| QtTest | 12 套全跑（新增用例 + 原有用例） |
| PC 控件 | `controls_connection/video/audio/diagnostics` + `controls_remote` + `coverage_test` |
| UI 行为 | `ui_panes_toggle`、`ui_quit_on_exit`、`ui_remote_stop` |
| 跨机 | smoke、helper、S4（沿用现有命令） |
| 构建 | x64/arm64 `webrtc_engine_main` 均 0 错误 |

## P6 文档与记忆

- `MANUAL_TEST.md` 新增 “5.7 远端设备控制”：
  PC 页操作、板卡允许开关、拒绝路径、板卡隐藏页说明与环境变量。
- 更新记忆 `remote-devices-control.md` 为完成态（含已跑测试与遗留项）。
- 不 git 提交。

---

## A.2 测试矩阵（汇总）

| 编号 | 层级 | 工具 | 覆盖 | 失败期望 |
|---|---|---|---|---|
| T1 | 协议 | `test/engine/remote/remote_control_test.py` | 9 组：列表/能力/档位/视频/音频/设备/拒绝/超时/挂断/普通消息 | 断言或事件内容不符 |
| T2 | 状态归约 | `tst_app_state` | 6 事件 + snapshot | QCOMPARE 失败 |
| T3 | 面板 | `tst_panels` | gating/回填/命令参数/文案 | QCOMPARE/信号次数 |
| T4 | 主窗口 | `tst_main_window` | 页签存在性/env/refresh | QCOMPARE |
| T5 | 命令注册 | `tst_command_registry` | 52 条 + 编码 | 计数/字段 |
| T6 | 控件矩阵 | `controls_remote_test.py` | 成功/gating/拒绝/普通消息 | SOFTFAIL/命令日志 |
| T7 | 覆盖率 | `coverage_test.py` | 控件清单与源码一致 | FAIL 列表 |
| T8 | 跨机 relay | `WC_UI_CROSS=1 WC_TRANSPORT=relay` | 真实设备/热插拔 | SOFTFAIL |
| T9 | 跨机 auto | `WC_UI_CROSS=1 WC_TRANSPORT=auto` | 同上 | SOFTFAIL |
| T10 | 回归 | 既有套件 | 不回归 | 原有用例失败 |

## A.3 关键实现约束

- **线程**：DC 回调在 signaling 线程；agent 直接调 engine；音频枚举唯一需要
  worker `BlockingCall`。
- **生命周期**：`alive_` + `Shutdown()`；`Stop()` 最前面调用。
- **消息兼容**：只有合法 JSON 且含 `rc` 对象才消费；`last_received_message_`
  保留原文。
- **页签索引**：远端页固定索引 4；板卡 env 隐藏后仍是 4 页。
- **失败反馈**：协议失败 → `remote_control.result`；IPC 入口失败 →
  `command.result`；两者 UI 都落 `lastError` + `actions`。
- **不做**：音量/静音/音频处理、码率/帧率/降级/关键帧、策略持久化。

## A.4 验证命令

```bash
# 后端
cd /home/light/webrtc/checkout/src
ninja -C out/webrtc_client_x64 webrtc_engine_main
ninja -C out/webrtc_client_arm64 webrtc_engine_main

# UI
cd apps/ui/qt_console
make -C build -j8

# 协议 + 控件
cd ../webrtc_client-26-11-4
python3 test/engine/remote/remote_control_test.py
python3 test/ui/controls/controls_remote_test.py
python3 test/ui/controls/coverage_test.py

# 跨机（部署后）
WC_UI_CROSS=1 WC_TRANSPORT=relay python3 test/ui/controls/controls_remote_test.py
WC_UI_CROSS=1 WC_TRANSPORT=auto  python3 test/ui/controls/controls_remote_test.py
```

## A.5 风险

| 风险 | 处理 |
|---|---|
| 超时回调悬空 | `alive_` + `Shutdown()`，`Stop()` 首行调用 |
| 板卡枚举慢导致超时 | 3s 超时；音频枚举 worker BlockingCall |
| 旧版对端 | `hello` 失败 → `remote_supported supported=false`，页面禁用 |
| 页签索引破坏旧测试 | 追加索引 4，现有 `tab 1/2/3` 不动 |
| 板卡紧凑布局 | 允许开关独立一行；远端页不在板卡显示 |
| 板卡掉线 | 暂停等硬件复位，不重试 |

---

# 附录 B：UI Agent 完整方案（2026-11-24，待审核）

> 本附录取代附录 A。核心变化：**daemon/engine 零改动**，控制逻辑全部在
> `qt_console` 内；PC UI 做 controller，板卡 UI 做 agent。R0 已执行并验证。

## B.1 目标与非目标

**目标**
- PC UI 的「远端设备」页可以查看并控制板卡的摄像头、麦克风、音频输出。
- 复用现有 `chat` DataChannel 和现有 IPC 命令，不新增 daemon 命令。
- 每个业务操作都有成功/失败反馈，可被黑盒测试断言。
- 板卡 UI 隐藏该页，但常驻 agent；板卡可通过「允许远端控制」一键拒绝。
- 板卡紧凑布局（1024×600）不受影响。

**非目标**
- 不改 daemon / engine / `command_spec.h`（当前 `src/` 零 diff）。
- 不做音量、静音、音频处理、码率、帧率、降级、关键帧的远端控制。
- 不做允许开关持久化（每次启动默认允许）。
- 不做无 UI 场景的 headless agent。
- 不做 git 提交。

## B.2 架构与数据流

```
PC UI（controller）                   板卡 UI（agent）
   │ 现有 IPC：data_channel_msg          ▲
   ▼                                     │ 现有 IPC 事件：data_channel_msg
PC daemon ── chat DataChannel ──► 板卡 daemon
   ▲                                     │ 现有 IPC 命令：video_on / set_video_device /
   │                                     ▼ set_video_profile / audio_on / ... 
PC daemon ◄── chat DataChannel ── 板卡 daemon ──► 板卡 engine
```

一次写操作：

1. PC UI `RemoteController` 生成 `{"rc":{"v":1,"id":N,"op":...}}`；
2. PC UI 用现有 `data_channel_msg` 命令发给 PC daemon；
3. PC daemon 通过 DC 发给板卡 daemon；
4. 板卡 daemon 收到后广播现有 `data_channel_msg` 事件；
5. 板卡 UI `RemoteAgent` 解析 rc，检查允许开关，调用现有 IPC 命令；
6. 板卡 UI 根据 `command.result`（JSON 通道、带 `id`）组装回执；
7. 回执用 `data_channel_msg` 原路返回；
8. PC UI `RemoteController` 按 rc `id` 匹配，更新 AppState / 页面。

只消费“合法 JSON 对象且含 `rc` 对象”的文本；其余消息完全走原有聊天逻辑。

## B.3 角色与启动开关

| 环境变量 | 默认 | 作用 |
|---|---|---|
| `WEBRTC_UI_REMOTE_PAGE` | 开 | `0/false/off` 时不创建「远端设备」页（板卡） |
| `WEBRTC_UI_REMOTE_AGENT` | 关 | `1/true/on` 时创建 `RemoteAgent`（板卡启动器设置） |

- 板卡 `deploy/board/wc_app.sh`：`WEBRTC_UI_REMOTE_AGENT=1`、`WEBRTC_UI_REMOTE_PAGE=0`。
- PC 启动器不加参数：页面显示、agent 关闭。
- 两个开关互相独立：测试可同时开启两个 UI 角色。
- 允许开关只在 agent 存在时显示（板卡诊断页）。

## B.4 协议规范

### B.4.1 信封

```jsonc
// 请求
{"rc":{"v":1,"id":7,"op":"video.profile",
        "params":{"width":640,"height":480,"fps":30}}}
// 成功回执
{"rc":{"v":1,"id":7,"ok":true,"status":{...}}}
// 失败回执
{"rc":{"v":1,"id":7,"ok":false,"code":"denied","msg":"remote control disabled"}}
// agent 主动事件
{"rc":{"v":1,"ev":"state","status":{...}}}
{"rc":{"v":1,"ev":"devices_changed"}}
```

`id` 由 controller 单调递增；agent 原样回填。`v` 固定 1。

### B.4.2 op 表

| op | params | 成功回执附加字段 | agent 执行的现有 IPC 命令 |
|---|---|---|---|
| `hello` | — | `proto`、`allowed`、`caps:["video","audio"]` | — |
| `list` | — | `video_devices[]`、`audio_in[]`、`audio_out[]`、`status` | `get_video_devices`、`get_video_status`、`get_audio_devices`、`get_audio_output_devices`、`get_audio_status` |
| `status` | — | `status` | `get_video_status`、`get_audio_status` |
| `video.caps` | `id` | `id`、`formats[]` | `get_video_device_capabilities id` |
| `video.on` | — | `status` | `video_on` |
| `video.off` | — | `status` | `video_off` |
| `video.device` | `id` | `status` | `set_video_device id` |
| `video.profile` | `width,height,fps` | `status` | `set_video_profile w h fps` |
| `audio.on` | — | `status` | `audio_on` |
| `audio.off` | — | `status` | `audio_off` |
| `audio.in` | `id` | `status` | `set_audio_device id` |
| `audio.out` | `id` | `status` | `set_audio_output_device id` |

### B.4.3 数据结构

```jsonc
// status
{"video_enabled":false,"video_device_id":"synthetic","video_device_name":"...",
 "width":640,"height":480,"fps":30,
 "audio_enabled":false,"audio_device_id":"","audio_device_name":"",
 "audio_output_device_id":"","audio_output_device_name":""}

// video_devices[]
{"id":"synthetic","name":"Synthetic 640x480@30","synthetic":true,
 "width":640,"height":480,"fps":30}

// audio_in[] / audio_out[]（形状相同）
{"id":"alsa_input...","name":"USB MIC","available":"yes",
 "hardware_sample_rate":48000,"hardware_channels":2,"default":false}

// formats[]（与现有 video_device_capabilities 一致）
{"pixel_format":"MJPG","sizes":[{"width":1280,"height":720,
  "fps":[30],"selectable":true}]}
```

### B.4.4 错误码

| code | 来源 | 含义 |
|---|---|---|
| `denied` | agent | 本机“允许远端控制”已关闭 |
| `not_in_call` | controller / agent | 未通话或 DC 未打开 |
| `unsupported_op` | agent | 未知 op |
| `bad_request` | agent | id/params 非法 |
| `timeout` | controller | 3s 内无回执（对端 UI 未运行/无响应） |
| `device_not_found` | daemon 透传 | 设备不存在 |
| `unsupported_profile` | daemon 透传 | 档位不支持 |
| `command_failed` | agent | daemon 未给出更具体 code 的失败 |

## B.5 UI 内部设计

### B.5.1 新增文件

```
ui/qt_console/src/remote/remote_protocol.{h,cpp}    # 信封解析/构造、op 表
ui/qt_console/src/remote/remote_controller.{h,cpp}  # PC 侧
ui/qt_console/src/remote/remote_agent.{h,cpp}       # 板卡侧
ui/qt_console/src/panels/remote_devices_panel.{h,cpp}
```

### B.5.2 `RemoteCommandSink`

为 QtTest 注入假后端，避免依赖真实 socket：

```cpp
class RemoteCommandSink {
 public:
  virtual ~RemoteCommandSink() = default;
  // 发一条现有 IPC 命令；out_id 返回本次 JSON 请求 id（用于匹配 command.result）。
  virtual bool Send(const QString& cmd, const QVariantMap& params,
                    int* out_id) = 0;
};
```

`BackendClient` 增加重载：

```cpp
bool sendCommand(const QString& cmd, const QVariantMap& params, int* out_id);
```

原 `sendCommand` 转调新重载。agent 用 `out_id` 精确匹配 `command.result.id`。

### B.5.3 `RemoteController`（PC）

```cpp
class RemoteController : public QObject {
  Q_OBJECT
 public:
  RemoteController(RemoteCommandSink* sink, QObject* parent = nullptr);

  bool Request(const QString& op, const QVariantMap& params = {});
  void OnDcOpen();      // 发 hello
  void OnDcClosed();    // 清 pending + supported=false
  bool HandleDcMessage(const QString& text);  // true = 已消费
  void setRequestTimeoutMs(int ms);           // 测试可缩短
 signals:
  void event(const QJsonObject&);  // remote_supported/devices/caps/status/result/policy
  void requestSent(const QString& op, const QJsonObject& rc);
};
```

行为：
- `Request` 校验 op；未通话/DC 关闭 → 立即 `remote_control.result ok=false code=not_in_call`。
- 每个请求记录 `{op, id, QTimer(3s)}`；超时发 `code=timeout`，并从 pending 删除。
- `hello` 超时额外发 `remote_supported{supported:false,reason:"no_agent"}`。
- 回执按 `id` 匹配；未知 id 忽略但视为已消费（避免落进聊天日志）。
- `ev=state` → 发 `remote_status`（status 字段展开到顶层）。
- `ev=devices_changed` → 发 `remote_devices_changed`，并自动 `Request("list")`。
- `ev=policy` → `remote_policy`。
- `list` 回执 → `remote_devices`（含 status）；`caps` 回执 → `remote_caps{id,formats}`。
- 写操作回执 → 若带 status，先发 `remote_status`，再发 `remote_control.result`。
- `remote_control.result.cmd` 使用可读命令名：`remote_list`、`remote_status`、
  `remote_caps`、`remote_video_on/off`、`remote_set_video_device`、
  `remote_set_video_profile`、`remote_audio_on/off`、`remote_set_audio_device`、
  `remote_set_audio_output_device`。

### B.5.4 `RemoteAgent`（板卡）

```cpp
class RemoteAgent : public QObject {
  Q_OBJECT
 public:
  RemoteAgent(RemoteCommandSink* sink, AppState* state, QObject* parent = nullptr);

  bool HandleDcMessage(const QString& text);  // true = 已消费（请求）
  void OnBackendEvent(const QJsonObject& event);  // command.result / 热插拔 / 状态
  void SetAllowed(bool allowed);
  bool allowed() const;
 signals:
  void event(const QJsonObject&);  // 本地 remote_policy
};
```

行为：
- 只消费含 `rc.op` 的请求；回执/事件返回 false。
- `hello` 不检查允许开关，始终回 `{proto, allowed, caps}`。
- 其余 op：`allowed==false` → `denied`；`!state.inCall || !state.dcOpen` → `not_in_call`。
- 参数校验失败 → `bad_request`；未知 op → `unsupported_op`。
- 写操作：用 `Send(cmd, params, &id)` 下发，pending 记录 `{rc_id, op, cmd, timer(2s)}`；
  收到同 `id` 的 `command.result` 后回执：
  - `ok=true` → `status` 用当前 AppState 构造；
  - `ok=false` → `code` 用 daemon 的 code（如 `unsupported_profile`），否则 `command_failed`。
- `status`：下发 `get_video_status`+`get_audio_status`，收齐两条 `command.result`
  或 1s 后回执。
- `list`：一次性下发 5 条查询（见 op 表），收齐 5 条 `command.result` 或 2.5s 后回执；
  AppState 在 `command.result` 之前已应用对应事件（同一 socket 顺序保证）。
- `video.caps`：下发 `get_video_device_capabilities id`；同时监听
  `video_device_capabilities` 事件，按 `id` 缓存 formats；`command.result` 到达后回执。
- 本地缓存的 `video_devices`/音频设备/状态全部来自 AppState。
- 主动事件（节流 150ms）：
  - `video_devices_changed`、`audio_devices_changed`、`audio_output_devices_changed`
    → `{"ev":"devices_changed"}`；
  - `video.state`、`audio.state`、`video_params`、`video_profile`、`video_device`、
    `audio_device`、`audio_output_device` → `{"ev":"state","status":...}`。
- 发送回执/事件统一用 `data_channel_msg` 命令；DC 关闭时静默丢弃。

### B.5.5 `AppState`

新增 `RemoteInfo`：

```cpp
struct RemoteDeviceInfo { QString id,name; bool synthetic=false;
                          int width=0,height=0,fps=0; };
struct RemoteAudioDevice { QString id,name,available;
                           int sampleRate=0,channels=0; bool isDefault=false; };
struct RemoteStatusInfo { bool videoEnabled=false,audioEnabled=false;
  QString videoDeviceId,videoDeviceName,audioInId,audioInName,
          audioOutId,audioOutName; int width=0,height=0,fps=0; };
struct RemoteInfo {
  bool supportedKnown=false, supported=false, permitted=true, present=false;
  QString reason;
  RemoteStatusInfo status;
  QVector<RemoteDeviceInfo> videoDevices;
  QHash<QString,QVector<VideoProfileOption>> capsById;
  QVector<VideoProfileOption> profiles;      // 当前设备的能力（selectable）
  QString profilesDeviceId;
  QVector<RemoteAudioDevice> audioIn, audioOut;
  bool lastOk=true; QString lastCmd,lastCode,lastMsg;
  bool agentEnabled=false, agentAllowed=true;  // 本地 agent 状态
};
```

- 处理本地事件：`remote_supported`、`remote_devices`、`remote_caps`、
  `remote_status`、`remote_devices_changed`、`remote_policy`、`remote_control.result`。
- profiles 规则：`capsById[status.videoDeviceId]` 中 `selectable=true` 的
  `(width,height,fps)`；无则取第一个设备。
- `remote_control.result`：成功/失败都写 `lastAction`（channel=`remote`）；
  失败写 `lastError`。
- `remote_policy` 同时更新 `agentAllowed`。
- `snapshot()["remote"]`：

```jsonc
{"supportedKnown":true,"supported":true,"reason":"","permitted":true,
 "present":true,"agent":{"enabled":true,"allowed":true},
 "status":{"videoEnabled":false,"videoDeviceId":"","videoDeviceName":"",
           "width":0,"height":0,"fps":0,"audioEnabled":false,
           "audioInId":"","audioInName":"","audioOutId":"","audioOutName":""},
 "videoDevices":[...],"profiles":[{"width":640,"height":480,"fps":30}],
 "profilesDeviceId":"synthetic","audioIn":[...],"audioOut":[...],
 "lastResult":{"cmd":"remote_video_on","ok":true,"code":""}}
```

### B.5.6 `RemoteDevicesPanel`

objectName：

| objectName | 类型 | 行为 |
|---|---|---|
| `remoteStateLabel` | QLabel | 状态/禁用原因（纯展示） |
| `remoteRefreshButton` | QPushButton | 发 `list` + `status` |
| `remoteVideoDeviceCombo` | QComboBox | 用户选择后发 `video.device` + `video.caps`（与本地视频页一致，立即生效） |
| `remoteVideoProfileCombo` | QComboBox | data 为 `"WxHxF"`，来自 remote.profiles |
| `remoteVideoApply` | QPushButton | 发 `video.profile` |
| `remoteVideoToggle` | QPushButton | 文本随 status 切换；发 `video.on/off` |
| `remoteVideoStatus` | QLabel | 当前设备/档位/开关（纯展示） |
| `remoteAudioInCombo` | QComboBox | 选择后立即发 `audio.in` |
| `remoteAudioOutCombo` | QComboBox | 选择后立即发 `audio.out` |
| `remoteAudioToggle` | QPushButton | 发 `audio.on/off` |
| `remoteAudioStatus` | QLabel | 当前输入/输出/开关（纯展示） |

- 信号：`remoteRequested(const QString& op, const QVariantMap& params)`，
  由 MainWindow 转给 `RemoteController::Request`。
- gating：`!inCall` → “未通话”；`!dcOpen` → “数据通道未打开”；
  `!supportedKnown` → “正在握手”；`!supported` → “对端不支持/未运行”；
  `!permitted` → “对端已关闭远端控制”；其余启用。
- 回填时用 `QSignalBlocker`，避免状态刷新触发命令。
- 设备下拉项 data=id、text=name；档位 text=`640×480@30`。
- 紧凑布局下由外层 QScrollArea 承载。

### B.5.7 MainWindow 路由

- 成员：`RemoteController* remote_controller_`（仅在 `remote_page_enabled_`
  时创建；板卡页签隐藏时不发 hello，避免无意义请求）、
  `RemoteAgent* remote_agent_`（env 开启时创建）。
- `OnEvent` 最前面处理 `data_channel_msg`：

```cpp
const QString text = event.value("text").toString();
if (remote_controller_ && remote_controller_->HandleDcMessage(text)) return;
if (remote_agent_ && remote_agent_->HandleDcMessage(text)) return;
// 普通消息：原逻辑
```

- `data_channel.state`：`open → controller->OnDcOpen()`；`closed → OnDcClosed()`。
- `AppState::changed` 后若 `inCall && dcOpen` 且尚未握手，调用
  `controller->EnsureHandshake()`（内部有状态位，不会重复轰炸）。
- controller / agent 的 `event` → 若是 `remote_control.result` 失败写
  `local.error`、成功写 `local.result`；然后 `app_state_->apply(ev)`。
- panel 的 `remoteRequested` → `controller->Request(op, params)`。
- 页签：诊断页后追加索引 4，仅 `remote_page_enabled_` 时创建。
- 切页 index 4 → `Request("list")` + `Request("status")`。
- agent 的 `event(remote_policy)` → AppState；诊断页复选框回显。
- 内部 rc 发送不经过 `MainWindow::SendCommand`，因此不会产生
  “数据通道已发送: ...” 的本地日志；命令日志（`--command-log`）仍记录，
  便于测试。

### B.5.8 诊断页“允许远端控制”

- `DiagnosticsPanel` 顶部动作栏下方新增 `QWidget remoteAllowRow`，
  内含 `QCheckBox remoteAllowCheck`（默认勾选）和一句灰色说明。
- 仅 `state.remote.agentEnabled` 时显示整行；PC（agent 关闭）不显示。
- 勾选变化 → 信号 `remoteAllowedChanged(bool)` → MainWindow 调
  `remote_agent_->SetAllowed()`，不经过 daemon。
- `applyState` 用 `QSignalBlocker` 回显。
- 紧凑布局：该行位于诊断页最上方，1024×600 下可见。

## B.6 时序与线程

- UI 全部在 Qt 主线程；`BackendClient` 信号也在主线程。
- 控制器超时 3s；agent 单条 IPC 回执 2s；`list` 收集 2.5s；
  agent 主动 `state` 事件节流 150ms。
- 同一时刻 controller 的 pending 以 rc id 区分；agent 的 pending 以 IPC id 区分。
- 旧回执（超时后到达）：controller 找不到 pending → 忽略但消费；
  agent 找不到 pending → 忽略。
- 断开连接/挂断：MainWindow 收到 `data_channel.state=closed` 或
  `ipc.disconnected` → controller 清空 pending、supported 复位；
  agent 清空 pending、停止主动事件。

## B.7 部署与配置

| 文件 | 改动 |
|---|---|
| `deploy/board/wc_app.sh` | `WEBRTC_UI_REMOTE_AGENT=1`、`WEBRTC_UI_REMOTE_PAGE=0` |
| `deploy/pc/wc_app.sh` | 不变（页面默认显示、agent 默认关闭） |
| `qt_console.pro` | 加入 remote 三个类 + 面板 |
| `tst_main_window.pro` / `tst_panels.pro` | 加入新源文件 |
| `MANUAL_TEST.md` | 新增 5.7 手工步骤 |

板卡部署：只上传新的 `qt_console`（engine 未改，无需更新 daemon）。

## B.8 测试方案

### B.8.1 QtTest（先写用例，再实现）

| 套件 | 新增用例 | 覆盖 |
|---|---|---|
| `tst_remote_protocol`（新） | 8 | 请求/回执/事件解析、非法 JSON、无 rc、未知 op、错误码、status/devices 构造 |
| `tst_remote_controller`（新） | 7 | hello/list/caps/status 路由、id 匹配、3s 超时（测试注入 80ms）、DC 关闭 not_in_call、devices_changed 自动 list、未知 id 忽略 |
| `tst_remote_agent`（新） | 9 | hello、denied、not_in_call、unknown op、video.device/profile、video.on/off、audio.in/out、`command.result` 回执、超时回执、list 收集、caps 缓存 |
| `tst_app_state` | 6 | remote 六个事件、profiles 重算、失败 lastError/actions、snapshot |
| `tst_panels` | 5 | 远端面板 gating、设备回填、档位、开关文案、refresh 发 list+status |
| `tst_main_window` | 4 | 默认有索引 4 页、page=0 时无、agent env 控制复选框、rc 消息不落聊天日志 |
| `tst_command_registry` | 0 | 不新增 daemon 命令，保持 41 条 |

### B.8.2 Python E2E

**辅助模块** `test/ui/remote/fake_peer.py`：
- `FakeAgent`：挂在 B daemon 上，监听 `data_channel_msg`，解析 rc 请求，
  用 `b.send(...)` 执行现有命令，回复 rc；支持 `deny_all`、`drop_all`、
  `unsupported_all` 三种测试模式。
- `FakeController`：挂在 A daemon 上，主动发 rc 请求并等待回执；
  用于驱动真实 UI agent。

**`test/ui/remote/remote_controller_test.py`（PC UI + FakeAgent）**
1. call 建立 → PC UI 切 tab 4 → `remote_devices` 出现；
2. `video.caps` → 档位下拉有选项；
3. 切设备、应用档位、开/关视频、开/关音频、切输入/输出；
4. fake agent `deny_all` → UI `lastError` 含 denied、`actions.last.ok=false`；
5. fake agent `drop_all` → 3s 后 UI 超时反馈；
6. fake agent `unsupported_all` → `supported=false`，页面禁用；
7. 普通聊天消息仍显示（未被吞）；
8. UI 发出的 rc 文本出现在 `--command-log` 的 `data_channel_msg` 中。

**`test/ui/remote/remote_agent_test.py`（FakeController + 板卡 UI agent）**
1. agent UI 以 `WEBRTC_UI_REMOTE_AGENT=1`、`WEBRTC_UI_REMOTE_PAGE=0` 启动；
2. `hello` → `allowed=true`、caps；
3. `list` → 设备/状态；`video.caps` → formats；
4. `video.device`、`video.profile`、`video.on/off` → B daemon 事件
   （`video_device`/`video_profile`/`video.state`）与回执 status；
5. `audio.on/off`、`audio.in/out` → B daemon 事件；
6. UI 脚本取消 `remoteAllowCheck` → 再请求 → `denied`；
7. 未知 op → `unsupported_op`；
8. 普通文本消息不被 agent 回复/消费。

**`test/ui/remote/remote_ui_e2e_test.py`（双 UI 冒烟）**
- UI A（PC 页）+ UI B（agent、隐藏页）各连一个 daemon；
- Python 建 call；A 脚本 wait → tab 4 → refresh → 开视频；
- 断言 A `remote.status.videoEnabled=true`、B `video.state enabled=true`；
- 关视频后两边复位。

### B.8.3 控件矩阵

- `control_manifest.py` 新增 `remote` 组（8 条）：
  `remoteRefreshButton`、`remoteVideoDeviceCombo`、`remoteVideoProfileCombo`、
  `remoteVideoApply`、`remoteVideoToggle`、`remoteAudioInCombo`、
  `remoteAudioOutCombo`、`remoteAudioToggle`；
  纯展示标签加入 `EXCLUDED_OBJECTS`。
- `coverage_test.py` 的 `SUITES` 加 `"remote": "controls_remote_test.py"`。
- `controls_remote_test.py`：
  1. 成功路径（PC UI + FakeAgent）；
  2. 未通话 gating：点所有控件，`assert_no_command` 无 `data_channel_msg`；
  3. denied 反馈；
  4. 普通消息仍可达。
- `remoteAllowCheck` 属于 agent-only 控件，在 `remote_agent_test.py`
  和跨机用例中覆盖，不加入 PC 控件矩阵（源码扫描需在 `EXCLUDED_OBJECTS`
  或按 agent 面板归类，具体在实现时处理）。

### B.8.4 跨机（需要板卡 UI 在线）

目标：PC UI（controller）+ 板卡 UI（agent）真机 relay/auto。

执行方式：
1. 板卡通过 SSH 以专用 socket 启动 daemon + UI：
   `WC_SOCK=/tmp/wc_cross.sock WC_UI_REMOTE_AGENT=1 .../wc_app.sh`；
2. PC 侧起本地信令服务器；两边 daemon 用现有命令注册到 PC 的 `IP:PORT`；
3. PC UI 连接 PC daemon，板卡 UI 连接板卡 daemon；
4. Python 驱动 PC UI 与断言，板卡侧用 SSH 读取 daemon 事件/日志验证。
5. 覆盖：列表、能力、切设备、切档、视频/音频开关、允许开关拒绝、
   摄像头 unbind/bind 后 `devices_changed` 刷新。

若板卡 UI 无法在 SSH 会话中稳定启动，回退方案：用 SSH Unix socket 转发
（`-L /tmp/board.sock:/tmp/wc_cross.sock`）在 PC 上运行一个 agent UI
连接板卡 daemon。该回退只影响测试编排，不影响产品代码。

### B.8.5 回归

QtTest 全量、PC 四控件套件、`coverage_test`、`ui_panes_toggle`、
`ui_quit_on_exit`、`ui_remote_stop`、跨机 smoke/helper/S4。

## B.9 执行阶段与验收

| 阶段 | 内容 | 验收 |
|---|---|---|
| **R0（已完成）** | 回退 daemon 改动、删除 `remote_control.{h,cc}` | `src/` 零 diff；x64/arm64 `webrtc_engine_main` 编译 rc=0 |
| **R1** | `remote_protocol/controller/agent` + `BackendClient` 带 id 重载 + 3 套 QtTest | 新增 QtTest 全绿；不依赖网络 |
| **R2** | AppState remote 域 + `remote_devices_panel` + MainWindow 路由 + 诊断允许开关 + .pro | 主工程编译；`tst_app_state`/`tst_panels`/`tst_main_window` 全绿 |
| **R3** | 板卡启动器 env + PC 启动器确认 | PC UI 5 页签；`WEBRTC_UI_REMOTE_PAGE=0` 的 UI 4 页签；agent 开关生效 |
| **R4** | FakeAgent/FakeController/三套 Python E2E + 控件矩阵 | 全部 PASS；denied/timeout/unsupported 均有反馈 |
| **R5** | 板卡部署 + relay/auto 跨机 + 热插拔 | 跨机用例 PASS；板卡状态与 PC 页一致 |
| **R6** | 回归 + MANUAL_TEST 5.7 + 记忆更新 | 回归无新增失败 |

## B.10 验证命令

```bash
# R0 已完成
cd /home/light/webrtc/checkout/src
ninja -C out/webrtc_client_x64 webrtc_engine_main
ninja -C out/webrtc_client_arm64 webrtc_engine_main

# UI
cd apps/ui/qt_console
make -C build -j8
make -C build-arm64 -j8

# QtTest（沿用现有逐套 qmake 方式；新套件同样）
cd test/build
qmake ../tst_remote_protocol.pro && make -j8 && ./tst_remote_protocol
qmake ../tst_remote_controller.pro && make -j8 && ./tst_remote_controller
qmake ../tst_remote_agent.pro && make -j8 && ./tst_remote_agent
qmake ../tst_app_state.pro && make -j8 && ./tst_app_state
qmake ../tst_panels.pro && make -j8 && ./tst_panels
qmake ../tst_main_window.pro && make -j8 && ./tst_main_window

# Python E2E
cd ../../webrtc_client-26-11-4
python3 test/ui/remote/remote_controller_test.py
python3 test/ui/remote/remote_agent_test.py
python3 test/ui/remote/remote_ui_e2e_test.py
python3 test/ui/controls/controls_remote_test.py
python3 test/ui/controls/coverage_test.py

# 跨机（板卡部署后）
WC_UI_CROSS=1 WC_TRANSPORT=relay python3 test/ui/remote/remote_ui_e2e_test.py
WC_UI_CROSS=1 WC_TRANSPORT=auto  python3 test/ui/remote/remote_ui_e2e_test.py
```

## B.11 风险与处理

| 风险 | 处理 |
|---|---|
| 板卡 UI 未运行导致无 agent | 超时 + `no_agent` 禁用页；启动器保证 UI 与 daemon 同生共死 |
| rc 消息污染聊天日志 | MainWindow 在 `data_channel_msg` 最前面拦截；普通消息不匹配 rc 原样处理 |
| 命令回执与本地用户操作混淆 | agent 用 `command.result.id` 精确匹配，不用 cmd 猜 |
| 板卡热插拔/本地开关不同步 | agent 监听现有 `*_changed`/`*state` 事件，节流推送 |
| 双角色循环 | controller 只消费回执/事件，agent 只消费请求；消息方向不同 |
| 板卡紧凑布局 | 允许开关独立一行；远端页不在板卡创建 |
| 跨机测试编排复杂 | 首选专用 `WC_SOCK` 启动；回退 SSH Unix socket 转发 |
| 板卡掉线 | 暂停等硬件复位，不重试 |

## B.12 不做的内容

- daemon / engine / `command_spec.h` 的任何改动；
- 音量/静音/处理、码率/帧率/降级/关键帧；
- 允许开关持久化；
- headless（无 UI）agent；
- git 提交。


