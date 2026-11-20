# PC ↔ RK3588 跨机参数/性能汇总（2026-11-20）

## 拓扑

- PC：i5-12490F + GTX 1080 Ti，`webrtc_client_x64` **debug** 构建；
- 板卡：ELF2 / RK3588，8×A55，`webrtc_client_arm64` **release** 构建；
- 信令：云端 `120.79.210.6:8888`；
- 媒体：`host`（同 LAN 直连）为主，`relay` 只做代表用例；
- 摄像头：两端 USB UVC；板卡 `usb-fc880000.usb-1.2`，PC `usb-0000:00:14.0-8`；
- 参数：两端 `set_video_profile` + `set_bitrate/framerate`，并用对端 SHM `video_render`
  的实际分辨率校验（`video_params.width/height` 在切档后仍是旧值，不可作为实际分辨率的唯一依据）。

## 结果（host，PC 主叫）

| profile | bitrate | PC CPU | 板卡 CPU | PC PSS | 板卡 PSS | 实际 board→PC | 实际 PC→board |
|---|---:|---:|---:|---:|---:|---|---|
| 640×480@30 | 500 | 73.2% | 46.1% | 58.5 MB | 40.1 MB | 640×480 | 640×480 |
| 640×480@30 | 1500 | 57.1% | 48.4% | 58.9 MB | 40.4 MB | 640×480 | 640×480 |
| 1280×720@30 | 500 | 143.4% | 152.0% | 125.2 MB | 98.7 MB | 1280×720 | 1280×720 |
| 1280×720@30 | 1500 | 184.8% | 146.8% | 126.7 MB | 98.7 MB | 1280×720 | 1280×720 |
| 1920×1080@30 | 500 | 272.3% | 109.9% | 209.1 MB | 126.2 MB | **640×360** | 1920×1080 |
| 1920×1080@30 | 1500 | 293.7% | 141.6% | 212.1 MB | 127.0 MB | **640×360** | 1920×1080 |

- **640×480**：板卡 daemon 约 46–48% CPU；PC 约 57–73%（debug）。
- **720p**：两端都到 143–185%，板卡软件 VP8 编码/解码成本明显上来。
- **1080p**：PC→板卡方向能维持 1920×1080；板卡→PC 方向在 500/1500kbps 都被
  QualityScaler 降到 **640×360**，说明 A55 上的软件 VP8 1080p 编码无法稳定维持。
- 720p 起 `capture_format=MJPG`（V4L2 规则：>640×480 优先 MJPG），MJPG 解码也吃 CPU。
- `video_params.width/height` 在切档后仍回显 640×480，**实际分辨率以对端 SHM 为准**；
  这是接口回显的一个已知不一致，建议后续修。

## 纯音频（host）

| 端 | CPU | PSS | recv pkts | send pkts | playout |
|---|---:|---:|---:|---:|---|
| PC | 26.0% | 198.0 MB | 874 | 883 | playing=true, delay=30ms |
| 板卡 | 40.8% | 112.1 MB | 884 | 884 | playing=true, delay=25ms |

两端 `audio_stats` 都确认 opus 双向收发；板卡音频 APM/编码约 40% CPU。

## host vs relay（640×480@30, 500kbps）

| 传输 | PC CPU | 板卡 CPU | 说明 |
|---|---:|---:|---|
| host | 73.2% | 46.1% | 同 LAN 直连 |
| relay | 71.5% | 44.3% | 云端 coturn 中继，CPU 接近 |

## 方向对比（640×480@30, 500kbps, host）

| 主叫 | PC CPU | 板卡 CPU |
|---|---:|---:|
| PC offerer | 73.2% | 46.1% |
| board offerer | 76.3% | 47.8% |

方向对 CPU 影响不大，符合预期。

## 结论

1. 当前板卡 release 构建在 640×480 软件 VP8 下已经占用约半核；720p 接近 1.5 核，
   1080p 板卡→PC 会被降档，**软件 VP8 不适合 RK3588 的 720p/1080p 场景**。
2. 最有价值的优化是 **MPP H.264/H.265 硬编 + MPP 硬解 + RGA 格式转换 + DMA-BUF 零拷贝**；
   老 `client_arm64_linux` 已有完整参考实现。
3. PC 端仍是 debug 构建，CPU 绝对值偏高；后续对比应先出 release 基线。
4. 参数测试发现 `video_params.width/height` 不随 `set_video_profile` 更新，建议列入接口问题清单。

## 复现

```bash
python3 test/perf/perf_cross_params.py --transport host \
  --profiles 640x480@30,1280x720@30,1920x1080@30 \
  --bitrates 500,1500 --framerates 30 --warmup 5 --window 10 --audio

python3 test/perf/perf_cross_report.py \
  test/perf/results/2026-11-20/cross_params_203835.json \
  --out test/perf/results/2026-11-20/cross_report.md
```
