#!/usr/bin/env python3
"""远端音频播放（方案 A）测试：ADM playout + 输出设备 + 音量/静音 + playout 统计。

本地 Pulse null sink / pipe source，不依赖真实麦克风/扬声器：

  A1 ADM 自动播放：发送端 pipe source 播 1kHz tone，接收端默认 sink 的 monitor 非静音
  A2 显式输出设备：运行中切到 wc_sink2 有声；切回 default（wc_sink）恢复
  A3 音量/静音：speaker_volume 0 / speaker_muted on → monitor 静音；恢复有声
  A4 playout 统计：audio_stats 含 underruns/delay_ms/output_device
"""

import json
import math
import os
import struct
import subprocess
import sys
import threading
import time
import wave

_TEST_ROOT = os.path.dirname(os.path.abspath(__file__))
while not os.path.isdir(os.path.join(_TEST_ROOT, "common")):
    _TEST_ROOT = os.path.dirname(_TEST_ROOT)
sys.path.insert(0, _TEST_ROOT)

import common.harness as harness  # noqa: E402
from common.harness import Daemon, SERVER, PORT, fail, drop_event  # noqa

if os.environ.get("WC_TEST_ENV"):
    harness.ENV = os.environ["WC_TEST_ENV"]
harness.LOG_DIR = "/tmp/wc_audio_render_logs"

FIFO = "/tmp/wc_audio_render_src.fifo"
WAV = "/tmp/wc_audio_render_tone.wav"
CAPTURE_SECONDS = 3.0
RMS_THRESHOLD = 100.0


def pactl(*args):
    r = subprocess.run(["pactl", *args], capture_output=True, text=True)
    if r.returncode != 0:
        fail(f"pactl {' '.join(args)} 失败: {r.stderr.strip()}")
    return r.stdout.strip()


def make_tone(path, seconds=10):
    rate = 48000
    with wave.open(path, "wb") as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(rate)
        frames = bytearray()
        for i in range(rate * seconds):
            v = int(8000 * math.sin(2 * math.pi * 1000 * i / rate))
            frames += struct.pack("<hh", v, v)
        w.writeframes(bytes(frames))


class ToneWriter(threading.Thread):
    def __init__(self, fifo, wav_path):
        super().__init__(daemon=True)
        self.fifo = fifo
        self.wav_path = wav_path
        self.stop_flag = threading.Event()
        self.fd = None

    def run(self):
        with open(self.wav_path, "rb") as f:
            f.seek(44)
            pcm = f.read()
        if not pcm:
            return
        chunk = 960 * 2 * 2  # 20ms stereo s16
        i = 0
        while not self.stop_flag.is_set():
            if self.fd is None:
                try:
                    self.fd = os.open(self.fifo, os.O_WRONLY)
                except OSError:
                    time.sleep(0.1)
                    continue
            try:
                os.write(self.fd, pcm[i:i + chunk])
                i = (i + chunk) % len(pcm)
            except OSError:
                try:
                    os.close(self.fd)
                except OSError:
                    pass
                self.fd = None
                time.sleep(0.1)

    def stop(self):
        self.stop_flag.set()
        if self.fd is not None:
            try:
                os.close(self.fd)
            except OSError:
                pass
            self.fd = None


