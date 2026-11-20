# WebRTC 性能基线

- CPU：12th Gen Intel(R) Core(TM) i5-12490F（12 核）
- 内核：7.0.0-38-generic · 架构：x86_64
- 采样：预热 10.0s + 20.0s × 2 次，间隔 0.5s

| 阶段 | 说明 | 进程 | CPU% | PSS MB | USS MB | RSS MB | 线程 |
|---|---|---|---:|---:|---:|---:|---:|
| S0 | 空闲基线 | daemon-a | 0.2 | 11.4 | 3.0 | 29.9 | 15 |
| S0 | 空闲基线 | daemon-b | 0.2 | 11.7 | 3.4 | 30.4 | 15 |
| S0 | 空闲基线 | ui-a | 0.2 | 27.5 | 17.1 | 55.4 | 2 |
| S0 | 空闲基线 | ui-b | 0.2 | 27.5 | 17.0 | 55.4 | 2 |
| S0 | 空闲基线 | **system** | 8.3 | - | - | - | - |
| S1 | 通话 · 仅 DataChannel | daemon-a | 0.2 | 11.7 | 3.3 | 30.3 | 15 |
| S1 | 通话 · 仅 DataChannel | daemon-b | 0.2 | 11.4 | 3.1 | 29.9 | 15 |
| S1 | 通话 · 仅 DataChannel | ui-a | 0.2 | 27.5 | 17.0 | 55.4 | 2 |
| S1 | 通话 · 仅 DataChannel | ui-b | 0.3 | 27.6 | 17.1 | 55.4 | 2 |
| S1 | 通话 · 仅 DataChannel | **system** | 10.8 | - | - | - | - |
| S2 | 通话 · 视频 · 渲染开 | daemon-a | 55.9 | 42.3 | 27.1 | 68.0 | 21 |
| S2 | 通话 · 视频 · 渲染开 | daemon-b | 64.6 | 42.4 | 27.1 | 68.1 | 21 |
| S2 | 通话 · 视频 · 渲染开 | ui-a | 22.7 | 41.6 | 27.6 | 73.1 | 4 |
| S2 | 通话 · 视频 · 渲染开 | ui-b | 22.3 | 41.6 | 27.6 | 73.2 | 4 |
| S2 | 通话 · 视频 · 渲染开 | **system** | 18.6 | - | - | - | - |
| S2-off | 通话 · 视频 · 渲染关 | daemon-a | 91.5 | 46.7 | 35.2 | 68.5 | 21 |
| S2-off | 通话 · 视频 · 渲染关 | daemon-b | 93.8 | 46.1 | 34.7 | 67.8 | 21 |
| S2-off | 通话 · 视频 · 渲染关 | ui-a | 0.3 | 27.7 | 17.3 | 55.5 | 2 |
| S2-off | 通话 · 视频 · 渲染关 | ui-b | 0.3 | 27.6 | 17.3 | 55.4 | 2 |
| S2-off | 通话 · 视频 · 渲染关 | **system** | 23.5 | - | - | - | - |
| S3 | 通话 · 音频 | daemon-a | 24.1 | 14.3 | 4.0 | 35.0 | 16 |
| S3 | 通话 · 音频 | daemon-b | 24.1 | 14.7 | 4.5 | 35.3 | 16 |
| S3 | 通话 · 音频 | ui-a | 0.3 | 27.6 | 17.1 | 55.4 | 2 |
| S3 | 通话 · 音频 | ui-b | 0.3 | 27.6 | 17.1 | 55.5 | 2 |
| S3 | 通话 · 音频 | **system** | 12.7 | - | - | - | - |
| S4 | 通话 · 视频+音频 · 渲染开 | daemon-a | 82.7 | 44.2 | 28.8 | 70.1 | 22 |
| S4 | 通话 · 视频+音频 · 渲染开 | daemon-b | 95.0 | 44.3 | 28.8 | 70.2 | 22 |
| S4 | 通话 · 视频+音频 · 渲染开 | ui-a | 24.8 | 41.7 | 27.9 | 73.0 | 4 |
| S4 | 通话 · 视频+音频 · 渲染开 | ui-b | 25.1 | 41.6 | 27.7 | 72.8 | 4 |
| S4 | 通话 · 视频+音频 · 渲染开 | **system** | 21.8 | - | - | - | - |
| S4-off | 通话 · 视频+音频 · 渲染关 | daemon-a | 117.7 | 47.1 | 34.9 | 70.0 | 22 |
| S4-off | 通话 · 视频+音频 · 渲染关 | daemon-b | 120.7 | 47.3 | 35.1 | 70.0 | 22 |
| S4-off | 通话 · 视频+音频 · 渲染关 | ui-a | 0.3 | 27.7 | 17.3 | 55.7 | 2 |
| S4-off | 通话 · 视频+音频 · 渲染关 | ui-b | 0.3 | 27.7 | 17.2 | 55.5 | 2 |
| S4-off | 通话 · 视频+音频 · 渲染关 | **system** | 24.1 | - | - | - | - |

