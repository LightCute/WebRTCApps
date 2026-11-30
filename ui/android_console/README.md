# Android 控制台（PC 控制台复刻）

> 阶段总结（功能/修复/测试结果/待办）：`docs/superpowers/plans/2026-11-27-android-client-summary.md`

安卓端替代 PC 控制台：连接云信令、双向音视频（H265/Opus）、远端设备全量控制、
机器人摇杆（配置页 + 视频页左下角，仅 controller）、诊断与分类日志。
板卡/PC 服务端零改动；call 角色没有远端/机器人页，也没有视频页摇杆。

- 包名：`com.webrtc.console`
- 目标：HUAWEI MatePad 11.5（BTKR-W00，HarmonyOS 4.2 / Android 12 / arm64）
- 布局：横屏；左侧视频画布（远端主画面 + 本端 PiP），右侧六 Tab

## 功能

| Tab | 内容 |
|---|---|
| 连接 | 注册/注销/刷新名单/呼叫/接听/挂断、ICE relay·auto·srflx·host（选中即生效；通话中切换会重建 PC 并立即重协商）、立即重连、DC 文本 |
| 视频 | 本端摄像头开关、设备、档位、码率、帧率、降级、local/remote 渲染 |
| 音频 | 本端音频开关、输入/输出设备、麦克风静音、扬声器静音/音量 |
| 远端 | list 刷新、视频开关/设备/档位/码率/帧率/降级/关键帧；音频开关/设备/音量/静音/功放/AEC/NS/AGC |
| 机器人 | 允许开关（需通话中 DC open；DC 断开/挂断自动关闭）、速度（默认 30%）、触摸摇杆（WASD 语义）、急停、「在视频预览页显示摇杆」开关 |
| 诊断 | 连接信息、收发统计、音频统计、state.json、分类日志 |

顶部会话栏（对齐 PC `session_bar`）：`● 信令 #id`、`DC open`、`视频 on/off`、
`音频 on/off`、`扬声 on/静音` 五个胶囊 chip；右侧「日志」「配置」按钮分别
收起/展开底部日志栏与右侧六个 Tab。点击 chip 会跳到对应 Tab。

按评审结论**不做**：本端强制关键帧、扬声器硬开关、本端 AEC/NS/AGC。

## 构建

```bash
# 1) WebRTC Android SDK（rtc_use_h265=true），首次约 3–5 分钟/架构
apps/ui/android_console/scripts/build_webrtc_android.sh both

# 2) APK（JDK 17 + Gradle 8.7，本机在 ~/tools/gradle-8.7）
cd apps/ui/android_console
~/tools/gradle-8.7/bin/gradle --no-daemon :app:assembleDebug

# 3) 安装 + 授权 + 启动（多设备时指定序列号）
ADB_SERIAL=<serial> bash scripts/install_debug.sh
```

`local.properties` 的 `sdk.dir` 不入库；依赖走 aliyun 镜像（`settings.gradle.kts`）。

## 调试

```bash
# HarmonyOS 拦截自定义广播，命令走 singleTop Activity intent
adb shell am start -n com.webrtc.console/.MainActivity --es cmd connect \
    --es server 120.79.210.6:8888 --es name android_min
adb shell am start -n com.webrtc.console/.MainActivity --es cmd call --ei peer 1519
adb shell am start -n com.webrtc.console/.MainActivity --es cmd video_on
adb shell am start -n com.webrtc.console/.MainActivity --es cmd video_profile \
    --ei width 1280 --ei height 720 --ei fps 30
adb shell am start -n com.webrtc.console/.MainActivity --es cmd rc --es op \
    video.bitrate --ei kbps 2000
adb shell am start -n com.webrtc.console/.MainActivity --es cmd robot_enable --ez on true
adb shell am start -n com.webrtc.console/.MainActivity --es cmd robot_move --ei x 500 --ei z 0

adb shell run-as com.webrtc.console cat files/state.json   # 每秒刷新
adb logcat -s WCCONSOLE org.webrtc.Logging
adb exec-out screencap -p > /tmp/pad.png
```

