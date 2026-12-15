# 板卡语音对话机器人（2026-12-11）

## 组成

```
唤醒词（KWS） → 叮 → 录音/VAD → SenseVoice ASR
      → 云端 DeepSeek 流式回复 → 按句切分 → VITS 流式 TTS（pacat）
      → 板卡扬声器；播放中仅"唤醒词"可打断
```

## 唤醒词

- 默认 **「你好小伴」/「小伴小伴」**（`keywords_zh.txt`，可增删）；
- 模型：`/home/elf/ai_demo/kws_zh`（sherpa-onnx KWS zipformer 中文 3.3M，**fp32**；
  int8 对合成音几乎不触发，已弃用）；
- 参数：`keywords_score=2.0`、`threshold=0.25`、2 线程；
- 唤醒成功：停当前 TTS（`stop_event`）→ 播"叮"（`/tmp/wake_beep.wav`，70% 音量）→ ACTIVE。

## 会话状态机

- `STANDBY`（只跑 KWS）→ 唤醒 → `ACTIVE`（可多轮问答）；
- ACTIVE 下 **60 秒**没有任何一轮有效交互 → 回 `STANDBY`，**会话上下文保留**；
- 再次唤醒继续同一 `session_id`；
- 会话持久化：`/home/elf/voice_assistant/sessions/current.json`（重启/reboot 可续）；
- 上下文达到上限 **70%** 时自动 compact：LLM 摘要旧对话，保留最近 **6 轮**，
  system prompt + 摘要继续同一会话；
- TTS 播放期间**不跑 ASR**，只跑 KWS（只有唤醒词能打断）。

## 云端 LLM

- 配置：板卡 `/home/elf/voice_assistant/llm.env`（`DEEPSEEK_API_KEY` / `LLM_API_URL` /
  `LLM_MODEL`，权限 600；不打印 key）；
- 流式 SSE → 按 `。！？；` 等切句 → 句子一成形就送 TTS（边想边说）；
- 网络异常：TTS 播报"网络不太好，请稍后再试。"，写 `last_error`，会话保留。

## 运行

```bash
# 板卡（常驻）
/home/elf/voice_assistant/run_voice_chat.sh
# 状态（自动化断言）
cat /tmp/voice_chat_state.json
```

`state.json` 字段：`state/session_id/turn_count/messages_count/summary_len/
compacted_at/wake_count/tts_active/tts_first_s/last_asr/last_reply/last_error`。

## 实测（2026-12-11）

- 唤醒离线：你好小伴 / 小伴小伴 均命中，负样本不误触；
- 虚拟声卡集成（mock LLM）：**9/9 通过**——唤醒→问答→TTS 首音→播放中唤醒打断→
  空闲挂起→唤醒续接（session 不变）→ compact（摘要生成）；
- 真实云端冒烟：问"请简单介绍一下你自己" → ASR 正确，DeepSeek 回复
  "你好！我是你的陪护机器人助手…"，TTS 首音 **0.86s**；
- 网络异常：连接拒绝 → `last_error` 记录且播报兜底话术，会话保留。

## 已知注意

- 虚拟声卡第一次注入有时被 Pulse 挂起吞掉（测试里会重试）；真实麦克风不存在该问题；
- 真实麦克风/扬声器的唤醒率、回声误触发仍需人工验收；
- 开机自启尚未配置（当前手动 `run_voice_chat.sh`；会话文件已支持跨 reboot 续接）。

---

## 本地 LLM（Qwen2.5-0.5B-Instruct RKLLM）2026-12-11

### 模型与兼容性
- 模型：`/home/elf/models/qwen2.5-0.5b-instruct-1.2.0.rkllm`（790MB，W8A8）；
- 板卡 RKLLM 运行时 **1.1.4** 可直接加载该 1.2.0 模型（实测 `rkllm init success`）；
- 该运行时没有 NPU 核数参数，NPU 由驱动自动调度（实测速度见下）。

### Helper
- `llm/rkllm_stream.cpp` → 板卡 `/home/elf/wc_app/rkllm_stream`（**在板卡原生编译**，
  g++ 11.4/glibc 2.35；用 buildroot sysroot 会要求 GLIBC 2.38）；
- 协议：stdin `REQ <id> <len> <max_new>` + prompt 字节；stdout `D <id> <len>`+文本、
  `E <id>`；RKLLM 库日志重定向到 /dev/null，避免污染协议/写满管道；
- 加载：约 1.2–3.8s（取决于是否首次载入 + 与 ASR/TTS 同时加载）。

### 性能（实测）
| 指标 | 数值 |
|---|---|
| 首次 token | 0.10–0.16s |
| 生成速度 | 14.8–28.6 tok/s |
| helper RSS | ~937MB |
| voice_chat（ASR+TTS）RSS | ~1.25GB |
| 合计 | ~2.2GB（3.7GB 内存有余量） |

### 策略
- `--backend auto`（默认）：本地模型存在且加载成功 → local；否则 cloud；
- 本地加载失败 → 整个进程固定 cloud（已验证状态 `llm_backend=cloud`）；
- 单轮本地失败 → 该轮切云端，下一轮继续尝试本地；
- 本地模式 compact 阈值跟随 `max_context=2048`（70%），保留最近 4 轮；云端保持原策略。

### 测试
- `tests/test_voice_chat.py --backend local`：**9/9 PASS**（唤醒、问答、TTS 首音 0.69–1.3s、
  播放中唤醒打断、空闲挂起、唤醒续接、compact）；
