# 安卓双设备互通 + 全控件黑盒测试计划

日期：2026-11-26
状态：**待审核，未执行**
设备：平板 BTKR-W00（49FYD25218407327）、手机 JLN-AL80（DNSYD23510501081），
均为 HarmonyOS 4.2 / Android 12 / arm64。

## 1. 目标

1. 给两台设备安装**按角色构建**的新版 APK；
2. 验证平板 ↔ 手机的双向通话、音视频、被叫、重协商、断开重连；
3. 用 Python 黑盒把**所有控件**按角色和布局各点一遍并断言状态；
4. 平板保持现有布局；手机改为「视频」「配置」两个全屏界面。

## 2. 本轮需要改的 App（已获批准）

### 2.1 编译期角色

- Gradle 参数 `-PappRole=controller|call`，写入 `BuildConfig.APP_ROLE`，
  默认 `controller`；
- `call`：连接/视频/音频/诊断 **4 Tab**，无远端页、无机器人页、无摇杆；
- `controller`：现有 **6 Tab**，可对机器人端下发远端控制与机器人指令；
- `state.json` 增加 `ui.role`。

### 2.2 手机双界面（平板不变）

- 判定：`smallestScreenWidthDp < 600` 为手机；
- 手机：
  - **视频界面**：全屏画面（远端/本端单画面），无侧栏；
  - **配置界面**：全屏 Tab（顶部 Tab 条 + 可滚动内容）；底部日志栏放在
    配置界面，默认收起；
  - 会话栏右侧按钮「配置 / 视频」切换两个界面，默认进入视频界面；
- 平板：维持左视频 + 右 Tab，日志栏 180dp 默认显示；
- `state.json` 增加 `ui.layout`（tablet/phone）、`ui.screen`（video/config）、
  `ui.logPane`、`ui.tabsPane`。

### 2.3 补齐的调试指令与控件

- 调试指令：`tab <n>`、`screen video|config`、`pane log|tabs <on|off>`、
  `render_local <on|off>`、`render_remote <on|off>`、`dc_text <text>`、
  `reject`；
- 新增「拒绝来电」按钮（连接页）；
- 现有指令保持不变。

## 3. 测试脚本

```
apps/ui/android_console/test/
├── android_device.py         # 单设备封装：cmd/state/luma/uiautomator/tap/scroll/reset
├── android_pair_test.py      # 平板↔手机 通话矩阵
├── android_controls_test.py  # 控件清单（按角色/布局裁剪）
└── android_soak_test.py      # 2 分钟双向稳定性
```

`android_device.py` 能力：
- `serial`、`adb(cmd...)`、`cmd(**kw)`（走 singleTop intent）、`state()`、
  `luma()`、`screenshot()`、`reset()`（force-stop + start）；
- `ui_dump()`（uiautomator）、`tap_text("注册")`、`scroll_until(text)`；
- 所有断言失败时打印双方 state 与截图路径。

## 4. 测试矩阵

### 4.1 双设备通话（android_pair_test.py）

| 编号 | 场景 | 断言 |
|---|---|---|
| C1 | 平板(controller) → 手机(call)：注册、名单、呼叫、接听 | 双方 `signaling=signed_in`、`call.state=connected`、`dc=open` |
| C2 | 平板开视频 → 手机接流；手机关视频 | 手机 `inbound` H265 且帧数增长；关后停止 |
| C3 | 手机开视频 → 平板接流；双方同时开 | 双方 inbound/outbound 均增长，单一视频 m-line |
| C4 | 手机开音频 → 平板收音频 | 平板 `audioStream.inPackets` 增长；反向同理 |
| C5 | 通话中切档位（720→640） | 对端 inbound 分辨率随之变化 |
| C6 | 手机���话（reject） | 平板 `call.state=ended`，双方 `dc=closed` |
| C7 | 挂断、注销、立即重连 | 对端收到 leave/roster 更新；重连后 `signed_in` |
| C8 | 手机 → 平板 反向完整呼叫 | 与 C1–C4 对称通过 |
| C9 | 通话中双方关闭视频/音频 | 对端入流停止，状态机无残留 |

