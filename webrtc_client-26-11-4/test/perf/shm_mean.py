#!/usr/bin/env python3
"""读取 SHM 视频段，输出 ABI/帧头/亮度均值（黑屏取证）。

用法：
  python3 shm_mean.py /wc_video_remote_123
  python3 shm_mean.py wc_video_remote_123

Y 均值参考：正常画面 100–160；接近 0 说明源是黑帧；只有 Y 无 UV 会在
UI 上表现为发绿/黑，需要结合 `WEBRTC_UI_GL_DEBUG=1` 的输出一起判断。
"""

import mmap
import os
import struct
import sys


def main():
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    name = sys.argv[1]
    if not name.startswith("/"):
        name = "/" + name
    path = "/dev/shm" + name
    fd = os.open(path, os.O_RDONLY)
    size = os.fstat(fd).st_size
    mm = mmap.mmap(fd, size, prot=mmap.PROT_READ)
    magic, ver, ctl_size, slot_bytes, slot_count, hdr_size, _, _ = (
        struct.unpack_from("<8I", mm, 0)
    )
    seq, slot = struct.unpack_from("<QI", mm, 32)
    print(f"abi={ver} slot_bytes={slot_bytes} slots={slot_count} "
          f"seq={seq} slot={slot}")
    if not seq:
        return 1
    off = ctl_size + slot * (hdr_size + slot_bytes)
    head = struct.unpack_from("<QIHHBBBB", mm, off)
    _, frame_len, width, height, fmt, _, _, _ = head
    print(f"frame={width}x{height} fmt={fmt} len={frame_len}")
    data_off = off + hdr_size
    frame = mm[data_off:data_off + min(frame_len, 4 * 1024 * 1024)]
    if fmt == 2:  # NV12: Y 平面
        y_size = width * height
    else:  # I420: Y 平面
        y_size = width * height
    y_size = min(y_size, len(frame))
    mean = sum(frame[:y_size]) / max(1, y_size)
    print(f"Ymean={mean:.1f}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
