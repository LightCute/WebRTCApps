# 安卓控制台阶段总结（2026-11-27）

## 1. 工程与角色

- 路径：`apps/ui/android_console/`，Kotlin + libwebrtc Android SDK；
- 同一套源码，编译期角色：
  - `-PappRole=controller`（6 Tab：连接/视频/音频/远端/机器人/诊断）；
  - `-PappRole=call`（4 Tab：连接/视频/音频/诊断）；
  - 安装脚本支持 `APP_ROLE=`；
- 运行时按 `smallestScreenWidthDp` 调尺寸：平板 PiP 260×150、日志 180dp；
  手机 PiP 128×72、日志 110dp、紧凑字号；
- 布局统一：视频全屏 / 配置全屏，会话栏「配置/视频」切换，日志在配置界面；
- 设备：平板 BTKR-W00（49FYD25218407327，controller）、
  手机 JLN-AL80（DNSYD23510501081，call）。

## 2. 功能清单

- 信令：注册/名单/呼叫/接听/拒接/挂断/重连/注销；ICE relay/auto/srflx/host
  （下拉即生效、不持久化；空闲下次呼叫生效，通话中立即重建 PC 并 renegotiation）；
- 本端视频：Camera2 设备/档位（480p/720p/1080p 优先标准化）、开关、码率/帧率/降级；
- 本端音频：开关、输入/输出路由、麦克风/扬声器静音、音量；
- 远端页（controller）：list/status/caps、video.*、audio.* 全量 op；
- 机器人（controller）：摇杆、速度、允许、急停、ack/串口状态；
  允许控制要求 `dc.state == "open"`，DC 关闭/挂断/对端离开自动关闭；
  发送失败立即停止控制；默认速度 30%（与 PC 对齐）；
  可选「在视频预览页显示摇杆」：视频页左下角第二个摇杆（同一 RobotController，
  共用 10Hz 心跳/松手 stop/ack 看门狗），开关持久化，仅 controller；
- 渲染：主画面 + PiP，点击 PiP 主副互换；左上信息浮层（remote/local 分辨率/fps/codec）；
- 诊断：连接/收发/音频统计、state.json、分类日志（全部/连接/信令/DC/媒体/错误）；
- 用户列表只显示其他用户（隐藏本机）；
- 调试：adb singleTop intent 指令（connect/call/answer/reject/rc/robot/screen/tab/
  pane/render_local/render_remote/dc_text/ice/freeze/dump）。

## 3. 关键修复（2026-11-26 → 27）

1. **native SIGABRT（signaling 线程操作 View）**：`onTrack`、`onSignalingChange`
   里的渲染器/View 操作全部 post 到主线程；否则 JNI CHECK abort。
2. **disposed MediaStreamTrack 崩溃**：挂断/关视频后旧 track 被再次 add/dispose；
   建呼前 `resetLocalMedia()`、所有 dispose/addSink 容错。
3. **重协商 glare**：排队 + 80–330ms 随机抖动 + 礼貌方 rollback，双向同时开视频可出流。
4. **停流误判黑屏**：只在 `STABLE` 且稳定 1.5s 后、连续 3s 无新帧才判定；停流只
   `clearImage()`，不摘挂 sink、不切 PiP；恢复收帧自动恢复画面。
5. **浮层残留 fps**：停流后 remote 行显示 `remote -- @0fps --`。
6. **PiP**：`setZOrderOnTop(true)`；手机侧断言 PiP 可见、主画面非黑。
7. **档位列表**：标准化 + 排序（480p/720p/1080p/360p/4K…），去掉 `take(40)` 截断。
8. **ICE 模式未生效**：`setIceMode` 未传给会话；已修，host 模式实测选中 host。
   后续又发现下拉框选中后 1 秒被 refresh 回写成 relay → 改为选中即提交、
   去掉「应用」按钮。