### 4.2 控件清单（android_controls_test.py）

每项 = 动作（UI 点击或 intent）+ `state.json` 断言 + 状态栏 chip 断言。
`call` 角色只跑前四组；`controller` 跑全部六组。

**连接（约 13 项）**：服务器/注册名输入、注册、注销、刷新名单、名单选择、
呼叫、接听、拒绝、挂断、ICE 模式应用、立即重连、DC 文本发送、状态栏 chip。
**视频（约 10 项）**：开关、设备选择+应用、档位选择+应用、码率、帧率、
降级、本端预览勾选、远端渲染勾选、状态栏「视频 on/off」。
**音频（约 8 项）**：开关、输入设备+应用、输出设备+应用、麦克风静音、
扬声器静音、音量滑杆、状态栏「音频 on/off / 扬声 静音」。
**远端（约 20 项，仅 controller → 板卡）**：list、视频开关、设备+应用、
档位+应用、码率、帧率、降级、关键帧、音频开关、输入/输出+应用、音量、
扬声器静音、麦克风静音、功放、AEC/NS/AGC。
**机器人（约 5 项，仅 controller → 板卡）**：允许、速度、摇杆 move、
急停、ack/串口状态。
**诊断/壳（约 8 项）**：日志筛选 6 类、转储、JSON 文本、日志/配置收起展开、
chip 跳 Tab、手机 视频/配置 切换、Tab 滚动到底。

负例：
- 未注册呼叫 → `lastError`/状态不变；
- 非法档位/码率/音量 → 校验失败，无状态变更；
- DC 未打开发送 → 错误日志，不崩溃；
- 重复注册/重连 → `name_taken` 后仍可恢复。

### 4.3 稳定性（android_soak_test.py）

- 平板 ↔ 手机，双方 720p 视频 + 音频，运行 2 分钟；
- 每 15s 采样双方 inbound/outbound 帧数与 `dumpsys meminfo` PSS；
- 断言帧数单调增长、无崩溃、PSS 增量记录在报告里。

## 5. 执行顺序

- **P0 构建与安装**：两种角色各构建一次；平板装 controller、手机装 call；
  `force-stop` 后安装、授权、唯一注册名；断言 `ui.role/layout`。
- **P1 双机通话**：跑 C1–C9，失败即记录并继续后续可独立用例。
- **P2 控件清单**：平板/手机分别跑（手机先切到配置界面），
  远端/机器人组只对板卡跑；N/A 项写成报告条目。
- **P3 稳定性**：2 分钟 soak + 截图（手机视频/配置、平板完整界面）。
- **P4 汇总**：通过/失败/N/A 三项清单、截图、PSS/帧率数据；更新 README 与记忆。

## 6. 验收标准

- C1–C9 全部 PASS（允许因对端无 agent 的项标记 N/A）；
- 控件清单：`call` 角色 ≥30 项、`controller` 角色 ≥50 项全部有断言结果；
- 手机两界面切换、平板布局、状态栏 chip 与 PC 文案一致；
- 无 ANR/崩溃；soak 帧数持续增长；
- 不修改板卡/PC 代码。

## 7. 风险

| 风险 | 缓解 |
|---|---|
| 两台设备同名注册冲突 | 每个用例唯一注册名 + 用例前 force-stop |
| uiautomator 中文/滚动定位不稳 | 按 text 定位 + `scroll_until`，失败截图并回退到 intent 动作 |
| 角色构建装错 | 安装后断言 `ui.role`，不符则重装 |
| 手机全屏视频与配置切换引入回归 | 平板布局代码路径保持不变；手机单独分支 |
| 板卡不可用 | 远端/机器人组标记 BLOCKED，不阻塞双机通话 |
| 云端 TURN 偶发失败 | 单用例重试 1 次，记录日志 |

## 8. 交付物

- 两种角色 APK（`app/build/outputs/apk/debug/app-debug.apk` 按参数重打）；
- 上述四个 Python 脚本 + 控件清单结果；
- 测试报告（通过/失败/N/A、截图、帧率/PSS）；
- README / 本计划 / 记忆更新。
