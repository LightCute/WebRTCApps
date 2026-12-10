# H264 回归测试计划（2026-12-06）

## 背景

H265 在本项目 WebRTC 构建的接收路径上不可用：接收端持续报
`Generic frame ... has no GoP, dropping frame` 和
`No decodable frame ... requesting keyframe`，NVDEC 与软件解码均复现；
同链路、同文件源、同 GOP 下 **H264 收发稳定 30fps、0 丢帧、0 冻结**。
因此产品回归统一使用 H264，H265 路径暂不作为默认。

## 目标

验证 board→PC 全链路在 H264 下的传输质量：

- transport：host / relay
- 档位：480p / 720p / 1080p
- 码率控制：**完全交给 WebRTC 内核**（BWE 闭环），不做上下限钉死、不手工切档

## 配置（固定）

| 项 | 值 |
|---|---|
| 编码 | H264（板卡 MPP H264，PC h264_sw 解码） |
| 输入 | 板卡本地文件 + `mjpeg_gst_helper_file`，循环播放 |
| 码率 | 不设置 `--bwe-min/start/max`、不传 `--board-kbps`；使用引擎默认 max 2000k，由 BWE 控制实际码率 |
| GOP | 默认 60 |
| `WEBRTC_MPP_RATES_BPS_ONLY` | 1（只影响“不因 SetRates 插 IDR”，不干预码率闭环） |
| 音频 | 关闭 |
| 方向 | 板卡发、PC 收（`--recv-only`），PC Qt UI 显示在桌面 |
| 工作流 | `test/perf/perf_cross_ui_soak.py` |

## 矩阵

先跑 5G 一整轮，再跑 2.4G 一整轮；每轮 6 组。

| # | transport | 档位 | 素材 | 时长 |
|---|---|---|---|---|
| 1 | host | 640x480@30 | 480p_640x480.mp4 | 2 min |
| 2 | host | 1280x720@30 | 720p.mp4 | 2 min |
| 3 | host | 1920x1080@30 | 1080p_upscaled.mp4 | 2 min |
| 4 | relay | 640x480@30 | 480p_640x480.mp4 | 2 min |
| 5 | relay | 1280x720@30 | 720p.mp4 | 2 min |
| 6 | relay | 1920x1080@30 | 1080p_upscaled.mp4 | 2 min |

- 每组 1 次；不达标再单独复跑 1 次。
- 5G 轮与 2.4G 轮使用完全相同的矩阵和参数。

## 前置条件

- 板卡：目标网络（5G 或 2.4G）已固定、power save off、无其它 engine/helper 占用；
- relay：TURN `120.79.210.6:3478` 可用；
- PC：桌面会话正常、无其它 daemon/UI。

## 采集指标（每 2 秒）

- PC UI：display fps、source fps、e2e p50/p95、jitter、capture_to_recv、
  decode、shm、ui_wait；
- 板卡：编码 fps、实际 kbps、target、QP、IDR 数、pacer_delay、BWE、helper fps；
- PC 接收：frames_decoded / dropped、packets_lost、nack、retx、freeze。

## 验收判据

| 档位 | 显示 fps p50 | e2e p50 | e2e p95 | 冻结/2min | 丢包 |
|---|---:|---:|---:|---:|---:|
| 480p host | ≥29 | ≤300ms | ≤800ms | ≤1s | ≤0.5% |
| 720p host | ≥29 | ≤350ms | ≤900ms | ≤1s | ≤0.5% |
| 1080p host | ≥25 | ≤500ms | ≤1200ms | ≤2s | ≤1% |
| 480p relay | ≥28 | ≤500ms | ≤1200ms | ≤2s | ≤2% |
| 720p relay | ≥27 | ≤600ms | ≤1500ms | ≤2s | ≤2% |
| 1080p relay | ≥22 | ≤800ms | ≤1800ms | ≤3s | ≤3% |

所有组 `pacer p95 ≤ 150ms`。

## 产出物

- 每组 JSON：`/tmp/h264_regression/<transport>_<profile>.json`
- 汇总报告：`REPORT.md`（fps / e2e / jitter / pacer / 实际码率 vs target /
  丢包 / 丢帧 / 冻结）

## 明确不做

- 不测 H265；
- 不修改 WebRTC/MPP 内核；
- 不手工钉死 BWE 上下限；
- Android 接收暂不在本轮范围。
