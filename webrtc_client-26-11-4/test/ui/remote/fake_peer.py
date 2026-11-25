"""远端设备控制测试用的“假对端”。

FakeAgent：挂在某个 daemon 上，模拟板卡 UI agent（解析 rc 请求、执行现有
IPC 命令、回 rc 回执）。用于测 PC UI controller。
FakeController：挂在某个 daemon 上，模拟 PC UI controller（发 rc 请求并等回执）。
用于测板卡 UI agent。
"""

import json
import threading
import time

OPS = {
    "video.on": "video_on",
    "video.off": "video_off",
    "audio.on": "audio_on",
    "audio.off": "audio_off",
    "video.bitrate": "set_bitrate",
    "video.framerate": "set_framerate",
    "video.degradation": "set_degradation",
    "video.keyframe": "request_keyframe",
    "audio.volume": "set_audio_config",
    "audio.speaker_mute": "speaker_mute",
    "audio.mic_mute": "set_audio_config",
    "audio.speaker_power": "speaker_enabled",
    "audio.processing": "set_audio_processing",
}

SIMPLE_OPS = ("video.device", "video.profile", "audio.in", "audio.out")


def parse_rc(text):
    try:
        obj = json.loads(text)
    except (TypeError, ValueError):
        return None
    rc = obj.get("rc")
    return rc if isinstance(rc, dict) else None


def rc_text(rc):
    return json.dumps({"rc": rc}, separators=(",", ":"))


