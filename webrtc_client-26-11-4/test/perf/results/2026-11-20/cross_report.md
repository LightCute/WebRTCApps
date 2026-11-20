# PC ↔ RK3588 跨机参数/性能报告

- transport: `host`
- direction: `pc`
- profiles: `640x480@30,1280x720@30,1920x1080@30`
- bitrates: `500,1500` kbps

| profile | bitrate | PC CPU | board CPU | PC PSS | board PSS | PC thr | board thr | PC render | board render |
|---|---:|---:|---:|---:|---:|---:|---:|---|---|
| 640x480@30 | 500 | 73.2% | 46.1% | 58.5 MB | 40.1 MB | 21 | 21 | 640x480 | 640x480 |
| 640x480@30 | 1500 | 57.1% | 48.4% | 58.9 MB | 40.4 MB | 21 | 21 | 640x480 | 640x480 |
| 1280x720@30 | 500 | 143.4% | 152.0% | 125.2 MB | 98.7 MB | 24 | 24 | 1280x720 | 1280x720 |
| 1280x720@30 | 1500 | 184.8% | 146.8% | 126.7 MB | 98.7 MB | 24 | 24 | 1280x720 | 1280x720 |
| 1920x1080@30 | 500 | 272.3% | 109.9% | 209.1 MB | 126.2 MB | 29 | 21 | 640x360 | 1920x1080 |
| 1920x1080@30 | 1500 | 293.7% | 141.6% | 212.1 MB | 127.0 MB | 29 | 24 | 640x360 | 1920x1080 |

## 纯音频

| side | CPU | PSS | recv pkts | send pkts | playout |
|---|---:|---:|---:|---:|---|
| PC | 26.0% | 198.0 MB | 874 | 883 | playing=True delay=30ms |
| board | 40.8% | 112.1 MB | 884 | 884 | playing=True delay=25ms |

## 说明

- 两端均为当前软件 VP8 编解码；板卡为 release 构建，PC 端为 debug 构建。
- host 模式：同 LAN 直连；RTT 只作为参考。
- 参数生效通过 `capture_*` 回显 + 对端 SHM `video_render` 实际分辨率校验。
