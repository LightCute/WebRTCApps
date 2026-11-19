#!/usr/bin/env python3
"""IPC 双通道测试：文本路径表征 + JSON 通道。

Task 1 只包含文本路径的表征用例（重构前后都必须通过）。
后续任务逐步加入 JSON 信封、参数映射、name 字段的用例。
"""
import json
import os
import socket
import subprocess
import sys
import time

_TEST_ROOT = os.path.dirname(os.path.abspath(__file__))
while not os.path.isdir(os.path.join(_TEST_ROOT, "common")):
    _TEST_ROOT = os.path.dirname(_TEST_ROOT)
sys.path.insert(0, _TEST_ROOT)

from common import paths  # noqa: E402

ENGINE = paths.ENGINE

SOCK = "/tmp/wc_json_test.sock"
LOG_DIR = "/tmp/wc_json_test_logs"


class Client:
    def __init__(self, sock_path):
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.sock.connect(sock_path)
        self.sock.settimeout(0.1)
        self.buf = b""
        self.pending = []

    def send(self, cmd):
        self.sock.sendall((cmd + "\n").encode())

    def send_raw(self, line):
        self.sock.sendall((line + "\n").encode())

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

    def poll_event(self, event, field=None, value=None, timeout=6.0):
        """读事件，未匹配的保留到 pending（避免吞掉后续断言需要的事件）。"""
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

    def close(self):
        self.sock.close()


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


def cleanup():
    for p in (SOCK,):
        if os.path.exists(p):
            os.unlink(p)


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


