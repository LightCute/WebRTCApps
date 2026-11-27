#!/usr/bin/env bash
# 构建 debug APK、安装到已连接的安卓设备、授予权限并启动。
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
APP_DIR="$(cd "$HERE/.." && pwd)"
GRADLE="${GRADLE:-$HOME/tools/gradle-8.7/bin/gradle}"
PKG=com.webrtc.console
ADB="${ADB:-adb}"
if [ -n "${ADB_SERIAL:-}" ]; then
  ADB="adb -s $ADB_SERIAL"
fi

cd "$APP_DIR"
ROLE_ARG=""
if [ -n "${APP_ROLE:-}" ]; then
  ROLE_ARG="-PappRole=$APP_ROLE"
fi
"$GRADLE" --no-daemon -q $ROLE_ARG :app:assembleDebug
APK="$APP_DIR/app/build/outputs/apk/debug/app-debug.apk"
$ADB shell am force-stop "$PKG" 2>/dev/null || true
sleep 1
$ADB install -r "$APK"
for perm in android.permission.CAMERA android.permission.RECORD_AUDIO; do
  $ADB shell pm grant "$PKG" "$perm" 2>/dev/null || true
done
$ADB shell am force-stop "$PKG" 2>/dev/null || true
sleep 1
$ADB shell am start -n "$PKG/.MainActivity"
echo "installed & started $PKG"
