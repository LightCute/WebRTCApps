# 机器人底盘串口协议（远端客户端 → 板卡 → 单片机）

本文面向上位机（单片机）固件开发者，说明从远端客户端操作机器人，到板卡
写串口、单片机接收并驱动电机的完整逻辑。

代码位置：

- 远端发送端（PC）：`apps/ui/qt_console/src/robot/robot_controller.cpp`
- 远端发送端（安卓）：`apps/ui/android_console/app/src/main/java/com/webrtc/console/RobotController.kt`
- 板卡接收端：`apps/ui/qt_console/src/robot/robot_agent.cpp`
- 串口构造：`apps/ui/qt_console/src/robot/robot_serial.cpp`
- 协议解析：`apps/ui/qt_console/src/robot/robot_protocol.cpp`

---

## 1. 数据链路

```
PC qt_console / Android 客户端
  │  WASD 键盘 / 触摸摇杆
  │  chat DataChannel（JSON 文本）
  ▼
板卡 webrtc_client 引擎（只负责转发文本，不解析 robot）
  ▼
板卡 qt_console 进程 · RobotAgent
  │  解析 robot 信封、限幅、deadman
  │  /dev/ttyS9  115200 8N1  ASCII
  ▼
单片机（底盘）
```

引擎对 DataChannel 文本是透明的；机器人协议由板卡 UI 的 `RobotAgent` 处理。

---

## 2. DataChannel 层（发送端 → 板卡）

### 2.1 请求

移动（10 Hz 心跳）：

```json
{"robot":{"v":1,"seq":123,"type":"move","x":500,"z":0}}
```

停止：

```json
{"robot":{"v":1,"seq":124,"type":"stop"}}
```

字段：

| 字段 | 说明 |
|---|---|
| `v` | 协议版本，当前 1 |
| `seq` | 递增序号；重复 seq 板卡只回 ack，不重复写串口 |
| `type` | `move` / `stop` |
| `x` | `-1000..1000`，**正=前进，负=后退**，超范围 clamp |
| `z` | `-1000..1000`，**正=左转，负=右转**，超范围 clamp |

`x/z` 是发送端按速度百分比缩放后的值：

- PC：`x = 轴x * speed% / 100`（默认速度 30%），每 100 ms 发一次
- 安卓：`x = 轴x * speed% / 100`（默认速度 50%），每 100 ms 发一次

### 2.2 回执与事件（板卡 → 远端）

```json
{"robot":{"v":1,"ack":123,"ok":true,"serial":true}}
{"robot":{"v":1,"ev":"serial","open":true,"path":"/dev/ttyS9","error":""}}
```

`ack.ok=true` 只表示**已成功写入串口**，不代表单片机已执行。

### 2.3 停止请求的触发条件

发送端（PC/安卓）在以下情况发 `type=stop`：

- 所有 WASD 松开 / 摇杆松手（轴归零）
- 窗口失焦、关闭“键盘控制/允许机器人控制”
- 急停按钮
- DataChannel 关闭
- 800 ms 未收到板卡 ack（看门狗）

板卡 `RobotAgent` 在以下情况**自己**写停止帧：

- 300 ms（`deadman_ms`）内没有收到新的 move
- 收到 `type=stop`
- DataChannel 关闭
- UI 进程退出

---

## 3. 串口层（单片机实际收到的字节）

### 3.1 物理参数

| 项 | 默认值 |
|---|---|
| 设备 | `/dev/ttyS9` |
| 波特率 | 115200 |
| 数据位 / 校验 / 停止位 | 8 / none / 1 |
| 流控 | 无（RTS/CTS 关闭） |
| 编码 | ASCII |
| 帧结束 | `\n`（0x0A） |

串口工作在 raw 模式（`cfmakeraw`），没有额外封包、校验和或序号字段。

### 3.2 移动帧

```
M <x> <z>\n
```

- `x/z` 是板卡已经 **按 `x_scale/z_scale` 缩放并 clamp 到 `max_x/max_z`** 后的整数；
- 默认 scale=1.0、max=1000，因此范围就是 `-1000..1000`；
- 运动期间每约 100 ms 一条（发送端心跳），相同内容会重复出现。

示例：

