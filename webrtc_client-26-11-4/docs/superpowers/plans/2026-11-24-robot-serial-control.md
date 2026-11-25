# PC 键盘控制机器人底盘（DataChannel → 板卡串口输出）

日期：2026-11-24
状态：**已完成并验证（2026-11-24）**
关联：`2026-11-24-remote-devices-control.md`（复用同一套 UI agent / `data_channel_msg` 架构）

## 已确认的决策

1. 串口设备 `/dev/ttyS9`，115200 8N1；板卡 `elf` 已在 `dialout` 组。
2. 底盘协议采用**可配置 ASCII 模板**（方案 B），配置文件
   `/home/elf/wc_app/robot.json`，缺失时使用内置默认值。
3. 运动语义：**按住持续运动，松开立即停止**。
4. PC 页提供速度滑块（10–100%，默认 30%）。
5. 急停：PC 页按钮 + 空格键；急停后必须重新启用才能再动。
6. 按住时 10Hz 重发，板卡 300ms 收不到指令自动发停止帧。
7. 键盘只在 UI 窗口激活、且焦点不在输入框时采集；不做全局热键。
8. 板卡**不做“允许/使能”开关**：系统边界就是串口输出，收到合法指令就写串口。
9. 自动化测试先用 pty 假串口；真底盘轮子不在本功能验证范围。
10. 不改 daemon / engine / `command_spec.h`。

---

## 1. 架构

```
PC UI（WASD 键盘）
  │ 现有 IPC：data_channel_msg {"robot":{...}}
PC daemon ── chat DataChannel ──► 板卡 daemon
                                   │ 现有 IPC 事件：data_channel_msg
                                   ▼
                             板卡 UI（RobotAgent）
                                   │ POSIX termios
                                   ▼
                              /dev/ttyS9 → 底盘
```

回执/状态沿反方向用 `data_channel_msg` 返回，PC 页显示 ack 与串口状态。

daemon 不解析 `robot`，只做透明转发；与远端设备控制互不影响。

## 2. 协议

### 2.1 PC → 板卡

```jsonc
{"robot":{"v":1,"seq":12,"type":"move","x":300,"z":0}}
{"robot":{"v":1,"seq":13,"type":"stop"}}
```

- `x`：前进/后退，-1000..1000；
- `z`：左转/右转，-1000..1000；
- `seq`：PC 单调递增；
- 无按键时发 `type=stop`，不持续发 move。

按键映射（按住有效）：

| 按键 | 效果 |
|---|---|
| W | x += speed |
| S | x -= speed |
| A | z += speed |
| D | z -= speed |

`speed = 速度百分比 × 10`（30% → 300，100% → 1000）。
W+S 或 A+D 同时按下时该轴归零。允许 W+A / W+D 组合。

### 2.2 板卡 → PC

```jsonc
{"robot":{"v":1,"ack":12,"ok":true,"serial":true}}
{"robot":{"v":1,"ev":"serial","open":true,"path":"/dev/ttyS9","error":""}}
{"robot":{"v":1,"ev":"serial","open":false,"error":"open failed: ..."}}
```

- 每条指令回一个 ack（10Hz 量级，流量可忽略）；
- 串口打开/关闭/写失败时发 `ev=serial`；
- PC 用 ack 序号与时间显示链路状态。

### 2.3 冲突处理

- 板卡只消费含 `robot` 对象的 JSON；含 `rc` 的仍走远端设备逻辑；
- 普通 `data_channel_msg` 原样进入聊天日志；
- 板卡对 `x/z` 裁剪到 [-1000,1000]，忽略重复 `seq`、非法 type/JSON。

## 3. 串口与配置

### 3.1 默认配置（内置）

