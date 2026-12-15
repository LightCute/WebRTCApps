# voice_assistant · 板卡语音能力

板卡（RK3588）上的语音链路：**唤醒词 → ASR → LLM → 流式 TTS**，
以及**远端音频实时字幕**。两者共用一份 SenseVoice RKNN（`asr_server.py`）。

```
唤醒词（sherpa-onnx KWS）─► 叮 ─► 本地麦克风/VAD ─┐
                                                   ├─► asr_server.py（单实例 SenseVoice RKNN）
远端音频 tap ─► 能量 VAD ──────────────────────────┘         │
                                                            ▼
                    voice_chat.py：ASR 文本 → LLM（本地 Qwen2.5-0.5B / 云端 DeepSeek）
                                 → 分句 → 流式 VITS TTS（pacat）→ 扬声器
                    remote_asr_caption.py：ASR 文本 → /tmp/wc_subtitle.sock → Qt 底部字幕
```

## 目录结构

```
voice_assistant/
├── voice_chat.py            # 【入口】语音对话机器人（Qt「助手」Tab 拉起/控制）
├── remote_asr_caption.py    # 【入口】远端音频实时字幕（Qt 启动）
├── asr_server.py            # 【入口】共享 ASR 服务（客户端按需拉起，flock 单实例）
├── run_voice_chat.sh        # 手动启动助手（板卡，读 llm.env）
├── config.json              # 模型路径 / 音源 / TTS 配置（板卡路径）
├── keywords_zh.txt          # 唤醒词（默认「你好小伴 / 小伴小伴」）
├── asr/                     # ASR 链路
│   ├── asr_sensevoice.py    #   SenseVoiceSmall RKNN 封装（fbank/LFR/CMVN/CTC 解码）
│   ├── asr_client.py        #   共享 ASR 客户端（按需拉起/重连）
│   └── audio_utils.py       #   静音裁剪 / FSMN+能量分段 / 流式 EnergyVadSegmenter
├── llm/                     # LLM 链路
│   ├── llm_client.py        #   云端 DeepSeek（stdlib SSE）+ 分句/ token 估算
│   ├── local_llm_client.py  #   本地 RKLLM helper 客户端（裸 fd 协议）
│   └── rkllm_stream.cpp     #   本地 helper 源码（板卡原生编译 → /home/elf/wc_app/rkllm_stream）
├── tts/                     # TTS 链路
│   ├── tts_engine.py        #   引擎工厂
│   ├── tts_sherpa.py        #   sherpa-onnx VITS zh-ll 封装
│   └── tts_play.py          #   流式播放（pacat --raw）/ 保存 wav
├── wake/
│   └── wake_word.py         #   唤醒词检测（sherpa-onnx KWS）
├── tools/                   # 人工工具（非产品链路）
│   ├── mic_asr_terminal.py  #   终端 ASR/TTS 演示（Pulse 录音）
│   ├── run_terminal.sh      #   启动终端演示
│   ├── record_local.py      #   录测试音频（PC/板卡）
│   ├── record_board.sh      #   板卡多段录音封装
│   └── sentences_zh.txt     #   录音文本
├── tests/                   # 测试（板卡 conda `tts` 环境运行）
│   ├── test_asr_server.py        # 共享 ASR 服务：启动/单实例/并发/拉起/空闲退出
│   ├── test_voice_chat.py        # 语音助手集成（虚拟声卡 + mock LLM）
│   ├── test_voice_chat_soak.py   # 长稳 + /proc 采样
│   ├── test_wake_word.py         # 唤醒词离线/实时
│   ├── test_tts_stream.py        # TTS 流式首音/分块
│   ├── test_asr_wav.py           # WAV 批量识别回归（manifest）
│   ├── test_pulse_recorder.py    # Pulse 录音链路回归
│   └── testdata/asr_manifest.json
└── docs/
    ├── VOICE_CHAT_2026-12-11.md  # 语音对话机器人 + 共享 ASR + Qt 集成
    ├── TTS_2026-12-01.md         # VITS TTS 接入与流式改造
    └── EVAL_2026-12-01.md        # ASR 模型评测记录
```

**板卡运行期文件**（不在仓库）：`llm.env`（权限 600，云 LLM 配置，勿打印）、`sessions/`（会话持久化）。

入口路径 `voice_chat.py` / `remote_asr_caption.py` 被 Qt 硬编码为
`/home/elf/voice_assistant/...`，请勿移动；其余模块按包导入（`asr.` / `llm.` / `tts.` / `wake.`）。

## 运行环境（板卡）

统一使用 conda 环境 **`tts`**（Python 3.10）：