| 操作（30% 速度） | 串口内容 | 字节 |
|---|---|---|
| 前进 | `M 300 0\n` | `4D 20 33 30 30 20 30 0A` |
| 前进+左转 | `M 300 300\n` | `4D 20 33 30 30 20 33 30 30 0A` |
| 后退+右转 | `M -200 -300\n` | `4D 20 2D 32 30 30 20 2D 33 30 30 0A` |

### 3.3 停止帧

```
S\n
```

字节：`53 0A`。

收到后应立即停止所有电机。运动期间如果 300 ms 没有新的 `M` 帧，板卡会主动补发
`S\n`。

### 3.4 模板与配置

板卡 UI 目录下可放 `robot.json`（或环境变量 `WEBRTC_ROBOT_CONFIG` 指定路径），
默认值等价于：

```json
{
  "port": "/dev/ttyS9",
  "baud": 115200,
  "data_bits": 8,
  "parity": "none",
  "stop_bits": 1,
  "mode": "ascii",
  "move_template": "M {x} {z}\\n",
  "stop_template": "S\\n",
  "x_scale": 1.0,
  "z_scale": 1.0,
  "max_x": 1000,
  "max_z": 1000,
  "heartbeat_ms": 100,
  "deadman_ms": 300
}
```

模板支持占位符：`{x}`、`{z}`、`{seq}`、`{speed}`（`speed = max(|x|,|z|)`）。
`\n`/`\r`/`\t` 会用反斜杠转义解析。

环境变量覆盖：`WEBRTC_ROBOT_TTY`、`WEBRTC_ROBOT_BAUD`、`WEBRTC_ROBOT_CONFIG`。

> 如果单片机协议不是 `M x z` 文本帧（例如二进制帧、带校验和），优先改
> `robot.json` 的模板；模板表达不了时再改板卡 `RobotAgent`/`RobotSerial`。

---

## 4. 单片机接收实现建议

### 4.1 行缓冲解析

- 逐字节接收，按 `\n` 切帧；
- 忽略 `\r`；行首行尾空白可 trim；
- 行长度上限（建议 32 字节），超长直接丢弃，防止缓冲区溢出；
- 命令首字符区分：`M` = 移动，`S` = 停止；
- 解析失败/未知命令：丢弃，不动作（靠超时兜底）。

### 4.2 参考 C 代码

```c
#include <stdio.h>
#include <stdint.h>
#include <string.h>

#define LINE_MAX      32
#define CMD_TIMEOUT_MS 500   /* 建议 500ms，大于板卡 300ms deadman */

static char  s_line[LINE_MAX];
static size_t s_len;
static uint32_t s_last_cmd_ms;

static int16_t clamp1000(int v) {
  if (v > 1000) return 1000;
  if (v < -1000) return -1000;
  return (int16_t)v;
}

static void motors_stop(void);
static void motors_apply(int16_t x, int16_t z);

static void handle_line(const char *s) {
  if (s[0] == 'S') {                 /* 停止帧：S */
    motors_stop();
    s_last_cmd_ms = millis();
    return;
  }
  int x = 0, z = 0;
  if (sscanf(s, "M %d %d", &x, &z) == 2) {
    motors_apply(clamp1000(x), clamp1000(z));
    s_last_cmd_ms = millis();        /* 只有合法 M 帧才刷新看门狗 */
  }
  /* 其它内容一律忽略 */
}

void uart_rx_byte(char c) {
  if (c == '\r') return;
  if (c == '\n') {
    s_line[s_len] = '\0';
    if (s_len > 0) handle_line(s_line);
    s_len = 0;
    return;
  }
  if (s_len < LINE_MAX - 1) {
    s_line[s_len++] = c;
  } else {
    s_len = 0;                       /* 超长帧丢弃，等待下一个 \n */
  }
}

/* 主循环或定时器里调用 */
void motor_watchdog_tick(void) {
  if (s_last_cmd_ms != 0 &&
      (millis() - s_last_cmd_ms) > CMD_TIMEOUT_MS) {
    motors_stop();                   /* 板卡死机/断线也保证停车 */
    s_last_cmd_ms = 0;
  }
}

void robot_init(void) {
  s_len = 0;
  s_last_cmd_ms = 0;
  motors_stop();                     /* 上电默认停止 */
}
```

### 4.3 必须遵守的安全规则

