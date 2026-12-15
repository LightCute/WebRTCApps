#!/usr/bin/env bash
# 板卡终端 Voice：统一 conda 环境（ASR + TTS 同进程）。
set -e
DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/run/user/1000}"
PYTHON="${VOICE_PYTHON:-/home/elf/miniconda3/envs/tts/bin/python}"
if [ ! -x "$PYTHON" ]; then
  PYTHON=/usr/bin/python3
fi
exec "$PYTHON" "$DIR/mic_asr_terminal.py" --config "$DIR/../config.json" "$@"
