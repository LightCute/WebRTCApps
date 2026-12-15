#!/bin/bash
# 一键启动 WebRTC（板卡桌面图标入口）。
# - 单实例锁；后端已在跑则复用
# - 前台运行 qt_console，带 WEBRTC_UI_QUIT_DAEMON=1：关窗时先给 daemon 发 quit
# - UI 异常退出（kill -9/崩溃）时，脚本在 UI 退出后兜底停 daemon
set -u

DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SOCK="${WC_SOCK:-/tmp/wc_app.sock}"
LOG_DIR="${WC_LOG_DIR:-$DIR/logs}"
LOCK="/tmp/wc_app_launcher.$(printf %s "$SOCK" | tr "/ " "__").lock"
WAYLAND="${WAYLAND_DISPLAY:-wayland-0}"

mkdir -p "$LOG_DIR" || exit 1

notify() {
  if command -v notify-send >/dev/null 2>&1; then
    # 无 DBus 会话时会阻塞，限时避免卡住启动器。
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
  pgrep -f -- "^$DIR/webrtc_engine_main .*--socket_path=$SOCK( |$)"     >/dev/null 2>&1
}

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
    pkill -f -- "^$DIR/webrtc_engine_main .*--socket_path=$SOCK( |$)" \
      >/dev/null 2>&1 || true
  fi
  pkill -f -- "^$DIR/mjpeg_gst_helper " >/dev/null 2>&1 || true
  rm -f "$SOCK"
}
trap cleanup EXIT INT TERM

# socket 残留但进程已死：清掉。
if [ -S "$SOCK" ] && ! daemon_alive; then
  rm -f "$SOCK"
fi

if daemon_alive; then
  notify "WebRTC 已在运行" "复用现有后端"
else
  rotate "$LOG_DIR/daemon.log"
  if ! setsid --fork "$DIR/run_daemon.sh" >"$LOG_DIR/daemon.log" 2>&1 </dev/null; then
    notify "启动失败" "无法启动后端"
    exit 1
  fi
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

if [ ! -S "/run/user/$(id -u)/$WAYLAND" ]; then
  notify "无法启动界面" "未找到 Wayland 显示（$WAYLAND）"
  exit 1
fi

rotate "$LOG_DIR/ui.log"
env XDG_RUNTIME_DIR="/run/user/$(id -u)" \
  QT_QPA_PLATFORM=wayland WAYLAND_DISPLAY="$WAYLAND" \
  WEBRTC_UI_QUIT_DAEMON=1 \
  WEBRTC_UI_REMOTE_AGENT=1 \
  WEBRTC_UI_REMOTE_PAGE=0 \
  WEBRTC_UI_ROBOT_AGENT=1 \
  "$DIR/run_ui.sh" --auto-connect --state-json /tmp/wc_ui_state.json \
    >>"$LOG_DIR/ui.log" 2>&1
rc=$?
notify "WebRTC 已退出" "退出码 $rc"
exit 0
