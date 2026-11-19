#!/usr/bin/env python3
"""输出 sink 热插拔测试（需 SUDO_PASS）。

通过 USB 设备级 unbind/bind 模拟真实拔插，验证 netlink 路径：
  - 当前输出 sink 被拔：audio_output_devices_changed(device_removed)
    + audio_output_device_lost + 回退 default，音频/通话继续
  - 插回：audio_output_devices_changed(device_added)，不自动切回
  - 重新选择：恢复输出

没有找到 USB 输出 sink 时 SKIP（退出码 0）。
"""

import os
import re
import subprocess
import sys
import time

_TEST_ROOT = os.path.dirname(os.path.abspath(__file__))
while not os.path.isdir(os.path.join(_TEST_ROOT, "common")):
    _TEST_ROOT = os.path.dirname(_TEST_ROOT)
sys.path.insert(0, _TEST_ROOT)

from common.harness import (  # noqa: E402
    Daemon,
    SERVER,
    PORT,
    fail,
    wait_audio_growing,
)

USB_DRIVER = "/sys/bus/usb/drivers/usb"


def sudo_shell(script):
    password = os.environ.get("SUDO_PASS", "")
    if not password:
        fail("需要 SUDO_PASS 环境变量（USB unbind/bind 需要 root）")
    r = subprocess.run(["sudo", "-S", "sh", "-c", script],
                       input=password + "\n", text=True,
                       capture_output=True)
    if r.returncode != 0:
        fail(f"sudo failed: {script}\n{r.stderr.strip()}")


def sink_usb_device(sink_id):
    """从 pactl sink 的 sysfs.path 推导 USB 设备名，如 1-9。"""
    try:
        out = subprocess.check_output(["pactl", "list", "sinks"], text=True)
    except subprocess.CalledProcessError:
        return None
    for block in out.split("Sink #")[1:]:
        if f"Name: {sink_id}" not in block:
            continue
        m = re.search(r'sysfs\.path = "[^"]*usb\d+/(\d+-\d+)', block)
        if m:
            return m.group(1)
    return None


def get_output_devices(d):
    d.send("get_audio_output_devices")
    ev = d.wait("audio_output_devices", timeout=10)
    if ev is None or not ev.get("devices"):
        fail(f"{d.role}: 输出设备列表为空")
    return ev["devices"]


def set_output_device(d, device_id):
    d.send(f"set_audio_output_device {device_id}")
    ev = d.wait("audio_output_device", timeout=15)
    if ev is None or ev.get("result") != "success":
        fail(f"set_audio_output_device {device_id} 失败: {ev}")


def main():
    offerer = Daemon("ohp_o", "/tmp/wc_ohp_o.sock")
    answerer = Daemon("ohp_a", "/tmp/wc_ohp_a.sock")
    usb_dev = None
    sink_id = None
    unbound = False
    try:
        offerer.start()
        answerer.start()
        offerer.connect()
        answerer.connect()
        offerer.send(f"register ohp_o {SERVER} {PORT}")
        answerer.send(f"register ohp_a {SERVER} {PORT}")
        if not offerer.wait("signal_client.signed_in", timeout=10):
            fail("offerer not signed in")
        if not answerer.wait("signal_client.signed_in", timeout=10):
            fail("answerer not signed in")
        answerer.send("set_ice_transports auto")
        answerer.wait("ice_config", timeout=5)

        outputs = get_output_devices(answerer)
        usb_sink = next(
            (d for d in outputs
             if not d.get("is_default")
             and ("usb-" in d.get("id", "")
                  or "Headset" in d.get("name", "")
                  or "USB Audio" in d.get("name", ""))), None)
        if usb_sink is None:
            print("SKIP: 没有 USB 输出 sink（需要 USB 耳机/声卡）")
            return
        sink_id = usb_sink["id"]
        usb_dev = sink_usb_device(sink_id)
        if usb_dev is None:
            print(f"SKIP: 无法从 sink {sink_id} 推导 USB 设备")
            return
        print(f"输出 sink={sink_id}，USB 设备={usb_dev}")

        for d in (offerer, answerer):
            d.send("audio_on")
            d.wait("audio_switched", lambda e: e.get("result") == "success", 5)

        aid = None
        for _ in range(10):
            offerer.send("get_roster")
            ev = offerer.wait("signal_client.roster", timeout=5)
            if ev:
                for p in ev.get("peers", []):
                    if p["name"] == "ohp_a":
                        aid = p["id"]
            if aid:
                break
            time.sleep(0.5)
        if not aid:
            fail("roster 中找不到 answerer")
        offerer.send(f"call {aid}")
        for d in (offerer, answerer):
            if not d.wait("peer_connection.state",
                          lambda e: e.get("state") == "connected", 20):
                fail(f"{d.role}: 未 connected")
        time.sleep(1)
        if wait_audio_growing(answerer, 10) is None:
            fail("初始音频流未建立")

        set_output_device(answerer, sink_id)
        print("T0 选中 USB 输出 sink")

        # 拔掉 USB 声卡
        answerer.drain()
        sudo_shell(f"echo {usb_dev} > {USB_DRIVER}/unbind")
        unbound = True
        ev = answerer.wait("audio_output_devices_changed", timeout=15)
        if ev is None or ev.get("reason") != "device_removed":
            fail(f"T1 未收到 output device_removed: {ev}")
        ev = answerer.wait("audio_output_device_lost", timeout=10)
        if ev is None or ev.get("id") != sink_id:
            fail(f"T1 未收到正确的 audio_output_device_lost: {ev}")
        if not answerer.wait(
                "audio_output_device",
                lambda e: e.get("id") == "default"
                and e.get("result") == "success", 15):
            fail("T1 未回退 default")
        if wait_audio_growing(answerer, 10) is None:
            fail("T1 输出设备丢失后音频流中断")
        answerer.send("peer_connection_status")
        st = answerer.wait("peer_connection_status", timeout=5)
        if st is None or not st.get("connected"):
            fail(f"T1 输出设备丢失后通话断开: {st}")
        print("T1 拔输出 sink：changed/lost/default 回退，音频与通话继续")

        # 插回
        answerer.drain()
        sudo_shell(f"echo {usb_dev} > {USB_DRIVER}/bind")
        unbound = False
        ev = answerer.wait("audio_output_devices_changed", timeout=20)
        if ev is None or ev.get("reason") != "device_added":
            fail(f"T2 未收到 device_added: {ev}")
        print("T2 插回：device_added")

        # 重新选择
        set_output_device(answerer, sink_id)
        if wait_audio_growing(answerer, 10) is None:
            fail("T3 重新选择后音频流未恢复")
        print("T3 重新选择 USB 输出 sink，音频恢复")

        print("audio output hotplug test ok")
    finally:
        if unbound and usb_dev is not None:
            try:
                sudo_shell(f"echo {usb_dev} > {USB_DRIVER}/bind")
            except SystemExit:
                pass
        for d in (offerer, answerer):
            try:
                d.send("quit")
            except Exception:
                pass
        time.sleep(0.5)
        for d in (offerer, answerer):
            try:
                d.proc.terminate()
            except Exception:
                pass


if __name__ == "__main__":
    main()
