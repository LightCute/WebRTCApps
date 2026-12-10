#!/bin/bash
# 本机（PC）一键启动 WebRTC：桌面图标入口。
# - 单实例锁；后端已在跑则复用
# - 前台运行 qt_console，带 --quit-daemon-on-exit：关窗时先给 daemon 发 quit
# - UI 异常退出（kill -9/崩溃）时，脚本在 UI 退出后兜底停 daemon
set -u

DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT="$(cd "$DIR/../.." && pwd)"
SRC="$(cd "$PROJECT/../.." && pwd)"
ENGINE="$SRC/out/webrtc_client_x64/webrtc_engine_main"
UI="$(cd "$PROJECT/../ui/qt_console/build" && pwd)/qt_console"
ENV_FILE="$PROJECT/.env"

SOCK="${WC_SOCK:-/tmp/wc_app.sock}"
LOG_DIR="${WC_LOG_DIR:-${XDG_STATE_HOME:-$HOME/.local/state}/wc-app/logs}"
LOCK="/tmp/wc_app_launcher.$(printf %s "$SOCK" | tr "/ " "__").lock"

mkdir -p "$LOG_DIR" || exit 1

notify() {
  if command -v notify-send >/dev/null 2>&1; then
    timeout 2 notify-send -a "WebRTC" "$1" "${2:-}" >/dev/null 2>&1 || true
  fi
}

rotate() {
  local f="$1"
  for i in 4 3 2 1; do
    [ -f "$f.$i" ] && mv -f "$f.$i" "$f.$((i + 1))"
  done
  [ -f "$f" ] && mv -f "$f" "$f.1"
}

daemon_alive() {
  # 锚定可执行文件，避免匹配到命令行里带同样字符串的 shell/测试包装进程。
  pgrep -f -- "^$ENGINE .*--socket_path=$SOCK( |$)" >/dev/null 2>&1
}

for bin in "$ENGINE" "$UI"; do
  if [ ! -x "$bin" ]; then
    notify "启动失败" "找不到可执行文件：$bin"
    exit 1
  fi
done

# 单实例：脚本存活期间持有锁（UI 子进程继承 fd）。
exec 9>"$LOCK"
if ! flock -n 9; then
  notify "WebRTC 已在运行" "请使用已打开的窗口"
  exit 0
fi

cleanup() {
  if daemon_alive; then
    printf 'quit\n' | nc -U "$SOCK" >/dev/null 2>&1 || true
    for _ in $(seq 1 25); do
      daemon_alive || break
      sleep 0.2
    done
    pkill -f -- "^$ENGINE .*--socket_path=$SOCK( |$)" >/dev/null 2>&1 || true
  fi
  rm -f "$SOCK"
}
trap cleanup EXIT INT TERM

if [ -S "$SOCK" ] && ! daemon_alive; then
  rm -f "$SOCK"
fi

if daemon_alive; then
  notify "WebRTC 已在运行" "复用现有后端"
else
  rotate "$LOG_DIR/daemon.log"
  XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/run/user/$(id -u)}" \
    WEBRTC_VIDEO_CODEC="${WEBRTC_VIDEO_CODEC:-h264_sw}" \
    setsid --fork "$ENGINE" --socket_path="$SOCK" --env_file="$ENV_FILE" \
      --auto_register --log_dir="$LOG_DIR" >"$LOG_DIR/daemon.log" 2>&1 </dev/null
  ready=0
  for _ in $(seq 1 75); do
    if [ -S "$SOCK" ]; then ready=1; break; fi
    sleep 0.2
  done
  if [ "$ready" != 1 ]; then
    notify "启动失败" "后端 socket 未就绪（见 $LOG_DIR/daemon.log）"
    exit 1
  fi
fi

rotate "$LOG_DIR/ui.log"
"$UI" --socket "$SOCK" --auto-connect --quit-daemon-on-exit \
  >>"$LOG_DIR/ui.log" 2>&1
rc=$?
notify "WebRTC 已退出" "退出码 $rc"
exit 0
