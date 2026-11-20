# PC ↔ RK3588 跨机参数/性能报告

- transport: `relay`
- direction: `pc`
- profiles: `640x480@30`
- bitrates: `500` kbps

| profile | bitrate | PC CPU | board CPU | PC PSS | board PSS | PC thr | board thr | PC render | board render |
|---|---:|---:|---:|---:|---:|---:|---:|---|---|
| 640x480@30 | 500 | 71.5% | 44.3% | 58.0 MB | 40.1 MB | 21 | 21 | 640x480 | 640x480 |

## 纯音频

| side | CPU | PSS | recv pkts | send pkts | playout |
|---|---:|---:|---:|---:|---|
| PC | 17.5% | 54.2 MB | 661 | 668 | playing=True delay=33ms |
| board | 39.5% | 35.9 MB | 667 | 666 | playing=True delay=13ms |

## 说明

- 两端均为当前软件 VP8 编解码；板卡为 release 构建，PC 端为 debug 构建。
- host 模式：同 LAN 直连；RTT 只作为参考。
- 参数生效通过 `capture_*` 回显 + 对端 SHM `video_render` 实际分辨率校验。