- `--backend mock`：9/9 PASS（已有）；
- 真实云端冒烟、网络异常兜底：已通过（见上）；
- 本地加载失败自动切云端：已验证 `llm_backend=cloud`。

### 运行
```bash
/home/elf/voice_assistant/run_voice_chat.sh   # 默认 auto → 本地优先
```

### 待办
- 30 分钟长稳与真实麦克风验收；
- 0.5B 回复质量抽样评估（已见简单问答可用，复杂推理弱）；
- 开机自启尚未配置。

---

## Qt 控制台集成（2026-12-11）

### UI
- 板卡 qt_console 新增「助手」Tab（PC 上无该脚本时不显示）：
  - 开关：启用/停用语音助手，状态记入 QSettings `assistant/enabled`，重启自动恢复；
  - 状态：待机/会话中/通话中已暂停/已退出，后端 local/cloud、轮次、可用内存、是否已卸载本地模型；
  - 全部会话 Q/A（只读滚动，来自 `history`，compact 不影响展示记录）；
  - 按钮：清空会话（reset）、立即压缩上下文（compact）。
- 通话联动：来电/接通（`signal_client.incoming_call`、`peer_connection.state=connected`）
  自动 `pause`（reason=call），挂断/失败/`call_ended` 自动 `resume`；
  通话中开关禁用（不允许手动启动），通话结束恢复通话前状态。

### 控制接口（voice_chat 侧）
- `/tmp/voice_chat.sock` JSON 行协议：`status / history / pause / resume / stop / reset / compact`；
- 单实例：socket 已存在且可连接时，第二个进程直接退出；
- `state.json` 增加 `transcript_count/paused_reason/mem_available_kb/self_rss_kb/helper_rss_kb/llm_unloaded`；
- 会话文件增加 `transcript`（全量 Q/A，compact 不改），重启/reboot 继续。

### 内存保护
- 监控 `MemAvailable` 每 5s：
  - <400MB 且非通话 → 卸载本地 LLM helper（省 ~0.94GB）；
  - 通话 PAUSED 且 <250MB → 退出 voice_chat（Qt 显示已退出，通话结束按设置重启）；
  - 恢复 >700MB 且非 PAUSED → 重新加载本地 LLM；
- 助手及 helper `oom_score_adj=500`，OOM 时优先被杀，保护 WebRTC 引擎/Qt。

### 实测（480p 视频+音频）
- 通话基线：board engine ~13–17MB、Qt ~141–150MB；PC engine ~32MB、Qt ~117MB；
- A 方案（助手常驻暂停 + 通话）：voice_chat 1.17GB + helper 898MB，**MemAvailable 最低 851MB**，无 OOM；
- Qt 联动验证：通话中 `assistant.state=PAUSED`、voice_chat PAUSED(call)；挂断后恢复 STANDBY。

### 已知限制
- 通话中只暂停、不卸载模型（用户选择 A）；低内存时按上面的阈值降级。
- 共享 ASR 服务见下节：字幕与助手可同时运行。

---

## 共享 ASR 服务（2026-12-11 晚）

字幕（`remote_asr_caption.py`）与语音助手（`voice_chat.py`）原先各自加载一份
SenseVoice RKNN（各 ~1GB），只能互斥。现在抽出独立服务，两边共用：

```
remote_asr_caption.py ──┐  float32 PCM 段（16k，≤9.5s）
（远端音频 tap → 字幕）  ├──► /tmp/asr_server.sock ──► asr_server.py（单实例 SenseVoice）
voice_chat.py ──────────┘  ◄── text utf8 ────────────  推理全局锁串行
```

- 新文件：`asr_server.py`（服务）、`asr_client.py`（客户端）。
- 协议：请求 `A1` + `<u32 len>` + float32le PCM；应答 `<u32 status>` +
  `<u32 len>` + utf8（0=ok，1=无语音，2=错误）。
- 客户端按需拉起服务（`Popen ... start_new_session`），连不上自动重连；
  服务 `flock` 单实例、**加载完模型才 bind**（能连上=已就绪）、无客户端空闲 30s 退出。
- `voice_chat` 启动时若服务不可用，默认回退本地加载 SenseVoice
  （`--no-asr-local-fallback` 可关闭）；`--asr-socket/--asr-timeout/
  --no-asr-autostart` 可调。
- 助手 + 字幕可同时开启；Qt 不再在启用助手时杀掉字幕进程。

### 实测（板卡，助手本地模型 + 字幕同开）

| 进程 | RSS |
|---|---|
| `asr_server.py` | ~995MB |
| `voice_chat.py`（不含 ASR 模型） | ~229MB（原 1193MB） |
| `remote_asr_caption.py` | ~21MB |
| rkllm helper | ~920MB |
| MemAvailable | ~780–870MB（与改造前只开助手基本持平） |

- `tests/test_asr_server.py`：7/7 PASS（启动/单实例/并发/自动拉起/空闲退出/字幕 wav）。
- `tests/test_voice_chat.py --backend mock`：9/9 PASS（经共享服务）。
- 真实通话 E2E：PC 语音 → 板卡远端音频 tap → 共享 ASR → Qt 字幕
  `subtitle "asr" "今天天气怎么样？"`；通话中助手自动 PAUSED、挂断恢复 STANDBY。
