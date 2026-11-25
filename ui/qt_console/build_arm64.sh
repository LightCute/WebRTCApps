#!/bin/bash
# 交叉编译板卡 UI。
# 注意：buildroot sysroot 的 Qt .prl 会把 -lmali-hook/-lmali 塞进链接行；
# libmali 会在全局符号表劫持 Qt wayland-egl，导致 EGL_BAD_DISPLAY 和软件回退。
# 本脚本在 qmake 生成 Makefile 后剔除这三个库，并校验 DT_NEEDED 不含 libmali。
set -euo pipefail

DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BUILD="${1:-$DIR/build-arm64}"
QMAKE="${WC_ARM64_QMAKE:-/home/light/sysroot_elf/aarch64-buildroot-linux-gnu_sdk-buildroot/bin/qmake}"
JOBS="${JOBS:-8}"

mkdir -p "$BUILD"
cd "$BUILD"
"$QMAKE" -o Makefile ../qt_console.pro \
  QMAKE_LFLAGS+=-Wl,--unresolved-symbols=ignore-in-object-files
# 只在生成的 Makefile 上剔除；.pro 里保留说明。
sed -i 's/ -lmali-hook -lmali-hook-injector -lmali / /' Makefile
make -j"$JOBS"

if readelf -d qt_console | grep -q 'libmali'; then
  echo "ERROR: qt_console 仍依赖 libmali，会退回软件渲染" >&2
  exit 1
fi
echo "OK: qt_console 无 libmali 依赖（板卡 Wayland 下应使用 GPU/EGL）"