class FakeAgent:
    def __init__(self, daemon, mode="ok"):
        self.d = daemon
        self.mode = mode
        self._stop = threading.Event()
        self._thread = threading.Thread(target=self._loop, daemon=True)
        self._thread.start()

    def stop(self):
        self._stop.set()
        self._thread.join(timeout=2)

    def _loop(self):
        while not self._stop.is_set():
            ev = self.d.wait("data_channel_msg", timeout=0.2)
            if ev is None:
                continue
            text = ev.get("text", "")
            rc = parse_rc(text)
            if rc is None or "op" not in rc:
                try:
                    robot = json.loads(text).get("robot")
                except (TypeError, ValueError):
                    robot = None
                if isinstance(robot, dict) and robot.get("type") in (
                        "move", "stop"):
                    self.d.send("data_channel_msg " + json.dumps(
                        {"robot": {"v": 1, "ack": robot.get("seq", 0),
                                   "ok": True, "serial": True}}))
                continue
            try:
                self._handle(rc)
            except Exception as exc:  # 测试辅助：不因单个请求静默死掉
                print("[fake_agent] handle error:", exc, flush=True)

    def _reply(self, rc_id, ok, code=None, msg=None, extra=None):
        if rc_id is None:
            return
        rc = {"v": 1, "id": rc_id, "ok": ok}
        if code:
            rc["code"] = code
        if msg:
            rc["msg"] = msg
        if extra:
            rc.update(extra)
        self.d.send("data_channel_msg " + rc_text(rc))

    def _drop(self, event):
        while self.d.wait(event, timeout=0.01) is not None:
            pass

    def _status(self):
        self._drop("video_params")
        self.d.send("get_video_status")
        video = self.d.wait("video_params", timeout=5) or {}
        self._drop("audio_status")
        self.d.send("get_audio_status")
        audio = self.d.wait("audio_status", timeout=5) or {}
        self._drop("audio_config")
        self.d.send("get_audio_config")
        config = self.d.wait("audio_config", timeout=5) or {}
        dev = config.get("device", {})
        proc = config.get("processing", {})
        return {
            "video_enabled": bool(video.get("enabled")),
            "video_device_id": video.get("device_id", ""),
            "video_device_name": video.get("device_name", ""),
            "width": video.get("capture_width", 0),
            "height": video.get("capture_height", 0),
            "fps": video.get("capture_fps", 0),
            "audio_enabled": bool(audio.get("enabled")),
            "audio_device_id": audio.get("device_id", ""),
            "audio_device_name": audio.get("device_name", ""),
            "audio_output_device_id": audio.get("output_device_id", ""),
            "audio_output_device_name": audio.get("output_device_name", ""),
            "bitrate_kbps": video.get("bitrate_kbps", 0),
            "encode_fps": video.get("fps", 0),
            "degradation": video.get("degradation", ""),
            "speaker_volume": dev.get("speaker_volume", 0),
            "speaker_muted": bool(dev.get("speaker_muted")),
            "mic_muted": bool(dev.get("mic_muted")),
            "speaker_enabled": bool(dev.get("speaker_enabled", True)),
            "aec": bool(proc.get("echo_canceller", {}).get("enabled", True)),
            "ns": bool(proc.get("noise_suppression", {}).get("enabled", True)),
            "agc": bool(proc.get("gain_controller1", {}).get("enabled", True)),
        }

    def _devices(self):
        self._drop("video_devices")
        self.d.send("get_video_devices")
        video = self.d.wait("video_devices", timeout=5) or {}
        self._drop("audio_devices")
        self.d.send("get_audio_devices")
        audio_in = self.d.wait("audio_devices", timeout=5) or {}
        self._drop("audio_output_devices")
        self.d.send("get_audio_output_devices")
        audio_out = self.d.wait("audio_output_devices", timeout=5) or {}
        return {
            "video_devices": [
                {
                    "id": d.get("id", ""),
                    "name": d.get("name", ""),
                    "synthetic": bool(d.get("synthetic")),
                    "width": d.get("width", 0),
                    "height": d.get("height", 0),
                    "fps": d.get("fps", 0),
                }
                for d in video.get("devices", [])
            ],
            "audio_in": [
                {
                    "id": d.get("id", ""),
                    "name": d.get("name", ""),
                    "available": d.get("available", "unknown"),
                    "hardware_sample_rate": d.get("hardware_sample_rate", 0),
                    "hardware_channels": d.get("hardware_channels", 0),
                    "default": bool(d.get("is_default")),
                }
                for d in audio_in.get("devices", [])
            ],
            "audio_out": [
                {
                    "id": d.get("id", ""),
                    "name": d.get("name", ""),
                    "available": d.get("available", "unknown"),
                    "hardware_sample_rate": d.get("hardware_sample_rate", 0),
                    "hardware_channels": d.get("hardware_channels", 0),
                    "default": bool(d.get("is_default")),
                }
                for d in audio_out.get("devices", [])
            ],
            "status": self._status(),
        }

    def _execute(self, op, params):
        if op == "video.device":
            self.d.send("set_video_device %s" % params.get("id", ""))
            self.d.wait("video_device", timeout=8)
        elif op == "video.profile":
            self.d.send("set_video_profile %d %d %d" %
                        (params.get("width", 0), params.get("height", 0),
                         params.get("fps", 0)))
            self.d.wait("video_profile", timeout=8)
        elif op == "audio.in":
            self.d.send("set_audio_device %s" % params.get("id", ""))
            self.d.wait("audio_device", timeout=8)
        elif op == "audio.out":
            self.d.send("set_audio_output_device %s" % params.get("id", ""))
            self.d.wait("audio_output_device", timeout=8)
        elif op == "video.on":
            self.d.send("video_on")
            self.d.wait("video.state", lambda e: e.get("enabled") is True,
                        timeout=15)
        elif op == "video.off":
            self.d.send("video_off")
            self.d.wait("video.state", lambda e: e.get("enabled") is False,
                        timeout=15)
        elif op == "audio.on":
            self.d.send("audio_on")
            self.d.wait("audio.state", lambda e: e.get("enabled") is True,
                        timeout=15)
        elif op == "audio.off":
            self.d.send("audio_off")
            self.d.wait("audio.state", lambda e: e.get("enabled") is False,
                        timeout=15)
        elif op == "video.bitrate":
            self._drop("video_switched")
            self.d.send("set_bitrate %d" % params.get("kbps", 0))
            self.d.wait("video_switched", timeout=8)
        elif op == "video.framerate":
            self._drop("video_switched")
            self.d.send("set_framerate %d" % params.get("fps", 0))
            self.d.wait("video_switched", timeout=8)
        elif op == "video.degradation":
            self._drop("video_switched")
            self.d.send("set_degradation %s" % params.get("mode", ""))
            self.d.wait("video_switched", timeout=8)
        elif op == "video.keyframe":
            self._drop("keyframe_requested")
            self.d.send("request_keyframe")
            self.d.wait("keyframe_requested", timeout=8)
        elif op == "audio.volume":
            self._drop("audio_config")
            self.d.send("set_audio_config speaker_volume %d" %
                        params.get("percent", 0))
            self.d.wait("audio_config", timeout=8)
        elif op == "audio.speaker_mute":
            self._drop("speaker_state")
            self.d.send("speaker_mute %s" %
                        ("on" if params.get("on") else "off"))
            self.d.wait("speaker_state", timeout=8)
        elif op == "audio.mic_mute":
            self._drop("audio_config")
            self.d.send("set_audio_config mic_muted %s" %
                        ("on" if params.get("on") else "off"))
            self.d.wait("audio_config", timeout=8)
        elif op == "audio.speaker_power":
            self._drop("speaker_state")
            self.d.send("speaker_on" if params.get("on") else "speaker_off")
            self.d.wait("speaker_state", timeout=8)
        elif op == "audio.processing":
            self._drop("audio_processing")
            self.d.send("set_audio_processing %s %s" %
                        (params.get("flag", "aec"),
                         "on" if params.get("on") else "off"))
            self.d.wait("audio_processing", timeout=8)

    def _handle(self, rc):
        rc_id = rc.get("id")
        op = rc.get("op")
        params = rc.get("params") or {}
        if self.mode == "drop":
            return
        if op == "hello":
            if self.mode == "unsupported":
                self._reply(rc_id, False, "unsupported_op", "no agent")
                return
            extra = {"proto": 1, "allowed": self.mode != "deny",
                     "caps": ["video", "audio"]}
            self._reply(rc_id, True, extra=extra)
            return
        if self.mode in ("deny", "deny_ops"):
            self._reply(rc_id, False, "denied", "remote control disabled")
            return
        if op == "list":
            self._reply(rc_id, True, extra=self._devices())
            return
        if op == "status":
            self._reply(rc_id, True, extra={"status": self._status()})
            return
        if op == "video.caps":
            formats = [{
                "pixel_format": "MJPG",
                "sizes": [{"width": 640, "height": 480, "fps": [30],
                           "selectable": True}],
            }]
            self._reply(rc_id, True, extra={
                "device_id": params.get("id", ""), "formats": formats})
            return
        if op not in OPS and op not in SIMPLE_OPS:
            self._reply(rc_id, False, "unsupported_op", "unknown op: %s" % op)
            return
        self._execute(op, params)
        self._reply(rc_id, True, extra={"status": self._status()})


class FakeController:
    def __init__(self, daemon):
        self.d = daemon
        self.next_id = 1

    def request(self, op, params=None, timeout=8):
        rc_id = self.next_id
        self.next_id += 1
        rc = {"v": 1, "id": rc_id, "op": op}
        if params:
            rc["params"] = params
        self.d.send("data_channel_msg " + rc_text(rc))

        def pred(ev):
            reply = parse_rc(ev.get("text", ""))
            return reply is not None and reply.get("id") == rc_id

        return self.d.wait("data_channel_msg", pred, timeout=timeout)

    def reply_of(self, event):
        return parse_rc(event.get("text", "")) if event else None