```jsonc
{
  "port": "/dev/ttyS9",
  "baud": 115200,
  "data_bits": 8,
  "parity": "none",
  "stop_bits": 1,
  "mode": "ascii",
  "move_template": "M {x} {z}\n",
  "stop_template": "S\n",
  "x_scale": 1.0,
  "z_scale": 1.0,
  "max_x": 1000,
  "max_z": 1000,
  "heartbeat_ms": 100,
  "deadman_ms": 300
}
```

配置文件：`/home/elf/wc_app/robot.json`；可用环境变量覆盖：

| 环境变量 | 作用 |
|---|---|
| `WEBRTC_ROBOT_CONFIG` | 配置文件路径 |
| `WEBRTC_ROBOT_TTY` | 覆盖串口设备（测试指向 pty） |
| `WEBRTC_ROBOT_BAUD` | 覆盖波特率 |

模板支持 `{x}` `{z}` `{seq}` `{speed}`，支持 `\n` `\r` `\t`。
`x/y` 先乘 `x_scale/z_scale`，再裁剪到 `max_x/max_z`。
`mode` 首版只支持 `ascii`；其它值报配置错误，不打开串口。

### 3.2 串口实现

- POSIX `open(O_RDWR|O_NOCTTY)` + `termios` raw 8N1，无流控；
- 首次收到 move 时惰性打开；打开失败回 ack `ok=false, serial=false`，
  每秒最多重试一次；
- 写失败 → 立即发停止帧（尽力）、关闭串口、上报 `ev=serial`；
- 挂断 / DC 关闭 / UI 退出 / 板卡进程退出 → 发停止帧并关闭串口；
- 不引入 Qt SerialPort（PC 端没有该模块；termios 两端可编译、可用 pty 测）。

## 4. UI

### 4.1 PC「远端设备」页新增「机器人控制」组

| objectName | 类型 | 行为 |
|---|---|---|
| `robotEnableCheck` | QCheckBox | “启用键盘控制 (WASD)”，默认关闭 |
| `robotSpeedSlider` | QSlider | 10–100%，默认 30% |
| `robotSpeedLabel` | QLabel | 显示 `30%`（纯展示） |
| `robotStopButton` | QPushButton | 立即发送停止并退出启用状态 |
| `robotStateLabel` | QLabel | 未启用/未通话/已启用/已急停（纯展示） |
| `robotKeyW/A/S/D` | QLabel | 按键状态灯（纯展示） |
| `robotAckLabel` | QLabel | 最近 ack / 串口状态（纯展示） |

启用条件：`inCall && dcOpen`。不满足时复选框禁用并显示原因。
启用后若通话结束/DC 断开 → 自动取消启用并发送停止。

### 4.2 键盘采集

- `MainWindow` 在 `qApp` 上安装事件过滤器；
- 只处理 W/A/S/D/Space，忽略 `isAutoRepeat`；
- 焦点在 `QLineEdit` / `QTextEdit` / `QPlainTextEdit` /
  `QAbstractSpinBox` 或可编辑 ComboBox 时不采集 WASD；
- 窗口失焦（`QEvent::WindowDeactivate`）→ 立即发送停止、清空按键；
- Space 为急停：发送停止 + 取消启用 + 清空按键；
- 带 Ctrl/Alt/Meta 的组合键不采集（避免与快捷键冲突）。

### 4.3 发送时序

- 按键按下/抬起：立即计算 x/z，发一条 move 或 stop；
- 有按键按住时：每 100ms 重发当前 move（心跳）；
- 无按键：只在“从有到无”时发一次 stop；
- 速度滑块变化：下一次发送生效，不单独发命令；
- 每次发送 `seq++`，PC 显示 `sent` 计数与最后 ack。

### 4.4 板卡侧

- `RobotAgent` 常驻（板卡启动器设 `WEBRTC_UI_ROBOT_AGENT=1`）；
- 收到 move：校验/裁剪 → 写串口 → 启动 300ms deadman；
- 收到 stop：写停止帧 → 取消 deadman；
- deadman 超时：写停止帧并清状态；
- 不回传底盘数据（本功能只要求串口输出）。

