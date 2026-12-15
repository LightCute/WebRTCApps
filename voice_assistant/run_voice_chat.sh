#!/usr/bin/env bash
# 板卡语音对话机器人启动脚本（常驻）。
# 唤醒词默认「你好小伴 / 小伴小伴」；会话在 sessions/current.json，重启可续。
set -euo pipefail
DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/run/user/1000}"
export HOME="${HOME:-/home/elf}"
PYTHON="${VOICE_PYTHON:-/home/elf/miniconda3/envs/tts/bin/python}"
exec "$PYTHON" "$DIR/voice_chat.py" \
  --llm-env "$DIR/llm.env" \
  --state-file /tmp/voice_chat_state.json \
  "$@"
