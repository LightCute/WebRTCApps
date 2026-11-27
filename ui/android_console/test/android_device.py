#!/usr/bin/env python3
"""安卓设备黑盒封装：adb intent 指令、state.json、截图亮度、uiautomator 点击。"""

import json
import os
import re
import subprocess
import time

PKG = "com.webrtc.console"
SERVER = "120.79.210.6:8888"


class Device:
    def __init__(self, serial, label=""):
        self.serial = serial
        self.label = label or serial[-6:]

    # ------------------------------------------------------------- 基础
    def adb(self, *args, timeout=40, binary=False):
        cmd = ["adb", "-s", self.serial, *args]
        return subprocess.run(cmd, capture_output=True, text=not binary,
                              timeout=timeout)

    def shell(self, *args, timeout=40):
        return self.adb("shell", *args, timeout=timeout)

    def cmd(self, **kw):
        """singleTop Activity intent 指令。"""
        args = ["shell", "am", "start", "-W", "-n",
                PKG + "/.MainActivity"]
        for k, v in kw.items():
            if isinstance(v, bool):
                args += ["--ez", k, "true" if v else "false"]
            elif isinstance(v, int):
                args += ["--ei", k, str(v)]
            else:
                args += ["--es", k, str(v)]
        return self.adb(*args)

    def reset(self):
        self.shell("am", "force-stop", PKG)
        time.sleep(1)
        self.shell("am", "start", "-W", "-n", PKG + "/.MainActivity")
        time.sleep(1.5)

    # ------------------------------------------------------------- 状态
    def state(self):
        r = self.shell("run-as", PKG, "cat", "files/state.json")
        if r.returncode != 0:
            return None
        try:
            return json.loads(r.stdout.strip())
        except json.JSONDecodeError:
            return None

    def wait(self, pred, timeout=20.0, interval=0.5, label=""):
        deadline = time.time() + timeout
        last = None
        while time.time() < deadline:
            st = self.state()
            if st is not None:
                last = st
                if pred(st):
                    return st
            time.sleep(interval)
        print("[%s] TIMEOUT %s last=%s" % (
            self.label, label, json.dumps(last, ensure_ascii=False)[:400]))
        return last

    def connect(self, name, attempts=2):
        self.reset()
        st = None
        for _ in range(attempts):
            base = (self.state() or {}).get("myId", -1)
            self.cmd(cmd="connect", server=SERVER, name=name)
            st = self.wait(
                lambda s: s.get("signaling") == "signed_in"
                and s.get("myId", -1) != base, timeout=15, label="connect")
            if st and st.get("signaling") == "signed_in":
                return st
            time.sleep(2)
        return st

    def screenshot(self, path):
        with open(path, "wb") as f:
            subprocess.run(["adb", "-s", self.serial, "exec-out",
                            "screencap", "-p"], stdout=f, timeout=40)

    def luma(self, path="/tmp/android_luma.png"):
        with open(path, "wb") as f:
            subprocess.run(["adb", "-s", self.serial, "exec-out",
                            "screencap", "-p"], stdout=f, timeout=40)
        try:
            out = subprocess.run(
                ["ffmpeg", "-hide_banner", "-loglevel", "info", "-i", path,
                 "-vf", "signalstats,metadata=print:file=-",
                 "-frames:v", "1", "-f", "null", "-"],
                capture_output=True, text=True, timeout=30).stdout
        except Exception:
            return None
        for line in out.splitlines():
            if "YAVG=" in line:
                try:
                    return float(line.split("YAVG=")[1].split()[0])
                except ValueError:
                    return None
        return None

    def pss_kb(self):
        out = self.shell("dumpsys", "meminfo", PKG).stdout
        for line in out.splitlines():
            if "TOTAL PSS" in line:
                nums = re.findall(r"\d+", line)
                if nums:
                    return int(nums[0])
        return 0

    # ---------------------------------------------------------- UI 黑盒
    def ui_dump_raw(self):
        """不切换 freeze，直接 dump；调用方需自行保证界面空闲。"""
        xml = ""
        for _ in range(3):
            self.shell("rm", "-f", "/sdcard/ui.xml")
            r = self.shell("uiautomator", "dump", "/sdcard/ui.xml")
            if "dumped" in (r.stdout or "") or "UI hierchary" in (r.stdout or ""):
                xml = self.shell("cat", "/sdcard/ui.xml").stdout
                if xml:
                    break
            time.sleep(0.5)
        nodes = []
        for m in re.finditer(
                r'text="([^"]*)"[^>]*bounds="\[(\d+),(\d+)\]\[(\d+),(\d+)\]"',
                xml):
            text = m.group(1)
            if not text:
                continue
            l, t, rr, bb = (int(m.group(i)) for i in range(2, 6))
            nodes.append((text, (l, t, rr, bb)))
        return nodes

    def ui_dump(self, freeze=True):
        """返回 [(text, (l,t,r,b))]；默认 dump 前暂停 UI 刷新以保证 idle。"""
        if freeze:
            self.cmd(cmd="freeze", on=True)
            time.sleep(0.4)
        try:
            return self.ui_dump_raw()
        finally:
            if freeze:
                self.cmd(cmd="freeze", on=False)
                time.sleep(0.3)

    def find(self, text, contains=True):
        for item, bounds in self.ui_dump():
            if (text in item) if contains else (text == item):
                return bounds
        return None

    def tap_text(self, text, contains=True):
        b = self.find(text, contains)
        if not b:
            return False
        self.shell("input", "tap", str((b[0] + b[2]) // 2),
                   str((b[1] + b[3]) // 2))
        time.sleep(0.8)
        return True

    def tap_text_where(self, text, pred, contains=True):
        for item, bounds in self.ui_dump():
            if ((text in item) if contains else (item == text)) and pred(bounds):
                self.tap_bounds(bounds)
                return True
        return False

    def tap_bounds(self, b):
        self.shell("input", "tap", str((b[0] + b[2]) // 2),
                   str((b[1] + b[3]) // 2))
        time.sleep(0.8)

    def swipe(self, x1, y1, x2, y2, ms=400):
        self.shell("input", "swipe", str(x1), str(y1), str(x2), str(y2),
                   str(ms))
        time.sleep(0.6)

    def scroll_to(self, text, tries=6):
        if self.find(text):
            return True
        for _ in range(tries):
            self.swipe(1800, 900, 1800, 350, 350)
            if self.find(text):
                return True
        return False