## 5. 代码结构

新增：

```
ui/qt_console/src/robot/robot_protocol.{h,cpp}   # 信封解析/校验/裁剪
ui/qt_console/src/robot/robot_serial.{h,cpp}     # termios + 配置 + 模板
ui/qt_console/src/robot/robot_controller.{h,cpp} # PC 键盘状态机/心跳/急停
ui/qt_console/src/robot/robot_agent.{h,cpp}      # 板卡解析/串口/deadman/ack
```

修改：

- `app_state.{h,cpp}`：新增 `robot` 域与 snapshot；
- `panels/remote_devices_panel.{h,cpp}`：机器人控制组；
- `main_window.{h,cpp}`：事件过滤器、rc/robot 路由、DC 状态、关闭清理；
- `script_runner.{h,cpp}`：测试动词 `keydown/keyup/focusout/robotstop`；
- `.pro`（主工程 + 相关 QtTest）；
- `deploy/board/wc_app.sh`：`WEBRTC_UI_ROBOT_AGENT=1`；
- `MANUAL_TEST.md`：机器人控制手工步骤。

复用：`RemoteCommandSink`（BackendClient）发送 `data_channel_msg`。

## 6. AppState robot 域

```cpp
struct RobotInfo {
  bool enabled = false;
  int speedPercent = 30;
  QStringList keys;         // "w","a","s","d"
  int lastSeq = 0;
  int sent = 0;
  int ack = 0;
  bool acked = false;
  qint64 lastSendMs = 0;
  qint64 lastAckMs = 0;
  bool serialOpen = false;
  QString serialPath;
  QString serialError;
  QString lastError;
};
```

snapshot：

```jsonc
"robot": {
  "enabled": true, "speedPercent": 30, "keys": ["w","a"],
  "lastSeq": 12, "sent": 12, "ack": 12, "acked": true,
  "serialOpen": true, "serialPath": "/dev/ttyS9",
  "serialError": "", "lastError": ""
}
```

本地事件：`robot_state`、`robot_ack`、`robot_serial`。

## 7. 测试计划

### 7.1 QtTest（先写用例）

| 套件 | 覆盖 |
|---|---|
| `tst_robot_protocol` | 请求/回执解析、x/z 裁剪、非法 JSON/type/seq、模板替换 |
| `tst_robot_serial` | 打开 pty、115200 配置、写帧、关闭、坏路径报错 |
| `tst_robot_controller` | W/S/A/D 状态、组合键、按住心跳、松开停止、失焦停止、禁用停止、急停、速度缩放、seq |
| `tst_robot_agent` | move/stop、deadman（测试注入 50ms）、重复 seq、写失败、ack、串口事件 |
| `tst_app_state` | robot 三个事件与 snapshot |
| `tst_panels` | 机器人组启用/速度/停止信号、gating、状态文本 |
| `tst_main_window` | 仅启用+激活+非输入框时采集 W；输入框内不采集；失焦发停止；Space 急停 |
| `tst_script_runner` | `keydown/keyup/focusout/robotstop` |

### 7.2 Python E2E（本地 pty）

`test/ui/robot/robot_serial_e2e_test.py`：

1. Python `pty.openpty()` 创建 master/slave；
2. 板卡 UI 设 `WEBRTC_UI_ROBOT_AGENT=1`、`WEBRTC_ROBOT_TTY=<slave>`；
3. PC UI + 板卡 UI 建 call；
4. PC 脚本：启用机器人、速度 30%、`keydown w`；
5. 读 master 断言 `M 300 0\n`，并看到 10Hz 重发；
6. `keyup w` → `S\n`；
7. 速度 60 + W → `M 600 0\n`；
8. W+A → `M 300 300\n`；
9. Space 急停 → `S\n` 且 UI 取消启用；
10. 禁用复选框 → `S\n`；
11. 板卡 deadman：只发一条 move，等 400ms → `S\n`；
12. 串口路径改成不存在 → UI 显示 serial 错误、无帧输出。

