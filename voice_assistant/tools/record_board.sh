#!/usr/bin/env bash
# 板卡多段录音入口：真实 nau8822 输入，12 段长短交错。
#
# 用法：
#   ./record_board.sh
#   ./record_board.sh --only zh03        # 只重录某段
#   VOICE_OUT_DIR=/tmp/rec ./record_board.sh
#
# 说明：板卡默认 source 是 monitor，这里显式指定真实输入，避免录到扬声器回环。
set -euo pipefail

DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
OUT_DIR="${VOICE_OUT_DIR:-/home/elf/voice_test_board_2026-12-01}"
SOURCE="${VOICE_SOURCE:-alsa_input.platform-nau8822-sound.stereo-fallback}"

export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/run/user/1000}"

exec /usr/bin/python3 "$DIR/record_local.py" \
  --out-dir "$OUT_DIR" \
  --source "$SOURCE" \
  "$@"