def test_peer_connection_status_name():
    server_bin = paths.SIGNAL_BIN
    sock = "/tmp/wc_json_name.sock"
    for p in (sock,):
        if os.path.exists(p):
            os.unlink(p)
    port = 9899
    srv = subprocess.Popen(
        [server_bin, "--port", str(port), "--ping_interval", "2"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    wait_for_port(port)
    eng = subprocess.Popen(
        [ENGINE, "--socket_path", sock, "--server", "127.0.0.1",
         "--port", str(port), "--log_dir", LOG_DIR],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    c = None
    try:
        c = connect_retry(sock)
        c.send_raw('{"id":1,"cmd":"register","params":{"name":"robot01",'
                   '"server":"127.0.0.1","port":%d}}' % port)
        if c.poll_event("command.result", "id", 1, timeout=5.0) is None:
            fail("register JSON 无回执")
        if c.poll_event("signal_client.signed_in", timeout=8.0) is None:
            fail("register 未 signed_in")
        c.send_raw('{"id":2,"cmd":"peer_connection_status"}')
        st = c.poll_event("peer_connection_status", timeout=3.0)
        if st is None or st.get("name") != "robot01" or st.get("signed_in") is not True:
            fail("peer_connection_status.name 缺失或错误: %r" % (st,))
    finally:
        if c is not None:
            c.close()
        eng.terminate()
        srv.terminate()
        try:
            eng.wait(timeout=5)
        except subprocess.TimeoutExpired:
            eng.kill()
        try:
            srv.wait(timeout=5)
        except subprocess.TimeoutExpired:
            srv.kill()
        if os.path.exists(sock):
            os.unlink(sock)


def main():
    cleanup()
    os.makedirs(LOG_DIR, exist_ok=True)
    eng = subprocess.Popen(
        [ENGINE, "--socket_path", SOCK, "--log_dir", LOG_DIR],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    c = None
    try:
        c = connect_retry(SOCK)

        # ===== 文本路径表征 =====
        c.send("video_on")
        if c.poll_event("video.state", "enabled", True) is None:
            fail("video_on 未收到 video.state{enabled:true}")

        c.send("call 0")
        if c.poll_event("ipc.error", "code", "usage") is None:
            fail("call 0 未回 usage")

        c.send("no_such_cmd")
        if c.poll_event("ipc.error", "code", "usage") is None:
            fail("未知命令未回 usage")

        # 自由文本里出现双空格：命令必须被识别并执行（而不是 usage 解析错误）
        c.send("data_channel_msg  hello")
        if c.poll_event("ipc.error", "code", "data_channel_not_open") is None:
            fail("data_channel_msg 双空格未被正确解析")

        # 设备名首尾空格 trim、内部空格保留，错误消息里能看出原值
        c.send("set_audio_device   No  Such Device XYZ  ")
        ev = c.poll_event("ipc.error", "code", "device_not_found")
        if ev is None or "No  Such Device XYZ" not in ev.get("msg", ""):
            fail("set_audio_device 空格处理不符合预期: %r" % (ev,))

        # ===== JSON 信封 =====
        c.send_raw('{"id":1,"cmd":"video_on"}')
        ev = c.poll_event("command.result", "id", 1, timeout=3.0)
        if ev is None or ev.get("ok") is not True or ev.get("cmd") != "video_on":
            fail("JSON 零参命令未回 ok 回执: %r" % (ev,))

        c.send_raw('{"id":"abc","cmd":"no_such_cmd"}')
        ev = c.poll_event("command.result", "id", "abc", timeout=3.0)
        if ev is None or ev.get("ok") is not False or ev.get("code") != "unknown_command":
            fail("未知 JSON 命令未回 unknown_command: %r" % (ev,))

        c.send_raw('{bad json')
        ev = c.poll_event("command.result", "code", "bad_json", timeout=3.0)
        if ev is None or ev.get("ok") is not False:
            fail("坏 JSON 未回 bad_json: %r" % (ev,))

        c.send_raw('{"cmd":123}')
        ev = c.poll_event("command.result", "code", "bad_request", timeout=3.0)
        if ev is None:
            fail("cmd 非字符串未回 bad_request")

        c.send_raw('{"cmd":"video_on","params":{"x":1}}')
        ev = c.poll_event("command.result", "code", "bad_request", timeout=3.0)
        if ev is None:
            fail("零参命令带 params 未回 bad_request")

        # 回执只发给请求方
        b = connect_retry(SOCK)
        try:
            c.send_raw('{"id":2,"cmd":"video_on"}')
            if c.poll_event("command.result", "id", 2, timeout=3.0) is None:
                fail("请求方未收到 command.result")
            if b.poll_event("command.result", "id", 2, timeout=1.0) is not None:
                fail("command.result 被广播给了其他客户端")
        finally:
            b.close()

        # ===== JSON 参数映射 =====
        c.send("set_video_device synthetic")  # 文本路径，固定测试设备
        c.poll_event("video_device", "id", "synthetic", timeout=3.0)

        c.send_raw('{"id":10,"cmd":"set_video_profile",'
                   '"params":{"width":640,"height":480,"fps":30}}')
        ev = c.poll_event("command.result", "id", 10, timeout=3.0)
        if ev is None or ev.get("ok") is not True:
            fail("set_video_profile 参数映射失败: %r" % (ev,))
        if c.poll_event("video_profile", "width", 640, timeout=3.0) is None:
            fail("set_video_profile 未产生 video_profile")

        c.send_raw('{"id":11,"cmd":"call","params":{"peer_id":0}}')
        ev = c.poll_event("command.result", "id", 11, timeout=3.0)
        if ev is None or ev.get("code") != "usage":
            fail("call peer_id=0 未复用 usage 校验: %r" % (ev,))

        c.send_raw('{"id":12,"cmd":"set_bitrate","params":{"kbps":"fast"}}')
        ev = c.poll_event("command.result", "id", 12, timeout=3.0)
        if ev is None or ev.get("code") != "bad_request":
            fail("set_bitrate 类型错误未回 bad_request: %r" % (ev,))

        c.send_raw('{"id":13,"cmd":"call","params":{"peerId":1}}')
        ev = c.poll_event("command.result", "id", 13, timeout=3.0)
        if ev is None or ev.get("code") != "bad_request":
            fail("未知字段未回 bad_request: %r" % (ev,))

        c.send_raw('{"id":14,"cmd":"register","params":{"port":8888}}')
        ev = c.poll_event("command.result", "id", 14, timeout=3.0)
        if ev is None or ev.get("code") != "bad_request":
            fail("port 缺 server 未回 bad_request: %r" % (ev,))

        c.send_raw('{"id":15,"cmd":"set_audio_device",'
                   '"params":{"id":"No  Such Device XYZ"}}')
        ev = c.poll_event("command.result", "id", 15, timeout=3.0)
        if ev is None or ev.get("code") != "device_not_found" or \
                "No  Such Device XYZ" not in ev.get("msg", ""):
            fail("设备名空格未原样传递: %r" % (ev,))

        c.send_raw('{"id":16,"cmd":"data_channel_msg","params":{"text":""}}')
        ev = c.poll_event("command.result", "id", 16, timeout=3.0)
        if ev is None or ev.get("code") != "data_channel_not_open":
            fail("空文本被误判为参数错误: %r" % (ev,))

        c.send_raw('{"id":17,"cmd":"set_video_stats","params":{"enabled":true}}')
        ev = c.poll_event("command.result", "id", 17, timeout=3.0)
        if ev is None or ev.get("ok") is not True:
            fail("onoff(bool) 映射失败: %r" % (ev,))

        c.send_raw('{"id":18,"cmd":"speaker_mute","params":{"muted":"off"}}')
        ev = c.poll_event("command.result", "id", 18, timeout=3.0)
        if ev is None or ev.get("ok") is not True:
            fail("onoff(string) 映射失败: %r" % (ev,))

        c.send_raw('{"id":19,"cmd":"switch_ice","params":{"mode":"bogus"}}')
        ev = c.poll_event("command.result", "id", 19, timeout=3.0)
        if ev is None or ev.get("code") != "bad_request":
            fail("enum 非法值未回 bad_request: %r" % (ev,))

        c.send_raw('{"id":20,"cmd":"switch_ice","params":{"mode":"relay"}}')
        ev = c.poll_event("command.result", "id", 20, timeout=3.0)
        if ev is None or ev.get("code") != "not_in_call":
            fail("enum 合法值未到达 Dispatch: %r" % (ev,))

        # ---- usage 边界（文本通道） ----
        for line, label in (
                ("speaker_mute bogus", "speaker_mute 非法值"),
                ("speaker_mute", "speaker_mute 缺参"),
                ("get_video_render bogus", "get_video_render 非法 channel"),
                ("set_audio_output_device", "set_audio_output_device 缺参"),
        ):
            c.send(line)
            ev = c.poll_event("ipc.error", "code", "usage", timeout=3.0)
            if ev is None:
                fail(f"{label} 未回 usage")
        print("PASS: ipc_json_test (usage edges)")

        print("PASS: ipc_json_test (text + json envelope + params)")
    finally:
        if c is not None:
            c.close()
        eng.terminate()
        try:
            eng.wait(timeout=5)
        except subprocess.TimeoutExpired:
            eng.kill()
        cleanup()

    test_peer_connection_status_name()
    print("PASS: ipc_json_test (peer_connection_status.name)")


if __name__ == "__main__":
    main()