其余 cmd：`logout/refresh/answer/hangup/ice/reconnect/video_off/video_device/
bitrate/framerate/degradation/audio_on/audio_off/audio_in/audio_out/volume/
mic_mute/speaker_mute/robot_speed/robot_stop/video_stick/dump`。

视频页摇杆：`--es cmd video_stick --ez on true|false`（等同机器人 Tab 里的开关，
持久化到 SharedPreferences；仅 controller 生效）。

## 测试

```bash
python3 test/android_min_e2e.py --mode smoke
python3 test/android_min_e2e.py --mode connect
python3 test/android_min_e2e.py --mode local     # 收 PC H265 1280x720
ADB_SERIAL=<serial> python3 test/android_min_e2e.py --mode board   # rc 开板卡视频
ADB_SERIAL=<serial> python3 test/android_min_e2e.py --mode uplink  # 摄像头+麦克风上行
ADB_SERIAL=<serial> python3 test/android_min_e2e.py --mode incoming # 被叫接听
ADB_SERIAL=<serial> python3 test/android_min_e2e.py --mode remote  # 远端全量+机器人

# 双机 / UI 黑盒
python3 test/android_joystick_test.py        # 视频页摇杆：开关/触摸/归零/持久化
python3 test/android_controls_test.py both   # 平板 controller + 手机 call 控件矩阵
python3 test/android_pair_test.py            # 单通话 J0–J6 旅程
python3 test/android_render_test.py          # 25s 双向视频稳定性
```

每个用例会先 `am force-stop` 重启 App（清残留相机/会话）；`local/board/remote`
还断言左半屏亮度 > 16，防止“有解码帧但全黑”。

## 已踩的坑

1. **HarmonyOS 拦截自定义广播** → 用 `am start` + `onNewIntent`。
2. **SurfaceView 背景**：给 `SurfaceViewRenderer` 设 `android:background`
   会盖住视频（有帧但全黑），背景放父布局。
3. **双视频 m-line**：`addTrack` 新建 transceiver 会让对端 answer 后上行冻结；
   复用已有 recvonly transceiver（`sender.setTrack` + `SEND_RECV`）。
4. **被叫候选早到**：接听前收到的 candidate 要缓存，设完 remote description 再 flush。
5. **统计选错流**：outbound-rtp 里 RTX/RED 也报 kind=video，取帧数最大的主媒体流。
6. **默认协商 VP8**：`setCodecPreferences` 把 H265 提前。
7. **重连同名** `name_taken`：App 的 `connect()` 先关旧 PeerConnection/信令。
8. 测试要隔离：不同用例用不同注册名，否则云信令旧连接占用名字。
9. 自定义 View 用 XML 声明时 `findViewById` 曾返回 null（`lateinit` 变空导致
   启动闪退）；当前改为代码创建 `SessionBarView` 并插入根布局，避免该问题。

## 分辨率适配

- 以 `smallestScreenWidthDp >= 600` 区分平板/手机：
  - 平板：视频:Tab = 2:1，日志栏 180dp 且默认显示，PiP 260×150dp；
  - 手机：视频:Tab = 3:2，日志栏 110dp 且默认收起（点「日志」展开），
    会话栏与 Tab 按钮使用紧凑字号；
- Tab 内容统一放在 ScrollView 中，手机横屏不会裁掉底部控件。

## 未做（后续）

- 前台服务/后台通话、锁屏策略；
- 本端 AEC/NS/AGC 运行时切换（需要重建音频链路）；
- PiP 本端预览：当前 PiP 渲染器收不到本端轨的帧（主画布单画面正常），
  已按“单画面”方案交付，PiP 待后续单独讨论方案；
- 双向视频时主画布 sink 已改为互斥（有远端只挂远端，否则本端预览），
  修复了平板端本地/远端画面来回闪烁的问题。