## 按线程 CPU（每阶段前 5）

### S0 空闲基线
- daemon-a: webrtc_engine_n 0.1%, webrtc_engine_w 0.1%
- daemon-b: webrtc_engine_n 0.1%, webrtc_engine_w 0.1%
- ui-a: qt_console 0.2%
- ui-b: qt_console 0.2%
- render: remote 0 fps / local 0 fps / main remote

### S1 通话 · 仅 DataChannel
- daemon-a: webrtc_engine_n 0.1%, webrtc_engine_w 0.1%
- daemon-b: webrtc_engine_w 0.1%, webrtc_engine_n 0.1%
- ui-a: qt_console 0.3%
- ui-b: qt_console 0.3%
- render: remote 0 fps / local 0 fps / main remote

### S2 通话 · 视频 · 渲染开
- daemon-a: VideoEncoderQue 28.6%, webrtc_engine_s 7.4%, VideoDecoderQue 5.5%, IncomingVideoSt 5.0%, CaptureThread 4.6%
- daemon-b: VideoEncoderQue 35.3%, webrtc_engine_s 7.9%, VideoDecoderQue 6.3%, CaptureThread 5.2%, IncomingVideoSt 5.0%
- ui-a: qt_console 19.6%, shm-local 1.6%, shm-remote 1.5%
- ui-b: qt_console 19.0%, shm-local 1.7%, shm-remote 1.6%
- render: remote 39.473684210526315 fps / local 30.303030303030305 fps / main remote

### S2-off 通话 · 视频 · 渲染关
- daemon-a: VideoEncoderQue 45.8%, VideoDecoderQue 11.9%, webrtc_engine_s 11.8%, IncomingVideoSt 10.0%, CaptureThread 7.0%
- daemon-b: VideoEncoderQue 43.1%, webrtc_engine_s 15.2%, IncomingVideoSt 10.5%, VideoDecoderQue 10.0%, CaptureThread 9.8%
- ui-a: qt_console 0.3%
- ui-b: qt_console 0.3%
- render: remote 0 fps / local 0 fps / main remote

### S3 通话 · 音频
- daemon-a: webrtc_audio_mo 9.9%, AudioEncoderQue 8.4%, webrtc_engine_w 2.6%, webrtc_engine_n 1.5%, threaded-ml 1.2%
- daemon-b: webrtc_audio_mo 9.9%, AudioEncoderQue 8.5%, webrtc_engine_w 2.7%, webrtc_engine_n 1.5%, threaded-ml 1.2%
- ui-a: qt_console 0.3%
- ui-b: qt_console 0.3%
- render: remote 0 fps / local 0 fps / main remote

### S4 通话 · 视频+音频 · 渲染开
- daemon-a: VideoEncoderQue 29.6%, webrtc_engine_s 10.3%, VideoDecoderQue 7.9%, IncomingVideoSt 7.5%, CaptureThread 6.6%
- daemon-b: VideoEncoderQue 42.4%, webrtc_engine_s 10.3%, VideoDecoderQue 8.4%, IncomingVideoSt 7.2%, webrtc_audio_mo 6.3%
- ui-a: qt_console 21.2%, shm-remote 1.8%, shm-local 1.8%
- ui-b: qt_console 21.6%, shm-remote 1.8%, shm-local 1.7%
- render: remote 46.875 fps / local 29.680365296803654 fps / main remote

### S4-off 通话 · 视频+音频 · 渲染关
- daemon-a: VideoEncoderQue 43.8%, webrtc_engine_s 16.0%, VideoDecoderQue 12.5%, IncomingVideoSt 11.0%, CaptureThread 10.1%
- daemon-b: VideoEncoderQue 46.8%, webrtc_engine_s 18.6%, IncomingVideoSt 12.4%, CaptureThread 10.0%, VideoDecoderQue 9.0%
- ui-a: qt_console 0.3%
- ui-b: qt_console 0.3%
- render: remote 0 fps / local 0 fps / main remote

## /dev/shm

- S2: 4 段 128.0 MB
- S2-off: 4 段 128.0 MB
- S4: 4 段 128.0 MB
- S4-off: 4 段 128.0 MB
