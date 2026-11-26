#!/usr/bin/env bash
# 构建带 H265 的 Android WebRTC SDK，并把产物放进 App 工程。
# 用法：scripts/build_webrtc_android.sh [x64|arm64|both]
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
APP_DIR="$(cd "$HERE/.." && pwd)"
SRC_ROOT="$(cd "$APP_DIR/../../../.." && pwd)"   # webrtc checkout/src
TARGET="${1:-both}"
JOBS="${JOBS:-$(nproc)}"

build_one() {
  local out="$1" cpu="$2" dbg="$3" abi="$4"
  echo "== gn gen out/$out (cpu=$cpu debug=$dbg) =="
  ( cd "$SRC_ROOT" && gn gen "out/$out" --args="target_os=\"android\" target_cpu=\"$cpu\" is_debug=$dbg is_component_build=false rtc_use_h265=true rtc_include_tests=false rtc_build_examples=false android_static_analysis=\"off\"" )
  echo "== ninja out/$out =="
  ( cd "$SRC_ROOT" && ninja -C "out/$out" -j "$JOBS" sdk/android:libwebrtc sdk/android:libjingle_peerconnection_so )
  mkdir -p "$APP_DIR/app/libs" "$APP_DIR/app/src/main/jniLibs/$abi"
  cp "$SRC_ROOT/out/$out/lib.java/sdk/android/libwebrtc.jar" "$APP_DIR/app/libs/libwebrtc.jar"
  cp "$SRC_ROOT/out/$out/libjingle_peerconnection_so.so" "$APP_DIR/app/src/main/jniLibs/$abi/"
  echo "== staged $abi: $(ls -l "$APP_DIR/app/src/main/jniLibs/$abi/libjingle_peerconnection_so.so" | awk '{print $5}') bytes =="
}

case "$TARGET" in
  x64)   build_one android_x64_h265 x64 true x86_64 ;;
  arm64) build_one android_arm64_h265 arm64 false arm64-v8a ;;
  both)  build_one android_x64_h265 x64 true x86_64
         build_one android_arm64_h265 arm64 false arm64-v8a ;;
  *) echo "usage: $0 [x64|arm64|both]" >&2; exit 2 ;;
esac