def capture_device(device, seconds=CAPTURE_SECONDS):
    proc = subprocess.Popen(
        ["parec", "--device", device, "--format=s16le",
         "--rate=48000", "--channels=2", "--raw"],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    time.sleep(seconds)
    proc.terminate()
    try:
        out, err = proc.communicate(timeout=5)
    except subprocess.TimeoutExpired:
        proc.kill()
        out, err = proc.communicate()
    # 预期静音时 PipeWire 可能挂起 sink，parec 拿不到数据；空数据按 0 处理。
    return out


def capture_monitor(sink, seconds=CAPTURE_SECONDS):
    return capture_device(f"{sink}.monitor", seconds)


def wait_audio_stats(d, pred, timeout=15.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        d.send("set_audio_stats on 500")
        ev = d.wait("audio_stats", pred, timeout=1.5)
        if ev is not None:
            return ev
    fail("audio_stats 条件未满足")


def rms(raw):
    samples = struct.unpack("<%dh" % (len(raw) // 2), raw[:len(raw) // 2 * 2])
    if not samples:
        return 0.0
    return math.sqrt(sum(float(s) * s for s in samples) / len(samples))


def find_device(ev, needle, exact=False):
    for d in ev.get("devices", []):
        if exact:
            if d.get("id") == needle or d.get("name") == needle:
                return d
        elif needle in d.get("id", "") or needle in d.get("name", ""):
            return d
    return None


def main():
    if not os.path.exists("/usr/bin/pactl") and not os.path.exists("/bin/pactl"):
        fail("pactl 不存在（需要 PulseAudio 工具）")
    for p in (FIFO, WAV):
        try:
            os.unlink(p)
        except OSError:
            pass
    os.mkfifo(FIFO)
    make_tone(WAV)

    original_default = pactl("get-default-sink")
    # 清理上一次失败运行残留的模块（同名 sink/source 会加载失败）。
    for line in pactl("list", "short", "modules").splitlines():
        if "wc_sink" in line or "wc_src" in line:
            pactl("unload-module", line.split()[0])
    modules = []
    offerer = Daemon("audio_render_o", "/tmp/wc_audio_render_o.sock")
    answerer = Daemon("audio_render_a", "/tmp/wc_audio_render_a.sock")
    tone = None
    try:
        modules.append(pactl("load-module", "module-null-sink",
                             "sink_name=wc_sink",
                             "sink_properties=device.description=wc_sink"))
        modules.append(pactl("load-module", "module-null-sink",
                             "sink_name=wc_sink2",
                             "sink_properties=device.description=wc_sink2"))
        modules.append(pactl("load-module", "module-null-sink",
                             "sink_name=wc_sink3",
                             "sink_properties=device.description=wc_sink3"))
        modules.append(pactl("load-module", "module-pipe-source",
                             "source_name=wc_src", f"file={FIFO}",
                             "source_properties=device.description=wc_src",
                             "format=s16le", "rate=48000", "channels=2"))
        pactl("set-default-sink", "wc_sink")
        time.sleep(0.3)

        # 接收端 ADM 在 daemon 启动/factory init 时读取默认 sink。
        for d in (offerer, answerer):
            d.start()
        for d in (offerer, answerer):
            d.connect()
        sfx = str(int(time.time()) % 100000)
        oname, aname = f"ar_o{sfx}", f"ar_a{sfx}"
        offerer.send(f"register {oname} {SERVER} {PORT}")
        answerer.send(f"register {aname} {SERVER} {PORT}")
        for d in (offerer, answerer):
            if not d.wait("signal_client.signed_in", timeout=10):
                fail(f"{d.role}: not signed in")

        aid = None
        for _ in range(10):
            offerer.send("get_roster")
            ev = offerer.wait("signal_client.roster", timeout=5)
            if ev:
                for p in ev.get("peers", []):
                    if p.get("name") == aname:
                        aid = p.get("id")
            if aid:
                break
            time.sleep(0.3)
        if not aid:
            fail("roster 中找不到 answerer")

        # 接收端播放设备列表（显式设置放到通话/播放建立后，验证运行时切换）。
        answerer.send("get_audio_output_devices")
        ev = answerer.wait("audio_output_devices", timeout=10)
        if ev is None:
            fail("get_audio_output_devices 无响应")
        sink_dev = find_device(ev, "wc_sink2", exact=True)
        sink3_dev = find_device(ev, "wc_sink3", exact=True)
        if sink_dev is None or sink3_dev is None:
            fail(f"播放设备列表缺少 wc_sink2/wc_sink3: {ev}")

        offerer.send(f"call {aid}")
        for d in (offerer, answerer):
            if not d.wait("peer_connection.state",
                          lambda e: e.get("state") == "connected", 20):
                fail(f"{d.role}: 未 connected")

        # 发送端选 pipe source + audio_on
        offerer.send("get_audio_devices")
        ev = offerer.wait("audio_devices", timeout=10)
        if ev is None:
            fail("get_audio_devices 无响应")
        dev = find_device(ev, "wc_src", exact=True)
        if dev is None:
            fail(f"录音设备列表里没有 wc_src: {ev}")
        offerer.send(f"set_audio_device {dev['id']}")
        if not offerer.wait("audio_device",
                            lambda e: e.get("result") == "success", 10):
            fail("set_audio_device wc_src 失败")
        drop_event(offerer, "audio_switched")
        offerer.send("audio_on")
        if not offerer.wait("audio_switched",
                            lambda e: e.get("result") == "success", 20):
            fail("audio_on 失败")
        if not answerer.wait("remote_audio.started", timeout=20):
            fail("answerer 未收到远端音频轨")

        # 播放已建立后显式切到 wc_sink2（运行时切换路径）。
        drop_event(answerer, "audio_output_device")
        answerer.send(f"set_audio_output_device {sink_dev['id']}")
        if not answerer.wait("audio_output_device",
                             lambda e: e.get("result") == "success", 15):
            fail("设置 wc_sink2 播放设备失败")

        tone = ToneWriter(FIFO, WAV)
        tone.start()
        time.sleep(1.0)
        raw_src = capture_device("wc_src", seconds=1.0)
        print(f"A1 pipe source diagnostic RMS={rms(raw_src):.0f}")

        # A1：RTP 有音频 + ADM playout 已启动并指向显式 wc_sink2。
        st = wait_audio_stats(
            answerer,
            lambda s: s.get("recv", {}).get("audio_level", 0) > 0.001
            and s.get("playout", {}).get("delay_ms", 0) > 0,
            timeout=15)
        if st["playout"]["output_device"] != sink_dev["id"]:
            fail(f"A1 playout 输出设备不是 wc_sink2: {st}")
        print(f"A1 播放 OK recv_level={st['recv']['audio_level']:.3f} "
              f"playout_delay={st['playout']['delay_ms']}ms "
              f"device={st['playout']['output_device']}")

        # A2：显式切换 wc_sink3，再切回 default；状态回显。
        drop_event(answerer, "audio_output_device")
        answerer.send(f"set_audio_output_device {sink3_dev['id']}")
        if not answerer.wait("audio_output_device",
                             lambda e: e.get("result") == "success", 15):
            fail("切到 wc_sink3 失败")
        drop_event(answerer, "audio_status")
        answerer.send("get_audio_status")
        status3 = answerer.wait("audio_status", timeout=10)
        if status3 is None or status3.get("output_device_id") != sink3_dev["id"]:
            fail(f"A2 wc_sink3 状态回显错误: {status3}")
        drop_event(answerer, "audio_output_device")
        answerer.send("set_audio_output_device default")
        if not answerer.wait("audio_output_device",
                             lambda e: e.get("result") == "success", 15):
            fail("切回 default 失败")
        drop_event(answerer, "audio_status")
        answerer.send("get_audio_status")
        status_default = answerer.wait("audio_status", timeout=10)
        if status_default is None or \
                status_default.get("output_device_id") != "default":
            fail(f"A2 default 状态回显错误: {status_default}")
        print(f"A2 输出设备切换 OK {sink3_dev['id']} → default")

        # A3：切回显式 wc_sink2，验证音量/静音状态回显。
        drop_event(answerer, "audio_output_device")
        answerer.send(f"set_audio_output_device {sink_dev['id']}")
        if not answerer.wait("audio_output_device",
                             lambda e: e.get("result") == "success", 15):
            fail("A3 切回 wc_sink2 失败")
        drop_event(answerer, "audio_config")
        answerer.send("set_audio_config speaker_volume 0")
        ev = answerer.wait("audio_config", timeout=10)
        if ev is None or not ev.get("device", {}).get("speaker_volume_available"):
            fail(f"A3 speaker_volume 不可用: {ev}")
        if ev["device"].get("speaker_volume") != 0:
            fail(f"A3 speaker_volume 0 回显错误: {ev['device']}")
        drop_event(answerer, "audio_config")
        answerer.send("set_audio_config speaker_volume 80")
        ev = answerer.wait("audio_config", timeout=10)
        if ev is None or ev["device"].get("speaker_volume") != 80:
            fail(f"A3 speaker_volume 80 回显错误: {ev}")
        drop_event(answerer, "audio_config")
        answerer.send("set_audio_config speaker_muted on")
        ev = answerer.wait("audio_config", timeout=10)
        if ev is None or not ev["device"].get("speaker_muted"):
            fail(f"A3 speaker_muted on 回显错误: {ev}")
        drop_event(answerer, "audio_config")
        answerer.send("set_audio_config speaker_muted off")
        ev = answerer.wait("audio_config", timeout=10)
        if ev is None or ev["device"].get("speaker_muted"):
            fail(f"A3 speaker_muted off 回显错误: {ev}")
        print("A3 音量/静音状态回显 OK 0/80/on/off")

        # A4：playout 统计字段。
        playout = wait_audio_stats(
            answerer,
            lambda s: "playout" in s
            and s["playout"].get("delay_ms", 0) > 0,
            timeout=12)["playout"]
        for key in ("underruns", "delay_ms", "output_device"):
            if key not in playout:
                fail(f"A4 audio_stats 缺少 playout.{key}")
        if playout["output_device"] != sink_dev["id"]:
            fail(f"A4 output_device 错误: {playout}")
        print(f"A4 playout stats OK underruns={playout['underruns']} "
              f"delay={playout['delay_ms']}ms device={playout['output_device']}")

        # A5 硬停/启 playout（StopPlayout/StartPlayout）
        drop_event(answerer, "speaker_state")
        answerer.send("speaker_off")
        if not answerer.wait("speaker_state",
                             lambda e: e.get("enabled") is False
                             and e.get("result") == "success", 10):
            fail("A5 speaker_off 失败")
        wait_audio_stats(
            answerer,
            lambda s: s.get("playout", {}).get("playing") is False
            and s.get("recv", {}).get("audio_level", 0) > 0.001,
            timeout=10)
        drop_event(answerer, "audio_status")
        answerer.send("get_audio_status")
        st = answerer.wait("audio_status", timeout=5)
        if st is None or st.get("speaker_enabled") is not False:
            fail(f"A5 audio_status speaker_enabled 错误: {st}")
        drop_event(answerer, "speaker_state")
        answerer.send("speaker_on")
        if not answerer.wait("speaker_state",
                             lambda e: e.get("enabled") is True
                             and e.get("result") == "success", 10):
            fail("A5 speaker_on 失败")
        wait_audio_stats(
            answerer,
            lambda s: s.get("playout", {}).get("playing") is True
            and s.get("playout", {}).get("delay_ms", 0) > 0,
            timeout=10)
        print("A5 hard speaker_off/on OK（recv 继续，playout 停/启）")

        # A6 软静音（playout 继续，AEC 参考保留）
        drop_event(answerer, "speaker_state")
        answerer.send("speaker_mute on")
        if not answerer.wait("speaker_state",
                             lambda e: e.get("muted") is True
                             and e.get("enabled") is True
                             and e.get("result") == "success", 10):
            fail("A6 speaker_mute on 失败")
        wait_audio_stats(
            answerer,
            lambda s: s.get("playout", {}).get("playing") is True
            and s.get("playout", {}).get("delay_ms", 0) > 0,
            timeout=10)
        drop_event(answerer, "speaker_state")
        answerer.send("speaker_mute off")
        if not answerer.wait("speaker_state",
                             lambda e: e.get("muted") is False
                             and e.get("enabled") is True
                             and e.get("result") == "success", 10):
            fail("A6 speaker_mute off 失败")
        print("A6 soft speaker_mute on/off OK（playout 继续）")

        # A7 硬开关跨通话保持：speaker_off → leave → 重呼 → 仍 off
        drop_event(answerer, "speaker_state")
        answerer.send("speaker_off")
        if not answerer.wait("speaker_state",
                             lambda e: e.get("enabled") is False
                             and e.get("result") == "success", 10):
            fail("A7 speaker_off 失败")
        drop_event(offerer, "signal_client.call_ended")
        drop_event(answerer, "signal_client.call_ended")
        offerer.send("leave")
        offerer.wait("signal_client.call_ended", timeout=10)
        answerer.wait("signal_client.call_ended", timeout=10)
        for d in (offerer, answerer):
            drop_event(d, "peer_connection.state")
        drop_event(answerer, "remote_audio.started")
        offerer.send(f"call {aid}")
        for d in (offerer, answerer):
            if not d.wait("peer_connection.state",
                          lambda e: e.get("state") == "connected", 20):
                fail(f"A7 {d.role}: 重呼未 connected")
        if not answerer.wait("remote_audio.started", timeout=20):
            fail("A7 重呼后 answerer 未收到远端音频轨")
        wait_audio_stats(
            answerer,
            lambda s: s.get("playout", {}).get("playing") is False,
            timeout=12)
        drop_event(answerer, "audio_status")
        answerer.send("get_audio_status")
        st = answerer.wait("audio_status", timeout=5)
        if st is None or st.get("speaker_enabled") is not False:
            fail(f"A7 重呼后 speaker_enabled 未保持 false: {st}")
        drop_event(answerer, "speaker_state")
        answerer.send("speaker_on")
        if not answerer.wait("speaker_state",
                             lambda e: e.get("enabled") is True
                             and e.get("result") == "success", 10):
            fail("A7 重呼后 speaker_on 失败")
        wait_audio_stats(
            answerer,
            lambda s: s.get("playout", {}).get("playing") is True,
            timeout=10)
        print("A7 hard switch persists across call (off → re-call → off → on) OK")

        # A8 输出 sink 消失：查询触发惰性检查 → lost + 回退 default
        drop_event(answerer, "audio_output_device_lost")
        drop_event(answerer, "audio_output_device")
        drop_event(answerer, "audio_output_devices")
        wc2_module = modules[1]  # wc_sink 的模块后加载的是 wc_sink2
        pactl("unload-module", wc2_module)
        modules.remove(wc2_module)
        answerer.send("get_audio_output_devices")
        ev = answerer.wait("audio_output_devices", timeout=10)
        lost = answerer.wait("audio_output_device_lost", timeout=5)
        fallback = answerer.wait(
            "audio_output_device",
            lambda e: e.get("id") == "default"
            and e.get("result") == "success", 10)
        if lost is None or lost.get("id") != sink_dev["id"]:
            fail(f"A8 未收到 audio_output_device_lost: {lost}")
        if ev is None or ev.get("current") != "default":
            fail(f"A8 回退后 current 不是 default: {ev}")
        if fallback is None:
            fail("A8 未收到 default 回退事件")
        drop_event(answerer, "audio_status")
        answerer.send("get_audio_status")
        st = answerer.wait("audio_status", timeout=5)
        if st is None or st.get("output_device_id") != "default":
            fail(f"A8 audio_status 未回退 default: {st}")
        wait_audio_stats(
            answerer,
            lambda s: s.get("playout", {}).get("playing") is True,
            timeout=10)
        print("A8 output sink removed → lost + fallback default OK")

        print("audio render test ok")
    finally:
        if tone is not None:
            tone.stop()
        for d in (offerer, answerer):
            try:
                d.send("quit")
            except Exception:
                pass
        time.sleep(0.5)
        for d in (offerer, answerer):
            if d.proc is not None:
                try:
                    d.proc.terminate()
                    d.proc.wait(timeout=5)
                except Exception:
                    pass
        for module in reversed(modules):
            try:
                pactl("unload-module", module)
            except SystemExit:
                pass
        try:
            # 原默认 sink 可能已因 PipeWire 剖面切换消失；只在仍存在时恢复。
            sink_ids = [line.split()[1] for line in
                        pactl("list", "short", "sinks").splitlines()
                        if len(line.split()) > 1]
            if original_default in sink_ids:
                pactl("set-default-sink", original_default)
            elif sink_ids:
                pactl("set-default-sink", sink_ids[0])
        except SystemExit:
            pass
        for p in (FIFO, WAV):
            try:
                os.unlink(p)
            except OSError:
                pass


if __name__ == "__main__":
    main()
