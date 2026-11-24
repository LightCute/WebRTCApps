#!/usr/bin/env python3
"""UI 黑盒：DMA 本地预览的 displayFps 必须 > 0。

板卡专用（需要 WEBRTC_CAPTURE_BACKEND=gst + helper + 真实摄像头）：
单个 daemon 设为 720p、video_on（本地预览走 DMA），UI 挂上去后断言
`render.local.displayFps > 0`，并且日志出现 DmaBufSource。

在非 gst 环境（PC 合成源）自动 SKIP，避免误报。
"""

import os
import sys
import tempfile

_TEST_ROOT = os.path.dirname(os.path.abspath(__file__))
while not os.path.isfile(os.path.join(_TEST_ROOT, "common", "harness.py")):
    parent = os.path.dirname(_TEST_ROOT)
    if parent == _TEST_ROOT:
        break
    _TEST_ROOT = parent
sys.path.insert(0, _TEST_ROOT)

from common import harness, paths  # noqa: E402
from ui.common.ui_process import UiProcess  # noqa: E402


def first_real_device(d):
    d.drain()
    d.send("get_video_devices")
    ev = d.wait("video_devices", timeout=10) or {}
    for dev in ev.get("devices", []):
        if not dev.get("synthetic") and "USB" in (dev.get("name") or ""):
            return dev.get("id")
    return ""


def main():
    if os.environ.get("WEBRTC_CAPTURE_BACKEND", "gst") != "gst":
        print("SKIP: 非 gst 采集环境")
        return 0
    harness.ENV = paths.ENV_FILE
    harness.LOG_DIR = "/tmp/wc_dma_fps_logs"
    os.makedirs(harness.LOG_DIR, exist_ok=True)

    d = harness.Daemon("dma", "/tmp/wc_dma_fps.sock")
    ui = None
    try:
        d.start()
        d.connect()
        dev = first_real_device(d)
        if not dev:
            print("SKIP: 没有真实摄像头")
            return 0
        d.send(f"set_video_device {dev}")
        d.wait("video_device", lambda e: e.get("result") == "success",
               timeout=10)
        d.send("set_video_profile 1280 720 30")
        d.wait("video_profile", lambda e: e.get("result") == "success",
               timeout=10)
        d.send("video_on")
        if d.wait("video.state", lambda e: e.get("enabled") is True,
                  timeout=20) is None:
            print("FAIL: video_on 未开启")
            return 1

        cfg = tempfile.mkdtemp(prefix="wc_ui_dma_cfg_")
        ui = UiProcess("dma_fps", d.sock, auto_connect=True,
                       exit_after_ms=30000, env={"XDG_CONFIG_HOME": cfg})
        ui.start(["wait 25000", "exit 0"])

        def ready(state):
            loc = state.get("video", {}).get("render", {}).get("local", {})
            return (loc.get("present") and loc.get("displayFps", 0) > 0)

        if not ui.wait_until(ready, 15):
            loc = ui.state().get("video", {}).get("render", {}).get("local")
            print(f"FAIL: 本地 DMA displayFps 未刷新: {loc}")
            return 1
        loc = ui.state().get("video", {}).get("render", {}).get("local", {})
        print(f"PASS: local DMA {loc.get('width')}x{loc.get('height')} "
              f"displayFps={loc.get('displayFps'):.1f}")
        with open(ui.stderr_path) as f:
            log = f.read()
        if "DmaBufSource: consumer=" not in log:
            print("FAIL: UI 日志未见 DmaBufSource（可能走了 SHM）")
            return 1
        print("PASS: DmaBufSource 已启用")
        return 0
    finally:
        if ui is not None:
            try:
                ui.proc.terminate()
            except Exception:
                pass
        try:
            d.send("quit")
        except Exception:
            pass
        import time
        time.sleep(0.5)


if __name__ == "__main__":
    sys.exit(main())
