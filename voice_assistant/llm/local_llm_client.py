#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""本地 RKLLM 后端：管理 rkllm_stream 子进程，提供与 LlmClient 相同的流式接口。"""

import os
import select
import subprocess
import sys
import threading
import time

from llm.llm_client import LlmError, estimate_tokens, messages_tokens

DEFAULT_HELPER = "/home/elf/wc_app/rkllm_stream"
DEFAULT_MODEL = "/home/elf/models/qwen2.5-0.5b-instruct-1.2.0.rkllm"


def build_qwen_prompt(messages):
    """Qwen2.5 ChatML：system / user / assistant 多轮，末尾开放 assistant。"""
    parts = []
    for m in messages:
        role = m.get("role", "user")
        content = m.get("content", "")
        parts.append("<|im_start|>%s\n%s<|im_end|>\n" % (role, content))
    parts.append("<|im_start|>assistant\n")
    return "".join(parts)


class LocalLlmClient:
    def __init__(self, helper=DEFAULT_HELPER, model=DEFAULT_MODEL,
                 max_context=2048, max_new=256, top_k=40, top_p=0.9,
                 temperature=0.7, repeat_penalty=1.1, load_timeout=60):
        self.helper = helper
        self.model = model
        self.max_context = int(max_context)
        self.max_new = int(max_new)
        self.proc = None
        self.load_s = -1.0
        self.last_usage = None
        self._req_id = 0
        self._args = [helper, "--model", model,
                      "--max_context", str(self.max_context),
                      "--max_new", str(self.max_new),
                      "--top_k", str(top_k), "--top_p", str(top_p),
                      "--temperature", str(temperature),
                      "--repeat_penalty", str(repeat_penalty)]
        self._load_timeout = load_timeout
        self._start()

    # ------------------------------------------------------------------
    def _start(self):
        self._stop_proc()
        t0 = time.time()
        self.proc = subprocess.Popen(
            self._args, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.PIPE, bufsize=0)
        self._buf = b""
        ready = threading.Event()

        def read_stderr():
            try:
                for line in self.proc.stderr:
                    if line.strip() == b"READY":
                        ready.set()
            except Exception:  # noqa: BLE001
                pass

        threading.Thread(target=read_stderr, daemon=True).start()
        if not ready.wait(self._load_timeout):
            self._stop_proc()
            raise LlmError("rkllm_stream load timeout")
        self.load_s = time.time() - t0

    def _stop_proc(self):
        if self.proc is not None:
            try:
                self.proc.terminate()
                self.proc.wait(timeout=3)
            except Exception:  # noqa: BLE001
                try:
                    self.proc.kill()
                except Exception:  # noqa: BLE001
                    pass
            self.proc = None

    def close(self):
        self._stop_proc()

    # ------------------------------------------------------------------
    def _fill(self, timeout):
        r, _, _ = select.select([self.proc.stdout], [], [], timeout)
        if not r:
            return False
        data = os.read(self.proc.stdout.fileno(), 65536)
        if not data:
            return False
        self._buf += data
        return True

    def _read_line(self, timeout):
        while b"\n" not in self._buf:
            if not self._fill(timeout):
                return None
        line, self._buf = self._buf.split(b"\n", 1)
        return line + b"\n"

    def _read_exact(self, n, timeout):
        while len(self._buf) < n:
            if not self._fill(timeout):
                return None
        data, self._buf = self._buf[:n], self._buf[n:]
        return data

    def stream_chat(self, messages, temperature=None, max_tokens=None):
        """逐段 yield (delta_text, usage_or_None)。"""
        if self.proc is None or self.proc.poll() is not None:
            self._start()
        prompt = build_qwen_prompt(messages).encode("utf-8")
        self._req_id += 1
        rid = self._req_id
        try:
            self.proc.stdin.write(
                ("REQ %d %d %d\n" % (rid, len(prompt),
                                     self.max_new)).encode())
            self.proc.stdin.write(prompt)
            self.proc.stdin.flush()
        except Exception as e:  # noqa: BLE001
            self._stop_proc()
            raise LlmError("rkllm write: %s" % e) from e

        first_at = None
        text_parts = []
        t_start = time.time()
        deadline = t_start + 120
        while True:
            remaining = max(0.1, deadline - time.time())
            hdr = self._read_line(remaining)
            if hdr is None:
                self._stop_proc()
                raise LlmError("rkllm timeout")
            if not hdr:
                self._stop_proc()
                raise LlmError("rkllm exited")
            parts = hdr.split()
            if not parts:
                continue
            tag = parts[0].decode()
            if tag == "D":
                n = int(parts[2])
                data = self._read_exact(n, remaining)
                if data is None:
                    self._stop_proc()
                    raise LlmError("rkllm read timeout")
                if first_at is None:
                    first_at = time.time()
                delta = data.decode("utf-8", "replace")
                text_parts.append(delta)
                yield delta, None
            elif tag == "E":
                text = "".join(text_parts)
                usage = {
                    "prompt_tokens": messages_tokens(messages),
                    "completion_tokens": estimate_tokens(text),
                    "total_tokens": messages_tokens(messages) +
                    estimate_tokens(text),
                    "first_token_s": (first_at - t_start
                                      if first_at else -1.0),
                }
                self.last_usage = usage
                yield "", usage
                return
            elif tag == "X":
                self._stop_proc()
                raise LlmError("rkllm run error")

    def chat(self, messages, temperature=None, max_tokens=None):
        parts = []
        for delta, _ in self.stream_chat(messages, temperature, max_tokens):
            if delta:
                parts.append(delta)
        return "".join(parts)
