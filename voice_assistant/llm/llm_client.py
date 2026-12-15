#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""DeepSeek/OpenAI 兼容 Chat Completions 客户端（stdlib urllib，流式 SSE）。

.env 键：DEEPSEEK_API_KEY / LLM_API_URL / LLM_MODEL
不打印 key；错误只抛 LlmError。
"""

import json
import os
import urllib.error
import urllib.request


class LlmError(RuntimeError):
    pass


def load_env(path):
    env = {}
    with open(path, "r", encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#") or "=" not in line:
                continue
            k, v = line.split("=", 1)
            env[k.strip()] = v.strip().strip('"').strip("'")
    return env


def estimate_tokens(text):
    """粗略估算：中文约 1 字≈0.65 token，英文约 4 字符≈1 token。"""
    if not text:
        return 0
    cjk = sum(1 for ch in text if "一" <= ch <= "鿿")
    other = len(text) - cjk
    return int(cjk * 0.65 + other / 4.0) + 1


def messages_tokens(messages):
    return sum(estimate_tokens(m.get("content", "")) for m in messages) + 8


class LlmClient:
    def __init__(self, env_path, model=None, timeout=30, mock_reply=None):
        env = load_env(env_path) if env_path else {}
        self.url = (env.get("LLM_API_URL")
                    or "https://api.deepseek.com/v1/chat/completions")
        self.model = model or env.get("LLM_MODEL") or "deepseek-chat"
        self.api_key = env.get("DEEPSEEK_API_KEY", "")
        self.timeout = timeout
        self.mock_reply = mock_reply
        self.last_usage = None
        if not self.mock_reply and not self.api_key:
            raise LlmError("missing DEEPSEEK_API_KEY")

    # ------------------------------------------------------------------
    def stream_chat(self, messages, temperature=0.7, max_tokens=None):
        """逐段 yield (delta_text, usage_or_None)。出错抛 LlmError。"""
        self.last_usage = None
        if self.mock_reply:
            text = self.mock_reply
            usage = {"prompt_tokens": messages_tokens(messages),
                     "completion_tokens": estimate_tokens(text),
                     "total_tokens": messages_tokens(messages) +
                     estimate_tokens(text)}
            yield text, usage
            self.last_usage = usage
            return
        payload = {
            "model": self.model,
            "messages": messages,
            "stream": True,
            "temperature": float(temperature),
            "stream_options": {"include_usage": True},
        }
        if max_tokens:
            payload["max_tokens"] = int(max_tokens)
        req = urllib.request.Request(
            self.url,
            data=json.dumps(payload).encode("utf-8"),
            headers={
                "Content-Type": "application/json",
                "Authorization": "Bearer " + self.api_key,
                "Accept": "text/event-stream",
            },
            method="POST")
        try:
            resp = urllib.request.urlopen(req, timeout=self.timeout)
        except urllib.error.HTTPError as e:
            body = ""
            try:
                body = e.read().decode("utf-8", "replace")[:200]
            except Exception:  # noqa: BLE001
                pass
            raise LlmError("HTTP %s %s" % (e.code, body)) from e
        except Exception as e:  # noqa: BLE001
            raise LlmError("connect: %s" % e) from e

        try:
            with resp:
                for raw in resp:
                    line = raw.decode("utf-8", "replace").strip()
                    if not line or not line.startswith("data:"):
                        continue
                    data = line[5:].strip()
                    if data == "[DONE]":
                        break
                    try:
                        obj = json.loads(data)
                    except ValueError:
                        continue
                    usage = obj.get("usage")
                    if usage:
                        self.last_usage = usage
                    delta = ""
                    for ch in obj.get("choices", []):
                        d = ch.get("delta") or {}
                        if d.get("content"):
                            delta += d["content"]
                    if delta or usage:
                        yield delta, usage
        except LlmError:
            raise
        except Exception as e:  # noqa: BLE001
            raise LlmError("stream: %s" % e) from e

    # ------------------------------------------------------------------
    def chat(self, messages, temperature=0.3, max_tokens=None):
        """非流式：返回完整文本。"""
        text_parts = []
        for delta, _ in self.stream_chat(messages, temperature, max_tokens):
            text_parts.append(delta)
        return "".join(text_parts)


def split_sentences(buffer, min_len=6, max_len=80):
    """从流式缓冲区切出完整句子，返回 (sentences, remainder)。"""
    out = []
    start = 0
    for i, ch in enumerate(buffer):
        if ch in "。！？!?；;\n":
            seg = buffer[start:i + 1].strip()
            start = i + 1
            if len(seg) >= 2:
                out.append(seg)
    rest = buffer[start:]
    # 太长的句子（如逗号连写）也先切一段，保证 TTS 早点出声。
    while len(rest) > max_len:
        cut = max(rest.rfind("，", 0, max_len),
                  rest.rfind(",", 0, max_len),
                  rest.rfind("、", 0, max_len))
        if cut < min_len:
            cut = max_len
        out.append(rest[:cut + 1].strip())
        rest = rest[cut + 1:]
    return out, rest
