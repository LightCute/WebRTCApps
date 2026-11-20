# PC ↔ RK3588 跨机参数/性能报告

- transport: `host`
- direction: `board`
- profiles: `640x480@30`
- bitrates: `500` kbps

| profile | bitrate | PC CPU | board CPU | PC PSS | board PSS | PC thr | board thr | PC render | board render |
|---|---:|---:|---:|---:|---:|---:|---:|---|---|
| 640x480@30 | 500 | 76.3% | 47.8% | 57.6 MB | 40.5 MB | 21 | 21 | 640x480 | 640x480 |

## 说明

- 两端均为当前软件 VP8 编解码；板卡为 release 构建，PC 端为 debug 构建。
- host 模式：同 LAN 直连；RTT 只作为参考。
- 参数生效通过 `capture_*` 回显 + 对端 SHM `video_render` 实际分辨率校验。
