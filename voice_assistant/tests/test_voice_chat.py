#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""语音对话机器人集成测试（虚拟声卡 + mock LLM，确定性、不依赖云端）。

覆盖：唤醒→叮→提问→ASR→LLM→TTS、播放中唤醒打断、60s(测试 6s)挂起、
唤醒续接同一会话、上下文 compact。

运行（板卡）：
  python3 tests/test_voice_chat.py
"""

import json
import os
import shutil
import subprocess
import sys
import time

DIR = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(DIR)
sys.path.insert(0, ROOT)

SINK = "vc_null"
SOURCE = "vc_mic"
STATE = "/tmp/vc_state.json"
SESSIONS = "/tmp/vc_sessions"
MOCK_REPLY = ("这是测试回复。今天天气不错，适合出去散步，记得穿一件外套。"
              "如果你愿意，我们可以在客厅里聊一会儿，或者听一段轻音乐。")

results = []


def check(name, ok, detail=""):
    results.append((name, ok))
    print(("PASS " if ok else "FAIL ") + name +
          ((" | " + detail) if detail else ""), flush=True)


def sh(cmd, **kw):
    return subprocess.run(cmd, check=False, capture_output=True, text=True,
                          **kw)


def pulse_setup():
    env = os.environ.copy()
    env.setdefault("XDG_RUNTIME_DIR", "/run/user/1000")
    sh(["pactl", "load-module", "module-null-sink", "sink_name=" + SINK],
       env=env)
    sh(["pactl", "load-module", "module-remap-source",
        "master=%s.monitor" % SINK, "source_name=" + SOURCE], env=env)
    sh(["pactl", "set-sink-volume", SINK, "150%"], env=env)
    return env


def pulse_cleanup(env):
    out = sh(["pactl", "list", "short", "modules"], env=env).stdout
    lines = out.splitlines()
    for line in lines:
        if "remap-source" in line:
            sh(["pactl", "unload-module", line.split()[0]], env=env)
    for line in lines:
        if "null-sink" in line:
            sh(["pactl", "unload-module", line.split()[0]], env=env)


def tts_wav(text, path):
    import json as _json
    from tts.tts_engine import create_tts
    from tts.tts_play import save_wav
    cfg = _json.load(open(os.path.join(ROOT, "config.json")))
    tts = create_tts(cfg)
    samples, sr = tts.synthesize(text, voice=0, speed=1.0)
    save_wav(path, samples, sr)
    tts.close()


def read_state():
    try:
        with open(STATE, "r", encoding="utf-8") as f:
            return json.load(f)
    except Exception:  # noqa: BLE001
        return None


def wait_state(pred, timeout=15.0, label=""):
    end = time.time() + timeout
    last = None
    while time.time() < end:
        last = read_state()
        if last and pred(last):
            return last
        time.sleep(0.2)
    print("TIMEOUT", label, last, flush=True)
    return last


def inject(env, wav):
    sh(["paplay", "--device=" + SINK, wav], env=env)


def main():
    import argparse
    ap = argparse.ArgumentParser()
    ap.add_argument("--backend", default="mock",
                    choices=["mock", "local", "cloud"])
    opts = ap.parse_args()
    env = pulse_setup()
    try:
        shutil.rmtree(SESSIONS, ignore_errors=True)
        for p in (STATE, "/tmp/vc_q1.wav", "/tmp/vc_q2.wav", "/tmp/vc_wake.wav"):
            try:
                os.unlink(p)
            except OSError:
                pass
        tts_wav("你好小伴", "/tmp/vc_wake.wav")
        tts_wav("今天天气怎么样？", "/tmp/vc_q1.wav")
        tts_wav("给我讲一个好听的小故事吧。", "/tmp/vc_q2.wav")

        args = [
            sys.executable, os.path.join(ROOT, "voice_chat.py"),
            "--idle-seconds", "8",
            "--context-limit", "120",
            "--keep-turns", "1",
            "--state-file", STATE,
            "--session-dir", SESSIONS,
            "--source", SOURCE,
        ]
        if opts.backend == "mock":
            args[2:2] = ["--llm-mock", MOCK_REPLY]
        else:
            args[2:2] = ["--backend", opts.backend]
        proc = subprocess.Popen(args, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, text=True,
                                env=env)
        try:
            st = wait_state(lambda s: s.get("state") == "STANDBY", 25,
                            "startup")
            if not st:
                check("启动", False)
                return
            check("启动待机", True, "session=%s" % st.get("session_id"))
            sid = st["session_id"]
            time.sleep(2.0)  # 等 parec 稳定

            inject(env, "/tmp/vc_wake.wav")
            st = wait_state(lambda s: s.get("state") == "ACTIVE" and
                            s.get("wake_count", 0) >= 1, 10, "wake")
            if not (st and st.get("wake_count", 0) >= 1):
                inject(env, "/tmp/vc_wake.wav")  # 再注入一次，防漏检
                st = wait_state(lambda s: s.get("state") == "ACTIVE" and
                                s.get("wake_count", 0) >= 1, 10, "wake2")
            check("唤醒进入会话", bool(st and st.get("wake_count") >= 1),
                  str(st and st.get("wake_count")))

            inject(env, "/tmp/vc_q1.wav")
            st = wait_state(lambda s: s.get("turn_count", 0) >= 1 and
                            bool(s.get("last_reply")), 25, "qa1")
            check("一轮问答",
                  bool(st and st.get("turn_count", 0) >= 1),
                  str(st and {k: st.get(k) for k in
                              ("last_asr", "last_reply")}))
            st = wait_state(lambda s: not s.get("tts_active"), 15, "tts1")
            check("TTS 首音", bool(st and st.get("tts_first_s", -1) >= 0),
                  str(st and st.get("tts_first_s")))

            # 播放中唤醒打断：先提问，等 TTS 起来再注入唤醒词
            inject(env, "/tmp/vc_q2.wav")
            st = wait_state(lambda s: s.get("tts_active") is True, 20,
                            "tts-start")
            check("TTS 播放中", bool(st and st.get("tts_active")))
            inject(env, "/tmp/vc_wake.wav")
            st = wait_state(lambda s: s.get("wake_count", 0) >= 2 and
                            not s.get("tts_active"), 15, "barge-in")
            if not (st and st.get("wake_count", 0) >= 2):
                inject(env, "/tmp/vc_wake.wav")
                st = wait_state(lambda s: s.get("wake_count", 0) >= 2 and
                                not s.get("tts_active"), 15, "barge-in2")
            check("唤醒打断播放", bool(st and st.get("wake_count", 0) >= 2),
                  str(st and st.get("wake_count")))

            # 空闲挂起
            st = wait_state(lambda s: s.get("state") == "STANDBY", 20,
                            "idle")
            check("空闲挂起", bool(st and st.get("state") == "STANDBY"))
            before = st["messages_count"] if st else 0

            inject(env, "/tmp/vc_wake.wav")
            st = wait_state(lambda s: s.get("state") == "ACTIVE", 10,
                            "rewake")
            check("挂起后唤醒续接",
                  bool(st and st.get("session_id") == sid and
                       st.get("messages_count", 0) >= before),
                  "sid=%s msgs=%s->%s" % (
                      st and st.get("session_id"), before,
                      st and st.get("messages_count")))

            # 继续问答以触发 compact（mock 回复较长 + 小阈值）
            inject(env, "/tmp/vc_q1.wav")
            wait_state(lambda s: s.get("turn_count", 0) >= 2, 25, "qa2")
            st = wait_state(lambda s: (s.get("compacted_at") or 0) > 0, 15,
                            "compact")
            check("上下文 compact",
                  bool(st and (st.get("compacted_at") or 0) > 0 and
                       (st.get("summary_len") or 0) > 0 and
                       st.get("session_id") == sid),
                  str(st and {k: st.get(k) for k in
                              ("compacted_at", "summary_len", "session_id")}))
        finally:
            proc.terminate()
            try:
                out, _ = proc.communicate(timeout=8)
            except Exception:  # noqa: BLE001
                proc.kill()
                out = ""
            if results and not all(ok for _, ok in results):
                print("---- voice_chat log tail ----")
                print("\n".join(out.splitlines()[-40:]))
    finally:
        pulse_cleanup(env)

    passed = sum(1 for _, ok in results if ok)
    print("\n== 结果: %d/%d PASS" % (passed, len(results)))
    return 0 if passed == len(results) else 1


if __name__ == "__main__":
    sys.exit(main())
