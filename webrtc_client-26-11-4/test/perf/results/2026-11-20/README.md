# 2026-11-20 PC 性能基线

环境：i5-12490F（12 核）/ Linux 7.0.0 / 2×daemon + 2×UI 同机，
真实 USB 摄像头 640×480@30（YUYV），预热 10s + 20s × 2，间隔 0.5s。

- `matrix_run1.json` / `matrix_run2.json`：两次完整矩阵原始结果
- `report.md`：第二次运行的汇总表（`perf_report.py` 生成）

## 结论摘要（第二次运行；括号为第一次运行）

| 阶段 | daemon CPU / 个 | daemon PSS | UI CPU / 个 | UI PSS | 线程（daemon/UI） |
|---|---|---:|---:|---:|---|
| S0 空闲 | 0.2% | 11.4 MB | 0.2% | 27.5 MB | 15 / 2 |
| S1 仅 DC | 0.2% | 11.5 MB | 0.2% | 27.5 MB | 15 / 2 |
| S2 视频·渲染开 | 56–65%（74–86%） | 42.3 MB | 22–23%（26%） | 41.6 MB | 21 / 4 |
| S2 视频·渲染关 | 91–94%（69–85%） | 46.5 MB | 0.3% | 27.6 MB | 21 / 2 |
| S3 音频 | 24% | 14.3–14.7 MB | 0.3% | 27.6 MB | 16 / 2 |
| S4 音视频·渲染开 | 83–95%（79–83%） | 44.2 MB | 25% | 41.6 MB | 22 / 4 |
| S4 音视频·渲染关 | 118–121%（74–85%） | 47.1 MB | 0.3% | 27.6 MB | 22 / 2 |

- 视频阶段的 SHM：**4 段 × 32MB = 128MB**（两端各 local+remote）。
- 系统 CPU：空闲 8–11%，音频 12–14%，视频 19–24%，音视频 22–24%。

## 按线程（视频阶段典型值）

- daemon：VideoEncoderQueue 27–48%、signaling 8–19%、VideoDecoderQueue 7–13%、
  IncomingVideoStats 6–12%、CaptureThread 6–10%。
- 音频阶段：audio module（APM/ADM）约 10%、AudioEncoderQueue 约 8–9%。
- UI（渲染开）：主线程 20–22%，`shm-local` / `shm-remote` 各约 1.8%。
- UI（渲染关）：进程约 0.3%，无 SHM 线程。

## 重要提示

1. **主机噪声较大**：两次运行的同阶段 CPU 可差 ±30%；系统空闲基线本身 8–11%。
   daemon 在“渲染开/关”之间的差异在两次运行中方向相反，**不能据此判定渲染影响 daemon**。
   渲染对 UI 的影响是稳定且明确的：约 22–25% → 0.3%。
2. 屏幕上 `remote fps` 出现 40–70 的读数，是 `RateMeter` 的平滑窗口效应；绝对帧数看
   `ui_render.remoteFrames/localFrames`。
3. 真实摄像头画面/曝光差异会影响编码复杂度，两个 daemon 的编码负载本来就不对称
   （daemon-b 通常更高）。

## 优化候选（按收益）

1. **UI 重绘**：当前显示节拍每 16ms 调 `setStats` 触发 `update()`，即使没有新帧也在重绘；
   改为“有新帧才重绘”预计能显著降低 UI 主线程 ~20% 的占用。
2. 嵌入式上优先关注编码器与音频 APM（每 daemon 约 10%）；必要时降低档位/fps 或关闭 AEC。
3. 内存预算按 PSS：2×daemon（视频 ~42MB）+ 2×UI（~42MB）+ SHM 128MB ≈ 300MB 量级；
   空闲/音频场景分别约 78MB / 84MB。
