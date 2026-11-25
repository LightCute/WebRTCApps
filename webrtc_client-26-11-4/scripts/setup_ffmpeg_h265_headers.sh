#!/bin/bash
# PC H265 交叉构建准备：把宿主 FFmpeg 头目录链接到 WebRTC 源树内，
# 让 x64 media_video 用 FFmpeg 8 头（sysroot 里是旧版 4.x，ABI 不匹配）。
set -euo pipefail
SRC_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DEST="$SRC_ROOT/../../third_party/ffmpeg_h265/include"
mkdir -p "$DEST"
for d in libavcodec libavutil libswresample; do
  ln -sfn "/usr/include/x86_64-linux-gnu/$d" "$DEST/$d"
done
echo "FFmpeg H265 headers -> $DEST"
echo "apt install libavcodec-dev libavutil-dev libswscale-dev  (如未安装)"
