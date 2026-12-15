#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""板卡智能语音对话机器人（唤醒词 + ASR + 云端 LLM + 流式 TTS）。

状态机：
  STANDBY  --唤醒词-->  ACTIVE（聆听/问答，可多轮）
  ACTIVE   --60s 无有效交互--> STANDBY（保留会话上下文，唤醒后继续）

运行（板卡）：
  python3 voice_chat.py --llm-env /path/to/.env
测试可用 --llm-mock 文本 --idle-seconds 5 --context-limit 300。
"""

import argparse
import json
import os
import queue
import signal
import socket
import subprocess
import sys
import threading
import time

import numpy as np

DIR = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, DIR)

from asr.asr_client import AsrClient, AsrError  # noqa: E402
from asr.asr_sensevoice import SenseVoiceAsr  # noqa: E402  (本地回退用)
from asr.audio_utils import EnergyVadSegmenter  # noqa: E402
from llm.llm_client import (LlmClient, LlmError, split_sentences,
                            messages_tokens, estimate_tokens)  # noqa: E402
from tts.tts_engine import create_tts  # noqa: E402
from tts.tts_play import save_wav, speak_stream  # noqa: E402
from wake.wake_word import WakeWordDetector  # noqa: E402

SYSTEM_PROMPT = ("你是一个陪护机器人助手。请用简短、自然的中文口语回答，"
                 "每次回复尽量不超过三句话；不要编造没有的信息。")


def log(*args):
    print("[VC]", *args, flush=True)


def load_json(path):
    with open(path, "r", encoding="utf-8") as f:
        return json.load(f)


def make_beep(path, rate=16000):
    if os.path.exists(path):
        return
    n = int(rate * 0.16)
    t = np.arange(n) / float(rate)
    x = 0.5 * (np.sin(2 * np.pi * 880 * t) +
               0.6 * np.sin(2 * np.pi * 1320 * t))
    fade = int(rate * 0.01)
    if fade > 0:
        x[:fade] *= np.linspace(0, 1, fade)
        x[-fade:] *= np.linspace(1, 0, fade)
    save_wav(path, x.astype(np.float32) * 0.6, rate)


class VoiceChat:
    def __init__(self, args):
        self.args = args
        cfg = load_json(args.config)
        self.cfg = cfg
        self.source = args.source or cfg.get(
            "source", "alsa_input.platform-nau8822-sound.stereo-fallback")
        tts_cfg = cfg.get("tts", {})
        self.sink = args.sink or tts_cfg.get("sink")
        self.sample_rate = 16000
        self.frame = 320  # 20ms

        self.asr = self._make_asr(args, cfg)
        self.tts = create_tts(cfg)
        self.det = WakeWordDetector(args.model_dir, args.keywords,
                                    score=args.kws_score,
                                    threshold=args.kws_threshold)
        self.cloud = None
        self.local = None
        self.backend = "none"
        self.local_load_s = -1.0
        self.last_ttft = -1.0
        self.last_tok_s = -1.0
        self.last_asr_ms = -1.0
        self.last_first_sentence_s = -1.0
        self.last_voice_end_to_audio_s = -1.0
        self.backend_used = ""
        if args.llm_mock:
            self.cloud = LlmClient(args.llm_env, timeout=args.llm_timeout,
                                   mock_reply=args.llm_mock)
            self.backend = "cloud"
        else:
            try:
                self.cloud = LlmClient(args.llm_env,
                                       timeout=args.llm_timeout)
            except LlmError as e:
                log("cloud llm unavailable", e)
            want_local = args.backend in ("auto", "local")
            if want_local:
                try:
                    from llm.local_llm_client import LocalLlmClient
                    self.local = LocalLlmClient(
                        args.rkllm_helper, args.local_model,
                        max_context=args.local_max_context,
                        max_new=args.local_max_new)
                    self.local_load_s = self.local.load_s
                    self.backend = "local"
                    log("local llm ready, load %.2fs" % self.local_load_s)
                except Exception as e:  # noqa: BLE001
                    log("local llm unavailable", e)
            if self.backend != "local":
                self.backend = "cloud"
            if self.cloud is None and self.local is None:
                raise LlmError("no llm backend available")
        # 本地上下文窗口 2048：compact 阈值/保留轮次跟随本地模型收紧。
        self.context_limit = int(args.context_limit)
        self.keep_turns = int(args.keep_turns)
        if self.backend == "local" and self.local is not None:
            self.context_limit = min(self.context_limit,
                                     int(args.local_max_context))
            self.keep_turns = min(self.keep_turns, 4)
        self.vad = EnergyVadSegmenter(rms_threshold=args.rms)
        self._reset_vad = False

        self.state = "STANDBY"
        self.turn_active = False
        self.tts_active = False
        self.turn_stop = threading.Event()
        self.lock = threading.Lock()
        self.last_activity = time.time()
        self.wake_count = 0
        self.last_asr = ""
        self.last_reply = ""
        self.last_error = ""
        self.last_tts_first = -1.0
        self.compacted_at = 0.0
        self.session = self._load_session()
        self.session.setdefault("transcript", [])
        self.running = True
        self.paused_reason = ""
        self.mem_available_kb = 0
        self.self_rss_kb = 0
        self.helper_rss_kb = 0
        self.llm_unloaded = False
        self.control_path = args.control_socket
        self._server = None

        self.beep = "/tmp/wake_beep.wav"
        make_beep(self.beep)
        self.state_path = args.state_file
        self._write_state()

    def _make_asr(self, args, cfg):
        """优先用共享 ASR 服务；服务起不来时按需回退本地加载。"""
        extra = ["--language", args.language] if args.language else []
        try:
            client = AsrClient(
                socket_path=args.asr_socket,
                config=args.config,
                autostart=not args.no_asr_autostart,
                timeout=args.asr_timeout,
                extra_args=extra)
            client.ensure()
            log("asr service ready", args.asr_socket)
            return client
        except Exception as e:  # noqa: BLE001
            log("asr service unavailable:", e)
            if args.no_asr_local_fallback:
                raise
            log("fallback: load local SenseVoice")
            return SenseVoiceAsr(
                encoder_path=cfg["encoder"],
                embedding_path=cfg["embedding"],
                bpe_path=cfg["bpe"],
                cmvn_path=cfg.get("cmvn"),
                language=args.language or cfg.get("language", "zh"),
                use_itn=cfg.get("use_itn", True),
                trim=True)

    # ------------------------------------------------------------- session
    def _session_path(self):
        os.makedirs(self.args.session_dir, exist_ok=True)
        return os.path.join(self.args.session_dir, "current.json")

    def _load_session(self):
        path = self._session_path()
        if os.path.exists(path):
            try:
                s = load_json(path)
                log("session resumed", s.get("id"),
                    "messages", len(s.get("messages", [])))
                return s
            except Exception:  # noqa: BLE001
                pass
        return {
            "id": time.strftime("%Y%m%d-%H%M%S"),
            "created_at": time.time(),
            "updated_at": time.time(),
            "summary": "",
            "messages": [{"role": "system", "content": SYSTEM_PROMPT}],
            "turn_count": 0,
            "compacted_at": 0.0,
        }

    def _save_session(self):
        self.session["updated_at"] = time.time()
        path = self._session_path()
        tmp = path + ".tmp"
        with open(tmp, "w", encoding="utf-8") as f:
            json.dump(self.session, f, ensure_ascii=False, indent=1)
        os.replace(tmp, path)

    # ------------------------------------------------------------- state
    def _write_state(self):
        if not self.state_path:
            return
        with self.lock:
            data = {
                "state": self.state,
                "session_id": self.session.get("id"),
                "turn_count": self.session.get("turn_count", 0),
                "messages_count": len(self.session.get("messages", [])),
                "transcript_count": len(self.session.get("transcript", [])),
                "summary_len": len(self.session.get("summary", "")),
                "compacted_at": self.compacted_at,
                "wake_count": self.wake_count,
                "tts_active": self.tts_active,
                "tts_first_s": self.last_tts_first,
                "last_asr": self.last_asr,
                "last_reply": self.last_reply,
                "last_error": self.last_error,
                "llm_backend": self.backend,
                "backend_used": self.backend_used,
                "local_load_s": self.local_load_s,
                "ttft_s": self.last_ttft,
                "tok_s": self.last_tok_s,
                "asr_ms": self.last_asr_ms,
                "first_sentence_s": self.last_first_sentence_s,
                "voice_end_to_audio_s": self.last_voice_end_to_audio_s,
                "paused_reason": self.paused_reason,
                "mem_available_kb": self.mem_available_kb,
                "self_rss_kb": self.self_rss_kb,
                "helper_rss_kb": self.helper_rss_kb,
                "llm_unloaded": self.llm_unloaded,
                "updated_at": time.time(),
            }
        tmp = self.state_path + ".tmp"
        with open(tmp, "w", encoding="utf-8") as f:
            json.dump(data, f, ensure_ascii=False, indent=1)
        os.replace(tmp, self.state_path)

    # ------------------------------------------------------------- audio
    def _play(self, path, volume=None):
        cmd = ["paplay"]
        if self.sink:
            cmd.append("--device=" + self.sink)
        if volume:
            cmd.append("--volume=%d" % volume)
        cmd.append(path)
        subprocess.run(cmd, check=False)

    def _play_beep(self):
        self._play(self.beep, volume=45875)  # 70%

    # ------------------------------------------------------------- wake
    def _on_wake(self, keyword):
        log("WAKE", keyword)
        self.wake_count += 1
        if self.turn_active:
            self.turn_stop.set()  # 打断当前 TTS / 本轮生成
        self.state = "ACTIVE"
        self.last_activity = time.time()
        self.vad = EnergyVadSegmenter(rms_threshold=self.args.rms)
        self._play_beep()
        self._write_state()

    # ------------------------------------------------------------- turn
    def _tts_sink_loop(self, q, stop_event, segment_end):
        first_abs = None
        while True:
            item = q.get()
            if item is None:
                break
            if stop_event.is_set():
                break
            t_speak = time.time()
            st = speak_stream(self.tts, item, voice=self.args.voice,
                              speed=self.args.speed, sink=self.sink,
                              stop_event=stop_event)
            if st["first_s"] >= 0:
                self.last_tts_first = st["first_s"]
                if first_abs is None:
                    first_abs = t_speak + st["first_s"]
                    self.last_voice_end_to_audio_s = max(
                        0.0, first_abs - segment_end)
                self._write_state()
            if stop_event.is_set():
                break

    def _start_turn(self, audio):
        with self.lock:
            if self.turn_active:
                return
            self.turn_active = True
            self.turn_stop = threading.Event()
        th = threading.Thread(target=self._run_turn,
                              args=(audio, time.time()), daemon=True)
        th.start()

    def _run_turn(self, audio, segment_end):
        stop = self.turn_stop
        try:
            t_asr0 = time.time()
            try:
                text = self.asr.infer(audio).strip()
            except AsrError as e:
                self.last_error = "asr: %s" % e
                log("ASR error", e)
                return
            self.last_asr_ms = (time.time() - t_asr0) * 1000.0
            if not text:
                log("ASR empty, seg_samples", len(audio))
                return
            self.last_asr = text
            self.session["transcript"].append(
                {"role": "user", "text": text, "ts": time.time()})
            log("ASR", text)
            self._write_state()
            self.session["messages"].append({"role": "user", "content": text})
            messages = list(self.session["messages"])

            q = queue.Queue()
            tts_th = threading.Thread(target=self._tts_sink_loop,
                                      args=(q, stop, segment_end), daemon=True)
            tts_th.start()
            self.tts_active = True
            self._write_state()  # 让测试/监控能看到播放状态
            full = []
            buf = ""
            used = ""
            try:
                candidates = []
                if self.backend == "local" and self.local is not None:
                    candidates.append(("local", self.local))
                if self.cloud is not None:
                    candidates.append(("cloud", self.cloud))
                for name, client in candidates:
                    full = []
                    buf = ""
                    t_start = time.time()
                    first_at = None
                    first_sent_at = None
                    try:
                        for delta, _usage in client.stream_chat(
                                messages,
                                temperature=self.args.temperature):
                            if stop.is_set():
                                break
                            if not delta:
                                continue
                            if first_at is None:
                                first_at = time.time()
                            full.append(delta)
                            buf += delta
                            sents, buf = split_sentences(buf)
                            for s in sents:
                                if first_sent_at is None:
                                    first_sent_at = time.time()
                                q.put(s)
                        if buf.strip() and not stop.is_set():
                            q.put(buf.strip())
                        used = name
                        if first_sent_at is not None:
                            self.last_first_sentence_s = first_sent_at - t_start
                        if first_at is not None:
                            self.last_ttft = first_at - t_start
                            self.last_tok_s = (
                                estimate_tokens("".join(full)) /
                                max(0.01, time.time() - first_at))
                        break
                    except LlmError as e:
                        self.last_error = str(e)
                        log("LLM", name, "error", e)
                        if full:
                            # 已经说了一部分，不再换后端重说一遍。
                            used = name
                            q.put("网络或模型暂时不可用，请稍后再试。")
                            break
                        continue
                if not used:
                    self.last_reply = "网络不太好，请稍后再试。"
                    q.put(self.last_reply)
                self.backend_used = used
            finally:
                q.put(None)
                tts_th.join()
                self.tts_active = False

            reply = "".join(full).strip()
            if reply:
                self.last_reply = reply
                self.session["messages"].append(
                    {"role": "assistant", "content": reply})
                self.session["transcript"].append(
                    {"role": "assistant", "text": reply, "ts": time.time()})
            self.session["turn_count"] += 1
            self._save_session()
            self._maybe_compact()
            self.last_activity = time.time()
            log("REPLY", reply[:80])
        finally:
            with self.lock:
                self.turn_active = False
            self._reset_vad = True
            self._write_state()

    # ---------------------------------------------------------- compact
    def _chat_once(self, messages):
        if self.backend == "local" and self.local is not None:
            try:
                return self.local.chat(messages, temperature=0.2), "local"
            except LlmError as e:  # noqa: BLE001
                log("compact local error", e)
        if self.cloud is not None:
            return (self.cloud.chat(messages, temperature=0.2), "cloud")
        raise LlmError("no llm backend")

    def _maybe_compact(self, force=False):
        limit = int(self.context_limit)
        if limit <= 0:
            return
        # 用"本轮之后的完整上下文"估算；不能用本轮请求前的 prompt_tokens，
        # 否则要等下一轮才会触发压缩。
        usage_totals = [0]
        if self.local is not None:
            usage_totals.append(
                (self.local.last_usage or {}).get("total_tokens", 0))
        if self.cloud is not None:
            usage_totals.append(
                (self.cloud.last_usage or {}).get("total_tokens", 0))
        used = max(messages_tokens(self.session["messages"]),
                   max(usage_totals))
        ratio = 0.6 if self.backend == "local" else 0.7
        if not force and used < int(limit * ratio):
            return
        msgs = self.session["messages"]
        keep = max(1, int(self.keep_turns)) * 2
        old = msgs[1:-keep] if len(msgs) > keep + 1 else []
        if not old:
            return
        dialog = "\n".join("%s: %s" % (m["role"], m["content"]) for m in old)
        prompt = [
            {"role": "system",
             "content": "请把下面的对话压缩成一段中文摘要，保留用户信息、"
                        "偏好和未完成事项，不要编造。"},
            {"role": "user", "content": dialog[:6000]},
        ]
        try:
            summary, _ = self._chat_once(prompt)
        except LlmError as e:
            self.last_error = "compact: %s" % e
            log("compact failed", e)
            return
        if not summary:
            return
        tail = msgs[-keep:] if keep > 0 else []
        system = SYSTEM_PROMPT + "\n\n之前对话摘要：" + summary
        self.session["messages"] = (
            [{"role": "system", "content": system}] + tail)
        self.session["summary"] = summary
        self.session["compacted_at"] = time.time()
        self.compacted_at = self.session["compacted_at"]
        self._save_session()
        log("compacted, summary chars", len(summary))

    # ---------------------------------------------------------- control
    def _start_control(self):
        try:
            if os.path.exists(self.control_path):
                os.unlink(self.control_path)
            srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            srv.bind(self.control_path)
            srv.listen(4)
            srv.settimeout(0.5)
            self._server = srv
            threading.Thread(target=self._control_loop, daemon=True).start()
            log("control socket", self.control_path)
        except Exception as e:  # noqa: BLE001
            log("control socket failed", e)

    def _control_loop(self):
        while self.running:
            try:
                conn, _ = self._server.accept()
            except socket.timeout:
                continue
            except OSError:
                break
            threading.Thread(target=self._handle_control, args=(conn,),
                             daemon=True).start()

    def _handle_control(self, conn):
        f = conn.makefile("rwb")
        try:
            for raw in f:
                line = raw.decode("utf-8", "replace").strip()
                if not line:
                    continue
                try:
                    req = json.loads(line)
                except ValueError:
                    reply = {"ok": False, "error": "bad json"}
                else:
                    reply = self._dispatch_control(req)
                f.write((json.dumps(reply, ensure_ascii=False) + "\n")
                        .encode("utf-8"))
                f.flush()
        except Exception:  # noqa: BLE001
            pass
        finally:
            try:
                conn.close()
            except Exception:  # noqa: BLE001
                pass

    def _dispatch_control(self, req):
        cmd = req.get("cmd", "")
        if cmd == "status":
            return {
                "ok": True, "state": self.state,
                "session_id": self.session.get("id"),
                "turn_count": self.session.get("turn_count", 0),
                "transcript_count": len(self.session.get("transcript", [])),
                "llm_backend": self.backend,
                "backend_used": self.backend_used,
                "paused_reason": self.paused_reason,
                "mem_available_kb": self.mem_available_kb,
                "llm_unloaded": self.llm_unloaded,
                "last_asr": self.last_asr,
                "last_reply": self.last_reply,
            }
        if cmd == "history":
            return {"ok": True, "session_id": self.session.get("id"),
                    "turns": self.session.get("transcript", [])}
        if cmd == "pause":
            self.paused_reason = req.get("reason", "")
            self.state = "PAUSED"
            self.turn_stop.set()
            self.vad = EnergyVadSegmenter(rms_threshold=self.args.rms)
            self._save_session()
            self._write_state()
            log("PAUSE", self.paused_reason)
            return {"ok": True, "state": self.state}
        if cmd == "resume":
            if self.state == "PAUSED":
                self.state = "STANDBY"
                self.paused_reason = ""
                self.last_activity = time.time()
                self.vad = EnergyVadSegmenter(rms_threshold=self.args.rms)
                self._write_state()
                log("RESUME")
            return {"ok": True, "state": self.state}
        if cmd == "stop":
            self.running = False
            self._save_session()
            self._write_state()
            return {"ok": True}
        if cmd == "reset":
            self._new_session()
            return {"ok": True, "session_id": self.session.get("id")}
        if cmd == "compact":
            threading.Thread(target=self._maybe_compact,
                             kwargs={"force": True}, daemon=True).start()
            return {"ok": True, "accepted": True}
        return {"ok": False, "error": "unknown cmd"}

    def _new_session(self):
        self.session = {
            "id": time.strftime("%Y%m%d-%H%M%S"),
            "created_at": time.time(),
            "updated_at": time.time(),
            "summary": "",
            "messages": [{"role": "system", "content": SYSTEM_PROMPT}],
            "turn_count": 0,
            "compacted_at": 0.0,
            "transcript": [],
        }
        self.compacted_at = 0.0
        self._save_session()
        self._write_state()
        log("new session", self.session["id"])

    # ---------------------------------------------------------- memory
    @staticmethod
    def _read_meminfo(key):
        try:
            for line in open("/proc/meminfo"):
                if line.startswith(key + ":"):
                    return int(line.split()[1])
        except Exception:  # noqa: BLE001
            pass
        return 0

    @staticmethod
    def _read_rss(pid):
        try:
            for line in open("/proc/%d/status" % pid):
                if line.startswith("VmRSS:"):
                    return int(line.split()[1])
        except Exception:  # noqa: BLE001
            pass
        return 0

    @staticmethod
    def _set_oom(pid):
        try:
            with open("/proc/%d/oom_score_adj" % pid, "w") as f:
                f.write("500")
        except Exception:  # noqa: BLE001
            pass

    def _monitor_loop(self):
        while self.running:
            self.mem_available_kb = self._read_meminfo("MemAvailable")
            self.self_rss_kb = self._read_rss(os.getpid())
            helper_pid = (self.local.proc.pid
                          if self.local is not None and self.local.proc
                          else 0)
            self.helper_rss_kb = self._read_rss(helper_pid) if helper_pid else 0
            if (self.local is not None and not self.llm_unloaded and
                    not self.turn_active and
                    self.mem_available_kb < self.args.mem_unload_kb):
                log("low memory: unload local llm")
                self.local.close()
                self.local = None
                self.llm_unloaded = True
            if (self.state == "PAUSED" and
                    self.mem_available_kb < self.args.mem_stop_kb):
                log("critical memory: stop voice_chat")
                self.running = False
            if (self.llm_unloaded and self.backend == "local" and
                    self.state != "PAUSED" and
                    self.mem_available_kb > self.args.mem_recover_kb):
                try:
                    from llm.local_llm_client import LocalLlmClient
                    self.local = LocalLlmClient(
                        self.args.rkllm_helper, self.args.local_model,
                        max_context=self.args.local_max_context,
                        max_new=self.args.local_max_new)
                    self.llm_unloaded = False
                    self._set_oom(self.local.proc.pid)
                    log("memory recovered: reload local llm")
                except Exception as e:  # noqa: BLE001
                    log("reload local llm failed", e)
            self._write_state()
            time.sleep(5)

    # ------------------------------------------------------------- main
    def run(self):
        env = os.environ.copy()
        env.setdefault("XDG_RUNTIME_DIR", "/run/user/1000")
        cmd = ["parec", "--device=" + self.source, "--rate=16000",
               "--channels=1", "--format=s16le", "--no-remap"]
        self._set_oom(os.getpid())
        if self.local is not None and self.local.proc is not None:
            self._set_oom(self.local.proc.pid)
        self._start_control()
        threading.Thread(target=self._monitor_loop, daemon=True).start()
        proc = None

        def stop(_sig, _frm):
            self.running = False

        signal.signal(signal.SIGINT, stop)
        signal.signal(signal.SIGTERM, stop)
        log("listening", self.source, "state", self.state)

        try:
            while self.running:
                if self.state == "PAUSED":
                    if proc is not None:
                        proc.terminate()
                        try:
                            proc.wait(timeout=1)
                        except Exception:  # noqa: BLE001
                            proc.kill()
                        proc = None
                    time.sleep(0.1)
                    continue
                if proc is None:
                    proc = subprocess.Popen(cmd, stdout=subprocess.PIPE,
                                            env=env)
                # 100ms 一块：与已验证的 KWS 实时读取节奏一致；
                # VAD 再切成 20ms 帧。
                data = proc.stdout.read(self.frame * 2 * 5)
                if not data:
                    if proc.poll() is not None:
                        proc = None
                        continue
                    break
                samples = np.frombuffer(data, dtype=np.int16)
                kw = self.det.feed(samples)
                if kw:
                    self._on_wake(kw)
                if self.state == "ACTIVE" and not self.turn_active:
                    if self._reset_vad:
                        self.vad = EnergyVadSegmenter(
                            rms_threshold=self.args.rms)
                        self._reset_vad = False
                    for i in range(0, len(samples) - self.frame + 1,
                                   self.frame):
                        seg = self.vad.push(samples[i:i + self.frame])
                        if seg is not None:
                            log("VAD seg samples", len(seg))
                            self._start_turn(seg)
                            break
                if (self.state == "ACTIVE" and not self.turn_active and
                        time.time() - self.last_activity >
                        float(self.args.idle_seconds)):
                    self.state = "STANDBY"
                    self.vad = EnergyVadSegmenter(rms_threshold=self.args.rms)
                    self._save_session()
                    log("idle -> STANDBY (session kept)")
                    self._write_state()
        finally:
            if proc is not None:
                proc.terminate()
                try:
                    proc.wait(timeout=2)
                except Exception:  # noqa: BLE001
                    proc.kill()
            if self._server is not None:
                try:
                    self._server.close()
                except Exception:  # noqa: BLE001
                    pass
            self._save_session()
            self._write_state()
            if self.local is not None:
                self.local.close()
            if self.asr is not None:
                self.asr.close()
            self.tts.close()


def control_alive(path):
    try:
        s = socket.socket(socket.AF_UNIX)
        s.settimeout(0.5)
        s.connect(path)
        s.close()
        return True
    except OSError:
        return False


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--config", default=os.path.join(DIR, "config.json"))
    ap.add_argument("--llm-env",
                    default="/home/elf/voice_assistant/llm.env")
    ap.add_argument("--model-dir", default="/home/elf/ai_demo/kws_zh")
    ap.add_argument("--keywords", default=os.path.join(DIR, "keywords_zh.txt"))
    ap.add_argument("--source", default="")
    ap.add_argument("--sink", default="")
    ap.add_argument("--language", default="")
    ap.add_argument("--voice", type=int, default=0)
    ap.add_argument("--speed", type=float, default=1.0)
    ap.add_argument("--temperature", type=float, default=0.7)
    ap.add_argument("--idle-seconds", type=float, default=60.0)
    ap.add_argument("--context-limit", type=int, default=32000)
    ap.add_argument("--keep-turns", type=int, default=6)
    ap.add_argument("--state-file", default="/tmp/voice_chat_state.json")
    ap.add_argument("--session-dir",
                    default="/home/elf/voice_assistant/sessions")
    ap.add_argument("--llm-timeout", type=float, default=30.0)
    ap.add_argument("--llm-mock", default="")
    ap.add_argument("--backend", default="auto",
                    choices=["auto", "local", "cloud"])
    ap.add_argument("--rkllm-helper", default="/home/elf/wc_app/rkllm_stream")
    ap.add_argument("--local-model",
                    default="/home/elf/models/qwen2.5-0.5b-instruct-1.2.0.rkllm")
    ap.add_argument("--local-max-context", type=int, default=1024)
    ap.add_argument("--local-max-new", type=int, default=256)
    ap.add_argument("--rms", type=float, default=0.012)
    ap.add_argument("--asr-socket", default="/tmp/asr_server.sock")
    ap.add_argument("--asr-timeout", type=float, default=60.0)
    ap.add_argument("--no-asr-autostart", action="store_true")
    ap.add_argument("--no-asr-local-fallback", action="store_true")
    ap.add_argument("--control-socket", default="/tmp/voice_chat.sock")
    ap.add_argument("--mem-unload-kb", type=int, default=409600)
    ap.add_argument("--mem-stop-kb", type=int, default=256000)
    ap.add_argument("--mem-recover-kb", type=int, default=716800)
    ap.add_argument("--kws-score", type=float, default=2.0)
    ap.add_argument("--kws-threshold", type=float, default=0.25)
    args = ap.parse_args()
    if control_alive(args.control_socket):
        print("voice_chat already running on", args.control_socket)
        return 0
    VoiceChat(args).run()
    return 0


if __name__ == "__main__":
    main()