1. **上电默认停止**：板卡在 DataChannel 刚打开时不会主动发 `S`，不要等停止帧才初始化安全状态。
2. **独立看门狗**：连续 `CMD_TIMEOUT_MS`（建议 500 ms）没收到合法 `M` 帧就停车；不要依赖板卡的 deadman。
3. **范围校验**：`x/z` 超出 `-1000..1000` 拒绝或 clamp。
4. **解析失败不驱动**：半帧/乱码/未知命令一律忽略，交给超时停车。
5. **`M 0 0` 等同停止**（虽然正常发送端会发 `S`，固件应兼容）。

---

## 5. 轴到电机映射

协议约定：

- `x > 0`：前进；`x < 0`：后退
- `z > 0`：左转；`z < 0`：右转

差速底盘参考混合（**需按你的电机极性/安装方向实测确认**）：

```c
/* 左转时左轮减速、右轮加速 */
int16_t left  = clamp1000(x - z);
int16_t right = clamp1000(x + z);
```

然后按电机驱动换算 PWM：

```c
static void set_wheel(int16_t cmd, int channel) {
  const int deadzone = 30;                 /* 小值不动，避免抖动 */
  if (cmd > -deadzone && cmd < deadzone) {
    motor_brake_or_coast(channel);
    return;
  }
  int dir = (cmd > 0);
  int pwm = (cmd > 0 ? cmd : -cmd) * MAX_PWM / 1000;
  motor_set(channel, dir, pwm);
}

static void motors_apply(int16_t x, int16_t z) {
  set_wheel(clamp1000(x - z), 0);          /* 左轮 */
  set_wheel(clamp1000(x + z), 1);          /* 右轮 */
}

static void motors_stop(void) {
  motor_set(0, 0, 0);
  motor_set(1, 0, 0);
}
```

建议再加：

- 加速度/斜率限制（避免 L 型冲击电流）；
- 堵转/过流保护；
- 急停时先断 PWM 再拉刹车。

---

## 6. 时序与故障行为

| 事件 | 板卡行为 | 单片机应对 |
|---|---|---|
| 摇杆/按键松开 | 发一次 `stop` → `S\n` | 停车 |
| 持续运动 | 每 100 ms 一条 `M` | 持续驱动，刷新看门狗 |
| 板卡 300 ms 收不到新 move | 自动写 `S\n` | 停车（同时自己的看门狗也会停） |
| 对端 800 ms 无 ack | 发送端停止控制并 `stop` | 停车 |
| DataChannel 断开 | 板卡写 `S\n` 并关串口 | 看门狗停车 |
| 板卡 UI 崩溃/断电 | 可能没有 `S\n` | **只能靠单片机看门狗** |
| 串口打开失败 | 无帧，`ev:serial open:false` | 上电默认停止 |
| 单片机重启 | — | 等待第一条 `M`，默认停止 |

**结论：单片机必须有自己的命令超时停车逻辑，不能假设一定能收到 `S`。**

---

## 7. 联调与验证

### 7.1 不接板卡，直接验证单片机

用 USB-TTL 或串口工具给单片机发：

```
M 300 0\n      → 前进
M 300 300\n    → 前进+左转
M -200 -300\n  → 后退+右转
S\n            → 停止
（停发 M 500ms 以上） → 看门狗应自动停车
```

### 7.2 板卡侧观察实际字节

- 板卡 UI 日志会打印：
  - `收到 move seq=... x=... z=...，写串口`
  - `deadman 超时，发送停止`
- 需要看原始字节时：
  ```bash
  strace -e trace=write -p $(pgrep -f qt_console)
  ```
- 自动化测试里用 pty 抓字节，断言：
  - `M 300 0\n`（W 前进 30%）
  - `M 300 300\n`（W+A）
  - `S\n`（松手/deadman）
  见 `apps/webrtc_client-26-11-4/test/ui/robot/robot_serial_e2e_test.py`。

### 7.3 改配置后自检

```bash
# 板卡上
cat /home/elf/wc_app/robot.json     # 没有则使用默认值
```

修改 `robot.json` 后重启板卡 UI（`run_ui.sh`）生效；`deadman_ms` 不要小于发送端
心跳周期（默认 100ms），建议 200–500ms。