```text
/home/elf/miniconda3/envs/tts/bin/python
  rknnlite / SenseVoice / sherpa-onnx / VITS / onnxruntime
  numpy / soundfile / kaldi_native_fbank / sentencepiece
```

模型：

```text
/home/elf/ai_demo/sensevoice_rknn/      # ASR（encoder.rknn / embedding.npy / am.mvn / bpe）
/home/elf/ai_demo/kws_zh/               # 唤醒词 KWS（fp32）
/home/elf/ai_demo/tts_vits_zh_ll/       # VITS zh-ll
/home/elf/models/qwen2.5-0.5b-instruct-1.2.0.rkllm   # 本地 LLM
```

## 运行方式

```bash
# 1) 板卡 Qt 控制台托管（正式方式）：「助手」Tab 开关 → Qt 启动 voice_chat.py，
#    启动时同时拉起 remote_asr_caption.py；两者共用 /tmp/asr_server.sock 的 ASR 服务。
#    通话中助手自动 pause，挂断 resume。

# 2) 手动启动助手（板卡）
/home/elf/voice_assistant/run_voice_chat.sh

# 3) 终端 ASR/TTS 演示（板卡）
cd /home/elf/voice_assistant
./tools/run_terminal.sh                 # Enter 开始/停止
./tools/run_terminal.sh --tts           # 识别后流式合成播放
./tools/run_terminal.sh --wav a.wav     # 直接识别 wav

# 4) 录测试音频
python3 tools/record_local.py --out-dir /tmp/rec      # PC
./tools/record_board.sh                                # 板卡
```

运行时接口：

| 路径 | 用途 |
|---|---|
| `/tmp/voice_chat.sock` | 助手控制接口（Qt ↔ voice_chat，JSON 行：`status/history/pause/resume/stop/reset/compact`） |
| `/tmp/asr_server.sock` | 共享 ASR 服务（二进制帧；`A1` + len + float32 PCM ↔ status + utf8） |
| `/tmp/wc_remote_audio.sock` | 引擎远端音频 tap（16k mono s16le），`remote_asr_caption.py` 读取 |
| `/tmp/wc_subtitle.sock` | 字幕输出（Qt QLocalServer，`{"text":...}` 行 JSON） |
| `/tmp/voice_chat_state.json` | 助手状态快照（自动化断言） |

## 测试

板卡上在 `voice_assistant/` 根目录运行：

```bash
PY=/home/elf/miniconda3/envs/tts/bin/python

$PY tests/test_asr_server.py             # 共享 ASR 服务（7 项）
$PY tests/test_voice_chat.py --backend mock   # 助手集成（9 项，虚拟声卡）
$PY tests/test_voice_chat_soak.py --minutes 10
$PY tests/test_wake_word.py --offline
$PY tests/test_tts_stream.py --text "你好，我是陪护机器人。"
$PY tests/test_asr_wav.py --selftest
/usr/bin/python3 tests/test_pulse_recorder.py
```

注意：`test_voice_chat.py` / soak 使用默认 `/tmp/voice_chat.sock`，与常驻助手冲突，
运行前需先停止常驻助手（或停掉板卡 App，测完重启 App）。

## 板卡部署

代码同步到 `/home/elf/voice_assistant/`（保持目录结构一致）；`rkllm_stream`
在板卡原生编译后放到 `/home/elf/wc_app/rkllm_stream`：

```bash
# 板卡上（g++ 11 / glibc 2.35；不要用 buildroot sysroot 交叉编译）
g++ -O2 -std=c++17 llm/rkllm_stream.cpp -o /home/elf/wc_app/rkllm_stream \
  -I<rkllm runtime include> -L<rkllm runtime lib> -lrkllmrt
```

服务重启：停止助手（`{"cmd":"stop"}` 到 `/tmp/voice_chat.sock`）→ 停 App →
同步文件 → 重启 App（`/home/elf/wc_app/wc_app.sh`）。入口脚本/路径未变时无需重编 Qt。

## 已知限制

- 最长约 10s/段（SenseVoice 输入上限），更长依赖 VAD 分段；
- 静音/噪声偶发极短幻觉，真实使用配合 VAD/唤醒词；
- 本地 Qwen2.5-0.5B 复杂推理弱，单轮本地失败当轮切云端；
- 字幕 ASR 与助手共用 `asr_server`，同时推理串行排队（最长等 ~1–2s）；
- 模型来源 `happyme531/SenseVoiceSmall-RKNN2`（AGPL-3.0），对外发布前确认许可证。

更多细节见 `docs/`（语音对话/共享 ASR：`docs/VOICE_CHAT_2026-12-11.md`）。