9. **通话中切 ICE 不生效（host→relay 不降级）**：只做 `setConfiguration` +
   ICE restart 不行——ICE 选连接先比候选优先级，host 永远优于 relay，
   generation 只是平手 tiebreaker。改为通话中切换时重建本地 PeerConnection，
   丢弃旧候选；并按旧 SDP 的 m-line 顺序复刻 transceiver。
10. **重建相关崩溃/视频不恢复**：远端轨提前 dispose 导致 `PeerConnection.dispose`
    二次释放 → SIGABRT；本端轨 `setTrack(track, true)` 把所有权交给旧 sender，
    旧 PC dispose 时连本端轨一起释放 → `addTrack` 报 disposed。分别改为
    不 dispose 远端轨、`setTrack(..., false)` 由本类管理生命周期；DC 初始状态
    （CONNECTING）也改为建链时立即上报，避免重建后 UI 残留 open。
9. **name_taken**：重连过快，服务端旧名字未释放；客户端自动 2s 重试一次。
10. **UI/交互**：统一双全屏、列表隐藏本机、拒绝来电、调试指令补全。

## 4. 测试与结果

- 脚本：`test/android_device.py`、`android_pair_test.py`（J0–J6 单通话旅程 +
  独立语义）、`android_controls_test.py`、`android_render_test.py`、
  `android_joystick_test.py`（视频页摇杆：开关/触摸/归零/重启持久化）、
  `android_soak_test.py`；
- 最近一轮配对旅程：29/30，唯一失败为 J3 重连自动重试与 J4 的时序竞态
  （断言已改为等待名单就绪，未复跑）；其余全 PASS；
- 稳态渲染：25 秒双向视频 + 中途切档，手机 0 黑帧、PiP 可见、主画面非黑 → PASS；
- 控件黑盒：**56/56**（平板 controller 29 + 手机 call 27，含 call 无
  远端/机器人 Tab、无视频页摇杆的断言）；
- 视频页摇杆：`android_joystick_test.py` **10/10 PASS**（开关、左下角 rect、
  触摸轴值、松手归零、隐藏、重启持久化）；
- ICE 模式 `android_ice_mode_test.py`：空闲 4 模式选中不回弹 + 重启回 relay
  **全 PASS**；通话中 relay→host→relay 重建 **14/14 PASS**（候选类型实际
  切换、通话保持、视频恢复、DC connecting→open、无崩溃）；
- 板卡：remote 全量 op + 机器人 ack 通过；2 分钟 soak 在 glare 修复前失败，
  修复后未重跑；
- 崩溃：最近多轮测试期间两端 0 次 native/Java 崩溃。

## 5. 已知限制 / 待办

- 机器人控制：**安卓主叫板卡（实际使用方向）MCU 上电实测 33/33 PASS**——
  无通话拒绝、通话中允许/切页/空闲保持、摇杆移动、板卡 ack 回传、松手停止、
  挂断自动禁用/停止全部通过；**T5 360° 扫描 24 个方向全通过**。
  两个关键修复：
  - ack 看门狗 800→2500ms（容忍生产 UI 视频负载下 ~933ms 的 ack 抖动）；
  - **空闲/重新启用时重置 `lastAckSeq/lastAckAt`**：否则松手停顿超过超时后，
    下一次拉杆在发送前用旧时间戳误判超时、自动取消勾选（“只有第一次能动”）。
  仅“板卡主叫安卓”方向 ack 不达（非实际使用方向，板卡 300ms deadman 兜底）。
- srflx 模式：本 LAN 无 NAT hairpin，未做连通性验证（代码保留 STUN-only + NOHOST）；
- 2 分钟 soak：待重跑；
- 文档：README/MANUAL 仍需补本轮修复；
- 后续：前台服务/后台通话、release 签名打包、UI 优化、长稳/性能数据。

## 6. name_taken 说明

信令服务器按注册名唯一；`reconnect` 先 `leave` 再立即关闭 WebSocket 并用同名注册，
服务端异步清理旧会话，可能导致 `name_taken`。与 coturn/relay 分配无关。
当前处理：客户端收到 `name_taken` 后 2 秒自动重试一次；更彻底方案为服务端同名顶替
或客户端指数退避。