`test/ui/robot/robot_focus_test.py`：

- 焦点在原始命令台时按 W：不发 move；
- `focusout` 后再按：不发；
- 恢复激活后按 W：发 move；
- 关闭 DC/挂断：发 stop。

### 7.3 跨机

- PC UI ↔ 板卡 UI，板卡侧用 pty + 本地记录器（SSH 读取帧文件）；
- relay/auto 各跑一次按键 → 帧序列；
- 真 `/dev/ttyS9` 只用 `cat`/逻辑分析仪人工确认真实输出，不驱动轮子。

### 7.4 回归

机器人功能跑通后，执行本期未完成的全量回归：

- 15+ 套 QtTest；
- PC 五个控件套件 + coverage；
- `remote_controller/agent/ui_e2e`、跨机 relay/auto；
- `ui_panes_toggle`、`ui_quit_on_exit`、`ui_remote_stop`；
- 板卡部署后 smoke/S4。

## 8. 安全清单

| 场景 | 行为 |
|---|---|
| 松开所有键 | 立即 stop 帧 |
| 关闭启用复选框 | stop 帧 + 清按键 |
| 窗口失焦 | stop 帧 + 清按键（保持启用状态） |
| 急停 Space/按钮 | stop 帧 + 取消启用 |
| 挂断/DC 关闭 | stop 帧 + 取消启用 |
| 板卡 300ms 无指令 | 自动 stop 帧 |
| 串口写失败 | stop（尽力）+ 关串口 + 上报 |
| 板卡 UI 退出 | stop（尽力）+ 关串口 |
| 非法/越界 x/z | 裁剪/丢弃，不写串口 |
| 焦点在输入框 | 不采集 WASD |

## 9. 阶段与验收

| 阶段 | 内容 | 验收 |
|---|---|---|
| C1 | protocol/serial/controller/agent + 四套 QtTest | 单元测试全绿 |
| C2 | AppState/面板/MainWindow/脚本动词 + QtTest | 主工程编译；相关套件全绿 |
| C3 | pty E2E + 安全用例 | 帧序列/心跳/停止全部正确 |
| C4 | 跨机 pty + 真串口人工输出确认 | relay/auto 通过 |
| C5 | 全量回归 + MANUAL_TEST + 记忆 | 无新增失败 |

## 10. 不做的内容

- 不驱动/验证真实轮子运动；
- 不做底盘回传数据/里程计；
- 不做板卡侧“允许/使能”开关；
- 不做二进制/带校验协议（配置仅 ascii；后续按需扩展）；
- 不做全局键盘热键；
- 不改 daemon/engine/`command_spec.h`；
- 不做 git 提交。

## 11. 执行结果（2026-11-24）

- 实现：`robot_protocol/serial/controller/agent`、面板机器人组、MainWindow 键盘路由、
  AppState robot 域、脚本 `keydown/keyup/focusout/robotstop`。
- QtTest：`tst_robot_protocol`(8)、`tst_robot_serial`(8)、`tst_robot_controller`(11)、
  `tst_robot_agent`(8) 全绿；全量 19 套 QtTest 全绿。
- Python E2E：`robot_serial_e2e_test.py` 11 项通过（W/W+A/心跳/松开/禁用/deadman）。
- 跨机 relay/auto：19 项通过，PC/板卡均确认串口打开，板卡写入 `/dev/ttyS9`。
- 板卡已部署新版 UI（`WEBRTC_UI_ROBOT_AGENT=1`）。
- 未驱动真实轮子；串口字节由 pty 假串口验证。

## 12. 需要最终确认的默认值（已确认）

1. 默认帧：`M {x} {z}\n` / `S\n`（x/z = -1000..1000）是否可接受？
2. 速度默认 30%，范围 10–100% 是否可以？
3. 急停后必须重新勾选“启用键盘控制”才能再动，是否确认？
