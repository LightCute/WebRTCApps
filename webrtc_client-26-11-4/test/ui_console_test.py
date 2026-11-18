#!/usr/bin/env python3
"""qt_console 端到端 + 后端 JSON 接口全覆盖测试。

Part 1（UI E2E）：信令 + 两个本地 daemon + qt_console 脚本驱动：
  自动连接/注册、call/leave、video_on、audio_on、文本通道、截图、attach 不重注册。
Part 2（JSON 接口覆盖）：41 命令的 JSON 控制、全部确定性错误码、
  周期/一次性统计、风暴命令（视频抖动、bitrate 刷屏、100 条非法命令、
  双客户端定向回执、call/leave 循环）、name_taken/connect/quit。
  说明：engine.error 与 signal 层 peer_offline/busy 需要不确定的竞态，
  由既有 plain-text 测试覆盖；这里覆盖 JSON 层可确定触发的全部错误。

拓扑：本地信令 + 3 个本地 daemon（A/B 供 UI 与通话，C 供 name_taken/peer_busy/quit）。
"""
import json
import os
import socket
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ENGINE = os.path.normpath(
    os.path.join(HERE, "../../../out/webrtc_client_x64/webrtc_engine_main"))
SERVER = os.path.normpath(
    os.path.join(HERE, "../../signal_server_26_11_3/build/signaling_server"))
UI = os.path.normpath(os.path.join(HERE, "../../ui/qt_console/build/qt_console"))

PORT = 9891
PORT_DEAD = 9899
SOCK_A = "/tmp/wc_ui_e2e_a.sock"
SOCK_B = "/tmp/wc_ui_e2e_b.sock"
SOCK_C = "/tmp/wc_ui_e2e_c.sock"
ENV_FILE = "/tmp/wc_ui_e2e.env"
OUT_DIR = "/tmp/qt_console_e2e"


class Client:
    def __init__(self, sock_path):
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.sock.connect(sock_path)
        self.sock.settimeout(0.1)
        self.buf = b""
        self.pending = []
        self.next_id = 1

    def send(self, cmd):
        self.send_raw(cmd)

    def send_raw(self, line):
        self.sock.sendall((line + "\n").encode())

    def send_json(self, cmd, params=None):
        rid = self.next_id
        self.next_id += 1
        obj = {"id": rid, "cmd": cmd}
        if params is not None:
            obj["params"] = params
        self.send_raw(json.dumps(obj))
        return rid

    def _read(self):
        try:
            data = self.sock.recv(65536)
            if data:
                self.buf += data
                return True
        except socket.timeout:
            pass
        return False

    def next_line(self):
        while b"\n" not in self.buf:
            if not self._read():
                return None
        line, self.buf = self.buf.split(b"\n", 1)
        return line.decode(errors="replace")

    def poll_event(self, event, field=None, value=None, timeout=8.0):
        deadline = time.time() + timeout
        while time.time() < deadline:
            for i, obj in enumerate(self.pending):
                if obj.get("event") != event:
                    continue
                if field is not None and obj.get(field) != value:
                    continue
                del self.pending[i]
                return obj
            line = self.next_line()
            if line is None:
                time.sleep(0.01)
                continue
            try:
                obj = json.loads(line)
            except ValueError:
                continue
            self.pending.append(obj)
        return None

    def wait_result(self, rid, timeout=10.0):
        deadline = time.time() + timeout
        while time.time() < deadline:
            for i, obj in enumerate(self.pending):
                if obj.get("event") == "command.result" and obj.get("id") == rid:
                    del self.pending[i]
                    return obj
            line = self.next_line()
            if line is None:
                time.sleep(0.01)
                continue
            try:
                obj = json.loads(line)
            except ValueError:
                continue
            self.pending.append(obj)
        return None

    def request(self, cmd, params=None, timeout=10.0):
        return self.wait_result(self.send_json(cmd, params), timeout)

    def drain(self):
        while True:
            self._read()
            line = self.next_line()
            if line is None:
                break
        self.pending.clear()

    def clear(self):
        self.drain()

    def collect_events(self, timeout=1.0):
        events = list(self.pending)
        self.pending.clear()
        deadline = time.time() + timeout
        while time.time() < deadline:
            line = self.next_line()
            if line is None:
                time.sleep(0.01)
                continue
            try:
                events.append(json.loads(line))
            except ValueError:
                pass
        return events

    def close(self):
        self.sock.close()


