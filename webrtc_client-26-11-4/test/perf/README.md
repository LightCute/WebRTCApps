# 性能基线（daemon + UI）

测 2 个 `webrtc_engine_main` + 2 个 `qt_console` 同机运行的资源占用，用于嵌入式选型与回归对比。

## 指标

| 指标 | 来源 | 说明 |
|---|---|---|
| CPU% | `/proc/<pid>/stat` utime+stime | 整进程；另按线程（`task/*/stat` 的 comm）拆分 |
| PSS | `smaps_rollup` | 共享页按比例分摊，**系统占用主口径** |
| USS | `Private_Clean + Private_Dirty` | 进程私有页，判断自身增长/泄漏 |
| RSS | `status:VmRSS` | 参考值；共享库/SHM 会重复计数 |
| 线程数 / 上下文切换 | `/proc/<pid>/status` | 线程泄漏与空转参考 |
| IO | `/proc/<pid>/io` | read_bytes / write_bytes |
| 系统 CPU | `/proc/stat` | 摄像头/USB 中断等不计入进程的开销 |
| SHM | `/dev/shm/wc_video_*` | 每段 4MB × 8 |

UI 的两个 SHM 读线程命名为 `shm-local` / `shm-remote`，便于按线程归因。

## 阶段矩阵

| 阶段 | 状态 | UI 渲染 |
|---|---|---|
| S0 | 空闲（2 daemon 已注册 + 2 UI 已连接） | 关 |
| S1 | 通话，仅 DataChannel | 关 |
| S2 | 通话 + 视频 | 开 |
| S2-off | 通话 + 视频 | 关 |
| S3 | 通话 + 音频 | 关 |
| S4 | 通话 + 视频 + 音频 | 开 |
| S4-off | 通话 + 视频 + 音频 | 关 |

真实摄像头：两台不同的 USB 摄像头，固定 `640×480@30`（640×480 下实际格式为 YUYV）。
开测前会检查设备存在且档位可用；摄像头被占用会直接报错。

## 运行

```bash
# 全矩阵（默认：预热 10s + 20s × 2，阶段间隔 5s）
python3 test/perf/perf_matrix.py

# 冒烟验证（短窗口）
python3 test/perf/perf_matrix.py --stages S0,S1 --warmup 3 --window 5

# 生成 Markdown 报告
python3 test/perf/perf_report.py /tmp/perf_results/perf_<时间>.json \
    --out /tmp/perf_results/report.md
```

结果默认写到 `/tmp/perf_results/perf_<时间>.json`。

首轮 PC 基线（2026-11-20，含两次矩阵与结论）：
`test/perf/results/2026-11-20/README.md`。

## 跨机测试（PC ↔ RK3588）

- `perf_cross_smoke.py`：PC daemon ↔ 板卡 daemon 的注册/通话/DC 冒烟；
- `perf_cross_params.py`：分辨率/帧率/码率参数 + 两端 daemon CPU/PSS/线程采样；
- `perf_transport_stats_test.py`：接收侧 jitter buffer/NACK/RTX/解码耗时统计；
  默认本地字段自检，`--cross` 跑 PC/板卡 host/relay 采集；
- `perf_transport_tuning_test.py`：`set_pc_bitrate` / `set_jitter_min_delay`
  本地自检与跨机 A/B；
- `perf_cross_report.py`：把跨机 JSON 转 Markdown；
- 板卡通过免密 SSH 控制，默认 `WC_BOARD_HOST=192.168.1.121`，二进制在
  `/home/elf/wc_arm_test/`，daemon 以 `elf` + `XDG_RUNTIME_DIR=/run/user/1000` 运行。

```bash
python3 test/perf/perf_cross_smoke.py --transport host
python3 test/perf/perf_cross_params.py --transport host \
  --profiles 640x480@30,1280x720@30 \
  --bitrates 500,1500 --warmup 5 --window 10 --audio
```

## 读数的注意事项

- **场景会影响编码负载**：摄像头画面尽量静态、光照稳定；报告里附实际 render fps 供核对。
- **同机 PSS 相加 ≈ 系统真实占用**；不要用 RSS 相加做内存预算。
- **系统 CPU** 比“四个进程之和”更能反映整体成本（内核/USB/中断不在进程内）。
- 开发机是 PC 基线；嵌入式实机跑同一脚本后再定预算与回归门限。
- 640×480 走 YUYV（未压缩）；若目标使用 720p，需要另加 `1280×720@30`（MJPG）变体。