class Checker:
    def __init__(self, name):
        self.name = name
        self.passed = 0
        self.failed = []

    def check(self, name, cond, detail=""):
        if cond:
            self.passed += 1
            print(f"PASS [{self.name}] {name}", flush=True)
        else:
            self.failed.append(name)
            print(f"FAIL [{self.name}] {name} {detail}", flush=True)

    def ok(self, client, cmd, params=None, event=None, field=None, value=None,
           timeout=10.0):
        res = client.request(cmd, params, timeout)
        good = res is not None and res.get("ok") is True
        ev = None
        if event is not None:
            ev = client.poll_event(event, field, value, timeout)
        self.check(f"{cmd} ok", good and (event is None or ev is not None),
                   f"res={res} ev={ev}")
        return ev

    def err(self, client, cmd, params, code, timeout=8.0):
        res = client.request(cmd, params, timeout)
        self.check(f"{cmd} -> {code}",
                   res is not None and res.get("ok") is False and
                   res.get("code") == code, f"res={res}")
        return res


def fail(msg):
    print("FAIL: " + msg)
    sys.exit(1)


def connect_retry(sock_path, timeout=10.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        try:
            return Client(sock_path)
        except (FileNotFoundError, ConnectionRefusedError):
            time.sleep(0.2)
    raise RuntimeError("engine not ready: " + sock_path)


def wait_for_port(port, timeout=10.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        s.settimeout(0.5)
        ok = s.connect_ex(("127.0.0.1", port)) == 0
        s.close()
        if ok:
            return
        time.sleep(0.2)
    raise RuntimeError("port not listening: " + str(port))


def cleanup():
    for path in (SOCK_A, SOCK_B, SOCK_C):
        if os.path.exists(path):
            os.unlink(path)


def wait_connected(x, y, timeout=20.0):
    deadline = time.time() + timeout
    got_x = got_y = False
    while time.time() < deadline:
        if not got_x:
            got_x = x.poll_event("peer_connection.state", "state", "connected",
                                 timeout=0.3) is not None
        if not got_y:
            got_y = y.poll_event("peer_connection.state", "state", "connected",
                                 timeout=0.3) is not None
        if got_x and got_y:
            return True
    return False


def wait_dc(x, timeout=12.0):
    return x.poll_event("data_channel.state", "state", "open",
                        timeout=timeout) is not None


def wait_roster(client, name, timeout=10.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        ev = client.poll_event("signal_client.roster", timeout=0.5)
        if ev is not None and any(p.get("name") == name
                                  for p in ev.get("peers", [])):
            return ev
    return None


def peer_id_of(client, name):
    ev = wait_roster(client, name)
    if ev is None:
        return 0
    for peer in ev.get("peers", []):
        if peer.get("name") == name:
            return int(peer.get("id", 0))
    return 0


# ===================== Part 1：UI E2E =====================

def ui_phase(a, b):
    script_path = os.path.join(OUT_DIR, "console.script")
    shot_path = os.path.join(OUT_DIR, "console.png")
    # b 先注册，UI 的呼叫目标需要它的 id。
    b.send("register robot02 127.0.0.1 %d" % PORT)
    ev = b.poll_event("signal_client.signed_in", timeout=8.0)
    if ev is None or ev.get("id", 0) <= 0:
        fail("daemon B 注册失败")
    b_id = ev["id"]

    script = "\n".join([
        "wait 900",
        "cmd get_roster",
        "wait 500",
        "cmd call %d" % b_id,
        "wait 2000",
        "expect state.call.inCall == true",
        "cmd set_video_device synthetic",
        "wait 300",
        "cmd video_on",
        "wait 800",
        "expect state.video.enabled == true",
        "cmd audio_on",
        "wait 500",
        "cmdtext get_video_status",
        "wait 300",
        "click diagVideoCollect",
        "wait 800",
        "click diagVideoStatsToggle",
        "click diagAudioStatsToggle",
        "wait 2500",
        "screenshot %s" % shot_path,
        "click diagVideoStatsToggle",
        "click diagAudioStatsToggle",
        "wait 1200",
        "cmd leave",
        "wait 600",
        "exit 0",
        "",
    ])
    with open(script_path, "w") as f:
        f.write(script)

    env = os.environ.copy()
    env["QT_QPA_PLATFORM"] = "offscreen"
    proc = subprocess.run(
        [UI, "--socket", SOCK_A,
         "--server", "127.0.0.1:%d" % PORT,
         "--name", "robot01",
         "--auto-connect", "--auto-register",
         "--tab", "3", "--diag-page", "2",
         "--script", script_path,
         "--exit-after-ms", "25000"],
        env=env, timeout=40)
    if proc.returncode != 0:
        fail("qt_console 退出码 %d" % proc.returncode)
    if not os.path.exists(shot_path) or os.path.getsize(shot_path) == 0:
        fail("UI 截图缺失: " + shot_path)

    events = a.collect_events(1.0)

    def count(name):
        return sum(1 for e in events if e.get("event") == name)

    if count("stats") < 1:
        fail("未收到一次性 stats 快照")
    if count("video_stats") < 1:
        fail("未收到周期 video_stats")
    if count("audio_stats") < 1:
        fail("未收到周期 audio_stats")
    if not any(e.get("event") == "peer_connection.state" and
               e.get("state") == "connected" for e in events):
        fail("daemon A 未连通")
    if count("video.state") < 1:
        fail("daemon A 未收到 video_on")
    if count("audio.state") < 1:
        fail("daemon A 未收到 audio_on")
    if count("signal_client.call_ended") < 1:
        fail("daemon A 未收到 call_ended")

    # attach 到已登录 daemon：不得重注册，且能拉到 roster。
    a.drain()
    script2 = os.path.join(OUT_DIR, "attach.script")
    with open(script2, "w") as f:
        f.write("wait 900\nexit 0\n")
    proc2 = subprocess.run(
        [UI, "--socket", SOCK_A,
         "--server", "127.0.0.1:%d" % PORT,
         "--name", "probe",
         "--auto-connect", "--auto-register",
         "--script", script2,
         "--exit-after-ms", "12000"],
        env=env, timeout=20)
    if proc2.returncode != 0:
        fail("第二个 UI 退出码 %d" % proc2.returncode)
    if a.poll_event("signal_client.disconnected", timeout=1.5) is not None:
        fail("--auto-register 重注册了已登录 daemon")
    if a.poll_event("signal_client.signed_in", timeout=1.0) is not None:
        fail("--auto-register 触发了新的 signed_in")
    roster = a.poll_event("signal_client.roster", timeout=3.0)
    if roster is None or not any(p.get("name") == "robot02"
                                 for p in roster.get("peers", [])):
        fail("attach 水合未拉取 roster")
    print("PASS [ui] UI E2E", flush=True)


# ===================== Part 2：JSON 接口全覆盖 =====================

def json_coverage(a, b, c, c_proc):
    chk = Checker("json")

    # ---- JSON 信封与错误（在未注册的备用 daemon 上做） ----
    c.send_raw("{bad json")
    ev = c.poll_event("command.result", "code", "bad_json", timeout=3)
    chk.check("bad_json", ev is not None and ev.get("ok") is False, str(ev))
    c.send_raw('{"cmd":123}')
    ev = c.poll_event("command.result", "code", "bad_request", timeout=3)
    chk.check("cmd 非字符串 -> bad_request", ev is not None, str(ev))
    c.send_raw('{"cmd":"video_on","params":{"x":1}}')
    ev = c.poll_event("command.result", "code", "bad_request", timeout=3)
    chk.check("零参带参 -> bad_request", ev is not None, str(ev))
    c.send_raw('{"id":"abc","cmd":"video_on"}')
    ev = c.poll_event("command.result", "id", "abc", timeout=3)
    chk.check("string id 原样回显", ev is not None and ev.get("ok") is True,
              str(ev))
    c.send_raw('{"id":1,"cmd":"no_such_cmd"}')
    ev = c.poll_event("command.result", "code", "unknown_command", timeout=3)
    chk.check("unknown_command", ev is not None, str(ev))

    # ---- 未注册 / 未通话错误 ----
    chk.err(c, "call", {"peer_id": 1}, "not_signed_in")
    chk.err(c, "leave", {}, "not_signed_in")
    chk.err(c, "get_roster", {}, "not_signed_in")
    chk.err(c, "signal_disconnect", {}, "not_signed_in")
    chk.err(c, "data_channel_msg", {"text": "hi"}, "data_channel_not_open")
    chk.err(c, "signal_msg", {"peer_id": 1, "text": "hi"},
            "signal_send_failed")

    # ---- 参数校验：usage / bad_request ----
    chk.err(c, "call", {"peer_id": 0}, "usage")
    chk.err(c, "signal_msg", {"peer_id": 0, "text": "hi"}, "usage")
    chk.err(c, "set_bitrate", {"kbps": 0}, "usage")
    chk.err(c, "set_framerate", {"fps": 0}, "usage")
    chk.err(c, "set_video_profile", {"width": 0, "height": 0, "fps": 0},
            "usage")
    chk.err(c, "register", {"name": ""}, "usage")
    chk.err(c, "call", {}, "bad_request")
    chk.err(c, "call", {"peer_id": "1"}, "bad_request")
    chk.err(c, "call", {"peerId": 1}, "bad_request")
    chk.err(c, "register", {"port": 8888}, "bad_request")
    chk.err(c, "set_ice_transports", {"mode": "bogus"}, "bad_request")

    # ---- 设备 / not_in_call ----
    chk.err(c, "set_video_device", {"id": "nonsense"}, "device_not_found")
    chk.err(c, "get_video_device_capabilities", {"id": "nonsense"},
            "device_not_found")
    chk.err(c, "set_video_profile", {"width": 640, "height": 480, "fps": 1000},
            "unsupported_profile")
    chk.err(c, "set_audio_device", {"id": "nonsense"}, "device_not_found")
    chk.err(c, "set_audio_output_device", {"id": "nonsense"},
            "device_not_found")
    chk.err(c, "request_keyframe", {}, "not_in_call")
    chk.err(c, "set_bitrate", {"kbps": 500}, "not_in_call")
    chk.err(c, "set_framerate", {"fps": 15}, "not_in_call")
    chk.err(c, "set_degradation", {"mode": "balanced"}, "not_in_call")
    chk.err(c, "switch_ice", {"mode": "host"}, "not_in_call")
    chk.err(c, "reconnect", {}, "not_in_call")
    chk.err(c, "get_video_render", {"channel": "remote"}, "not_in_call")

    # ---- 断开 UI 阶段的登录，重新注册 ----
    chk.ok(a, "signal_disconnect", {}, event="signal_client.disconnected",
           timeout=10)
    chk.ok(b, "signal_disconnect", {}, event="signal_client.disconnected",
           timeout=10)
    ev = chk.ok(a, "register",
                {"name": "alpha", "server": "127.0.0.1", "port": PORT},
                event="signal_client.signed_in", timeout=10)
    alpha_id = int(ev.get("id", 0)) if ev else 0
    ev = chk.ok(b, "register",
                {"name": "beta", "server": "127.0.0.1", "port": PORT},
                event="signal_client.signed_in", timeout=10)
    beta_id = int(ev.get("id", 0)) if ev else 0
    chk.check("alpha/beta id", alpha_id > 0 and beta_id > 0,
              f"{alpha_id}/{beta_id}")

    # 重名 -> signal_client.error name_taken；随后 C 注册 gamma
    chk.ok(c, "register",
           {"name": "alpha", "server": "127.0.0.1", "port": PORT},
           event="signal_client.error", field="code", value="name_taken",
           timeout=10)
    ev = chk.ok(c, "register",
                {"name": "gamma", "server": "127.0.0.1", "port": PORT},
                event="signal_client.signed_in", timeout=10)
    gamma_id = int(ev.get("id", 0)) if ev else 0

    # ---- 查询类 happy ----
    chk.ok(a, "peer_connection_status", event="peer_connection_status",
           field="name", value="alpha")
    chk.ok(a, "get_roster", event="signal_client.roster")
    chk.ok(a, "get_ice_config", event="ice_config")
    chk.ok(a, "get_stats", event="stats")
    chk.ok(a, "get_video_devices", event="video_devices")
    chk.ok(a, "get_video_status", event="video_params")
    chk.ok(a, "get_audio_devices", event="audio_devices")
    chk.ok(a, "get_audio_output_devices", event="audio_output_devices")
    chk.ok(a, "get_audio_status", event="audio_status")
    chk.ok(a, "get_audio_config", event="audio_config")

    # ---- 空闲设置 happy ----
    chk.ok(a, "set_ice_transports", {"mode": "host"}, event="ice_config",
           field="mode", value="host")
    chk.ok(a, "set_video_device", {"id": "synthetic"}, event="video_device",
           field="result", value="success")
    chk.ok(a, "get_video_device_capabilities", {"id": "synthetic"},
           event="video_device_capabilities")
    chk.ok(a, "set_video_profile", {"width": 640, "height": 480, "fps": 30},
           event="video_profile", field="result", value="success")
    chk.ok(a, "video_on", {}, event="video.state", field="enabled", value=True)
    chk.ok(a, "get_video_render", {"channel": "local"}, event="video_render",
           field="channel", value="local")
    chk.ok(a, "video_off", {}, event="video.state", field="enabled",
           value=False)
    # 风暴：空闲反复开关视频。
    for _ in range(4):
        chk.ok(a, "video_on", {})
        chk.ok(a, "video_off", {})
    chk.ok(a, "audio_on", {}, event="audio_switched", field="result",
           value="success")
    chk.ok(a, "get_audio_status", event="audio_status", field="enabled",
           value=True)
    chk.ok(a, "audio_off", {}, event="audio_switched", field="enabled",
           value=False)
    def speaker_check(cmd, params, field, value):
        # 硬停/静音依赖具体 sink；有的 sink 不支持（无事件或 result=failed）。
        # 这里保证接口受理 + 有事件时 result 合法，硬件成功由 audio_render_test 覆盖。
        res = a.request(cmd, params)
        ev = a.poll_event("speaker_state", timeout=3)
        if ev is None:
            chk.check(f"{cmd} accepted (无 speaker_state，sink 不支持)",
                      res is not None and res.get("ok") is True, str(res))
            return
        chk.check(f"{cmd} speaker_state",
                  res is not None and res.get("ok") is True and
                  ev.get("result") in ("success", "failed"), str(ev))
        if ev.get("result") == "success":
            chk.check(f"{cmd} value", ev.get(field) == value, str(ev))

    speaker_check("speaker_off", {}, "enabled", False)
    speaker_check("speaker_on", {}, "enabled", True)
    speaker_check("speaker_mute", {"muted": True}, "muted", True)
    speaker_check("speaker_mute", {"muted": False}, "muted", False)
    chk.ok(a, "set_audio_processing", {"flag": "aec", "enabled": True},
           event="audio_processing")
    chk.ok(a, "set_audio_config", {"key": "mic_muted", "value": "on"},
           event="audio_config")
    chk.ok(a, "set_audio_config", {"key": "mic_muted", "value": "off"},
           event="audio_config")
    chk.ok(a, "set_audio_config", {"key": "speaker_volume", "value": "50"},
           event="audio_config")
    ev = chk.ok(a, "get_audio_devices", event="audio_devices")
    audio_dev = ""
    if ev is not None:
        for dev in ev.get("devices", []):
            if dev.get("available") in ("yes", "unknown") and dev.get("id"):
                audio_dev = dev["id"]
                break
    if audio_dev:
        chk.ok(a, "set_audio_device", {"id": audio_dev},
               event="audio_device", field="result", value="success")
    chk.ok(a, "set_audio_output_device", {"id": "default"},
           event="audio_output_device", field="result", value="success")
    chk.ok(a, "set_video_stats", {"enabled": False})
    chk.ok(a, "set_audio_stats", {"enabled": False})

    # ---- 呼叫错误 ----
    chk.err(a, "call", {"peer_id": alpha_id}, "self_call")
    chk.err(a, "call", {"peer_id": 9999}, "peer_offline")
    chk.err(a, "leave", {}, "not_in_call")

    # ---- 建立通话（host） ----
    a.clear()
    b.clear()
    chk.ok(a, "audio_on", {})
    chk.ok(b, "audio_on", {})
    chk.ok(a, "call", {"peer_id": beta_id}, event="signal_client.local_sdp",
           timeout=10)
    if not wait_connected(a, b):
        chk.check("call connected", False, "not connected")
        return chk
    chk.check("call connected", True)
    wait_dc(a)
    wait_dc(b)
    chk.err(a, "call", {"peer_id": beta_id}, "already_in_call")

    time.sleep(1.0)
    ev = chk.ok(a, "get_stats", event="stats")
    if ev is not None:
        out_audio = [s for s in ev.get("outbound_rtp", [])
                     if s.get("kind") == "audio"]
        in_audio = [s for s in ev.get("inbound_rtp", [])
                    if s.get("kind") == "audio"]
        chk.check("stats outbound audio", bool(out_audio) and
                  out_audio[0].get("packets_sent", 0) > 0, str(out_audio)[:120])
        chk.check("stats inbound audio", bool(in_audio) and
                  in_audio[0].get("packets_received", 0) > 0,
                  str(in_audio)[:120])

    # ---- 视频（通话中） ----
    chk.ok(a, "video_on", {}, event="video_switched", field="result",
           value="success", timeout=20)
    time.sleep(0.8)
    ev = chk.ok(a, "get_stats", event="stats")
    if ev is not None:
        out_video = [s for s in ev.get("outbound_rtp", [])
                     if s.get("kind") == "video"]
        chk.check("stats outbound video", bool(out_video) and
                  out_video[0].get("packets_sent", 0) > 0, str(out_video)[:120])
    chk.ok(a, "set_bitrate", {"kbps": 800}, event="video_switched",
           field="result", value="success")
    chk.ok(a, "set_framerate", {"fps": 15}, event="video_switched",
           field="result", value="success")
    chk.ok(a, "set_degradation", {"mode": "balanced"},
           event="video_switched", field="result", value="success")
    chk.ok(a, "get_video_status", event="video_params", field="bitrate_kbps",
           value=800)
    chk.ok(a, "request_keyframe", {}, event="keyframe_requested",
           field="result", value="success")

    # ---- 数据通道 / 信令消息 ----
    chk.ok(a, "data_channel_msg", {"text": "json-dc"})
    ev = b.poll_event("data_channel_msg", "text", "json-dc", timeout=8)
    chk.check("B 收到 data_channel_msg", ev is not None)
    chk.ok(a, "signal_msg", {"peer_id": beta_id, "text": "json-sig"})
    ev = b.poll_event("signal_client.message", "text", "json-sig", timeout=8)
    chk.check("B 收到 signal_msg", ev is not None)

    # ---- 周期统计 ----
    chk.ok(a, "set_video_stats", {"enabled": True, "interval_ms": 500})
    v1 = a.poll_event("video_stats", timeout=10)
    v2 = a.poll_event("video_stats", timeout=10)
    chk.check("video_stats 周期推送", v1 is not None and v2 is not None and
              v2.get("frames_encoded", 0) >= v1.get("frames_encoded", 0),
              f"{v1 and v1.get('frames_encoded')} -> "
              f"{v2 and v2.get('frames_encoded')}")
    chk.ok(a, "set_video_stats", {"enabled": False})

    chk.ok(a, "set_audio_stats", {"enabled": True, "interval_ms": 500})
    s1 = a.poll_event("audio_stats", timeout=10)
    s2 = a.poll_event("audio_stats", timeout=10)
    chk.check("audio_stats 周期推送", s1 is not None and s2 is not None and
              s2.get("send", {}).get("packets_sent", 0) >=
              s1.get("send", {}).get("packets_sent", 0),
              f"{s1 and s1.get('send')} -> {s2 and s2.get('send')}")
    chk.ok(a, "set_audio_stats", {"enabled": False})

    # ---- ICE 切换 / 重连 ----
    chk.ok(a, "switch_ice", {"mode": "auto"}, event="ice_switched",
           field="result", value="success", timeout=25)
    chk.ok(a, "reconnect", {}, event="reconnected", field="result",
           value="success", timeout=25)

    # ---- 风暴：bitrate 刷屏 / 非法命令 / 双客户端 ----
    for i in range(20):
        chk.ok(a, "set_bitrate", {"kbps": 100 + i * 10})
    chk.ok(a, "get_video_status", event="video_params", field="bitrate_kbps",
           value=290)
    bad = 0
    for _ in range(100):
        res = a.request("no_such_cmd", {})
        if res is None or res.get("ok") is not False:
            bad += 1
    chk.check("100 条非法命令全部拒绝", bad == 0, f"bad={bad}")
    chk.ok(a, "peer_connection_status", event="peer_connection_status")

    a2 = connect_retry(SOCK_A)
    rid = a2.send_json("get_video_status")
    res = a2.wait_result(rid, timeout=8)
    chk.check("双客户端 command.result 定向", res is not None and
              res.get("ok") is True)
    leaked = [e for e in a.collect_events(0.5)
              if e.get("event") == "command.result" and e.get("id") == rid]
    chk.check("command.result 不广播给其他客户端", not leaked, str(leaked))
    a2.close()

    # ---- 风暴：call/leave 循环 ----
    for _ in range(3):
        a.clear()
        b.clear()
        chk.ok(a, "leave", {}, event="signal_client.call_ended", timeout=10)
        b.poll_event("signal_client.call_ended", timeout=10)
        time.sleep(0.4)
        chk.ok(a, "call", {"peer_id": beta_id},
               event="signal_client.local_sdp", timeout=10)
        if not wait_connected(a, b):
            chk.check("call/leave 循环 connected", False)
            break
        chk.check("call/leave 循环 connected", True)
        wait_dc(a)
    a.clear()
    b.clear()
    chk.ok(a, "leave", {}, event="signal_client.call_ended", timeout=10)
    b.poll_event("signal_client.call_ended", timeout=10)

    # ---- peer_busy：gamma 呼叫 beta，alpha 呼叫 gamma ----
    time.sleep(0.5)
    ev = chk.ok(c, "call", {"peer_id": beta_id},
                event="signal_client.local_sdp", timeout=10)
    if ev is not None and wait_connected(c, b):
        chk.check("gamma-beta connected", True)
        a.clear()
        wait_roster(a, "gamma", timeout=5)
        chk.err(a, "call", {"peer_id": gamma_id}, "peer_busy")
        c.clear()
        b.clear()
        chk.ok(c, "leave", {}, event="signal_client.call_ended", timeout=10)
    else:
        chk.check("gamma-beta connected", False)

    # ---- connect 错误 + quit（备用 daemon） ----
    chk.ok(c, "register",
           {"name": "dead", "server": "127.0.0.1", "port": PORT_DEAD},
           event="signal_client.error", field="code", value="connect",
           timeout=10)
    rid = c.send_json("quit")
    res = c.wait_result(rid, timeout=3)
    exited = False
    try:
        c_proc.wait(timeout=5)
        exited = True
    except subprocess.TimeoutExpired:
        exited = False
    chk.check("quit 回执", res is not None and res.get("ok") is True, str(res))
    chk.check("quit 进程退出", exited)

    return chk


def main():
    cleanup()
    os.makedirs(OUT_DIR, exist_ok=True)
    with open(ENV_FILE, "w") as f:
        f.write("ICE_TRANSPORTS=host\n")

    srv = subprocess.Popen(
        [SERVER, "--port", str(PORT), "--ping_interval", "2"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    wait_for_port(PORT)
    engines = []
    clients = []
    try:
        for sock, log in ((SOCK_A, "/tmp/wc_ui_logs_a"),
                          (SOCK_B, "/tmp/wc_ui_logs_b"),
                          (SOCK_C, "/tmp/wc_ui_logs_c")):
            engines.append(subprocess.Popen(
                [ENGINE, "--socket_path", sock, "--log_dir", log,
                 "--env_file", ENV_FILE],
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL))
        a = connect_retry(SOCK_A)
        b = connect_retry(SOCK_B)
        c = connect_retry(SOCK_C)
        clients = [a, b, c]

        ui_phase(a, b)
        chk = json_coverage(a, b, c, engines[2])
        if chk.failed:
            fail("JSON 接口覆盖失败 %d 项: %s" %
                 (len(chk.failed), ", ".join(chk.failed)))
        print(f"PASS: ui_console_test json coverage {chk.passed} checks")
    finally:
        for client in clients:
            client.close()
        for eng in engines:
            if eng.poll() is None:
                eng.terminate()
        srv.terminate()
        for eng in engines:
            try:
                eng.wait(timeout=5)
            except subprocess.TimeoutExpired:
                eng.kill()
        try:
            srv.wait(timeout=5)
        except subprocess.TimeoutExpired:
            srv.kill()
        cleanup()


if __name__ == "__main__":
    main()
