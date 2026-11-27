#!/usr/bin/env python3
"""平板(controller) ↔ 手机(call)：一通电话跑完整旅程 + 少量独立语义用例。

J1 在主通话内连续测试所有功能；J2–J5 是必须独立建呼的语义用例。
"""

import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from android_device import Device  # noqa: E402

TABLET = os.environ.get("TABLET_SERIAL", "49FYD25218407327")
PHONE = os.environ.get("PHONE_SERIAL", "DNSYD23510501081")
NAME_A = "pad_pair"
NAME_B = "phone_pair"

results = []


def log(msg):
    print("[%s] %s" % (time.strftime("%H:%M:%S"), msg), flush=True)


def check(name, ok, detail=""):
    results.append((name, bool(ok)))
    print(("PASS " if ok else "FAIL ") + name + ((" | " + detail) if detail else ""),
          flush=True)


def finish():
    passed = sum(1 for _, ok in results if ok)
    print("\n== 结果: %d/%d PASS" % (passed, len(results)))
    for name, ok in results:
        if not ok:
            print("FAILED:", name)
    sys.exit(0 if passed == len(results) else 1)


def frames(st, key, field):
    return (st or {}).get(key, {}).get(field, 0) or 0


def audio(st, field):
    return (st or {}).get("audioStream", {}).get(field, 0) or 0


def peer_id(state, name):
    return next((p["id"] for p in (state or {}).get("roster", [])
                 if p["name"] == name), -1)


def ensure_connected():
    for d in (A, B):
        d.shell("run-as", "com.webrtc.console", "rm", "-f", "files/crash.log")
    sa = A.connect(NAME_A)
    sb = B.connect(NAME_B)
    check("J0 双端注册", bool(sa and sb
                              and sa.get("signaling") == "signed_in"
                              and sb.get("signaling") == "signed_in"),
          "a=%s b=%s" % (sa and sa.get("myId"), sb and sb.get("myId")))
    check("J0 角色/布局",
          (sa or {}).get("ui", {}).get("role") == "controller"
          and (sb or {}).get("ui", {}).get("role") == "call",
          "a=%s b=%s" % ((sa or {}).get("ui", {}).get("role"),
                         (sb or {}).get("ui", {}).get("role")))
    B.cmd(cmd="refresh")
    time.sleep(1)
    sb = B.state() or {}
    sa = A.state() or {}
    check("J0 名单互相可见",
          peer_id(sb, NAME_A) > 0 and peer_id(sa, NAME_B) > 0,
          str([p["name"] for p in sb.get("roster", [])]))
    profiles = sa.get("local", {}).get("video", {}).get("profiles", [])
    check("J0 档位含 480p/720p",
          any(p.startswith("480p") for p in profiles)
          and any(p.startswith("720p") for p in profiles),
          str([p for p in profiles[:8]]))
    # 用户列表不显示本机（UI 层）
    A.cmd(cmd="screen", value="config")
    time.sleep(0.8)
    texts = [t for t, _ in A.ui_dump()]
    own_visible = any(NAME_A in t for t in texts)
    check("J0 用户列表隐藏本机", not own_visible,
          str([t for t in texts if NAME_A in t][:2]))
    A.cmd(cmd="screen", value="video")
    time.sleep(0.5)


def start_call(caller, callee, caller_name, callee_name):
    caller.cmd(cmd="refresh")
    time.sleep(0.8)
    pid = peer_id(caller.state() or {}, callee_name)
    if pid <= 0:
        log("start_call: %s 名单里没有 %s" % (caller.label, callee_name))
        return False
    caller.cmd(cmd="call", peer=pid)
    st = callee.wait(lambda s: s.get("call", {}).get("state") == "incoming",
                     timeout=12, label="incoming")
    if not st or st.get("call", {}).get("state") != "incoming":
        return False
    callee.cmd(cmd="answer")
    ca = caller.wait(lambda s: s.get("call", {}).get("state") == "connected",
                     timeout=12, label="caller connected")
    cb = callee.wait(lambda s: s.get("call", {}).get("state") == "connected",
                     timeout=12, label="callee connected")
    return bool(ca and cb)


def stop_call(*devices):
    for d in devices:
        d.cmd(cmd="hangup")
    time.sleep(1)


def journey():
    log("=== J1 单通话完整旅程 ===")
    if not start_call(A, B, NAME_A, NAME_B):
        check("J1 建立通话", False, "呼叫失败")
        return
    check("J1 建立通话", True)

    A.cmd(cmd="video_profile", width=640, height=480, fps=30)
    A.cmd(cmd="video_on")
    sb = B.wait(lambda s: frames(s, "inbound", "framesDecoded") > 5,
                timeout=12, label="B in")
    check("J1 手机收到平板视频", frames(sb, "inbound", "framesDecoded") > 5,
          str((sb or {}).get("inbound")))
    check("J1 手机画面非黑", (B.luma() or 0) > 16)

    B.cmd(cmd="video_profile", width=640, height=480, fps=30)
    B.cmd(cmd="video_on")
    sa = A.wait(lambda s: frames(s, "inbound", "framesDecoded") > 5
                and frames(s, "outbound", "framesEncoded") > 5,
                timeout=20, label="A both")
    sb = B.wait(lambda s: frames(s, "inbound", "framesDecoded") > 5
                and frames(s, "outbound", "framesEncoded") > 5,
                timeout=20, label="B both")
    check("J1 并发开视频双向出流",
          frames(sa, "inbound", "framesDecoded") > 5
          and frames(sb, "inbound", "framesDecoded") > 5,
          "a=%s b=%s" % ((sa or {}).get("inbound"), (sb or {}).get("inbound")))
    # 手机侧：PiP 可见、主画面有画面（不止解码帧）
    time.sleep(1)
    sb = B.state() or {}
    bui = sb.get("ui", {})
    brect = (bui.get("pipRect") or "0,0,0,0").split(",")
    check("J1 手机 PiP 可见",
          bui.get("pipVisible") is True and len(brect) == 4
          and int(brect[2]) > 0, str(bui.get("pipVisible")) + " " + str(bui.get("pipRect")))
    check("J1 手机主画面非黑", (B.luma() or 0) > 16, "luma=%s" % B.luma())

    A.cmd(cmd="video_profile", width=1280, height=720, fps=30)
    sb = B.wait(lambda s: s.get("inbound", {}).get("width") == 1280,
                timeout=25, label="B 720p")
    check("J1 切档位生效", (sb or {}).get("inbound", {}).get("width") == 1280,
          str((sb or {}).get("inbound")))

    A.cmd(cmd="audio_on")
    B.cmd(cmd="audio_on")
    sa = A.wait(lambda s: audio(s, "inPackets") > 20, timeout=15, label="A audio")
    sb = B.wait(lambda s: audio(s, "inPackets") > 20, timeout=15, label="B audio")
    check("J1 双向音频", audio(sa, "inPackets") > 20 and audio(sb, "inPackets") > 20,
          "a=%s b=%s" % ((sa or {}).get("audioStream"), (sb or {}).get("audioStream")))

    B.cmd(cmd="audio_off")
    time.sleep(4)
    s1a, s1b = A.state() or {}, B.state() or {}
    time.sleep(4)
    s2a, s2b = A.state() or {}, B.state() or {}
    b_out = audio(s2b, "outPackets") - audio(s1b, "outPackets")
    a_in = audio(s2a, "inPackets") - audio(s1a, "inPackets")
    a_out = audio(s2a, "outPackets") - audio(s1a, "outPackets")
    check("J1 关闭方停止发送", b_out <= 5, "delta=%d" % b_out)
    check("J1 对端不再收到关闭方音频", a_in <= 10, "delta=%d" % a_in)
    check("J1 对端自身发送不受影响", a_out > 10, "delta=%d" % a_out)
    B.cmd(cmd="audio_on")
    sb = B.wait(lambda s: audio(s, "outPackets") > audio(s1b, "outPackets") + 10,
                timeout=20, label="B resume")
    check("J1 重新开音频恢复", bool(sb and audio(sb, "outPackets") > 0),
          str((sb or {}).get("audioStream")))

    sa = A.wait(lambda s: s.get("ui", {}).get("pipVisible") is True,
                timeout=12, label="pip")
    ui = (sa or {}).get("ui", {})
    check("J1 默认远端主画面/本机 PiP",
          ui.get("pipVisible") is True and ui.get("mainStream") == "remote",
          str(ui))
    rect = (ui.get("pipRect") or "0,0,0,0").split(",")
    if len(rect) == 4 and int(rect[2]) > 0:
        x = int(rect[0]) + int(rect[2]) // 2
        y = int(rect[1]) + int(rect[3]) // 2
        A.shell("input", "tap", str(x), str(y))
        sa = A.wait(lambda s: s.get("ui", {}).get("mainStream") == "local",
                    timeout=8, label="swap local")
        check("J1 点击 PiP 切到本机",
              (sa or {}).get("ui", {}).get("mainStream") == "local")
        A.shell("input", "tap", str(x), str(y))
        sa = A.wait(lambda s: s.get("ui", {}).get("mainStream") == "remote",
                    timeout=8, label="swap remote")
        check("J1 再点切回远端",
              (sa or {}).get("ui", {}).get("mainStream") == "remote")
    else:
        check("J1 点击 PiP 切到本机", False, "pipRect=%s" % ui.get("pipRect"))

    texts = [t for t, _ in A.ui_dump()]
    joined = "\n".join(texts)
    check("J1 浮层 remote/local 两行",
          "remote" in joined and "local" in joined,
          str([t for t in texts if "remote" in t][:1]))

    B.cmd(cmd="video_off")
    st = A.wait(lambda s: s.get("pc", {}).get("remoteActive") is False,
                timeout=10, label="remote stop")
    time.sleep(0.5)
    texts = "\n".join(t for t, _ in A.ui_dump())
    check("J1 远端停流后浮层不显示帧率",
          "remote  --" in texts or "remote --" in texts, texts[-160:])
    # 单画布：远端停流时若本端仍开，主画面回退本端预览；
    # 两路都无流时必须黑屏（不保留最后一帧）。
    A.cmd(cmd="video_off")
    st = A.wait(lambda s: s.get("local", {}).get("video", {}).get("on") is False,
                timeout=10, label="local off")
    time.sleep(1.5)
    luma = A.luma()
    check("J1 双方都无流后黑屏", (luma or 0) < 40, "luma=%s" % luma)
    A.cmd(cmd="audio_off")
    B.cmd(cmd="audio_off")
    time.sleep(1)
    stop_call(A, B)
    sa = A.state() or {}
    check("J1 挂断后状态复位",
          sa.get("call", {}).get("state") in ("ended", "idle")
          and sa.get("local", {}).get("video", {}).get("on") is False,
          str(sa.get("call")))


def independent_cases():
    log("=== J2 拒接 ===")
    A.cmd(cmd="refresh")
    time.sleep(0.8)
    pid = peer_id(A.state() or {}, NAME_B)
    A.cmd(cmd="call", peer=pid)
    B.wait(lambda s: s.get("call", {}).get("state") == "incoming", timeout=12)
    B.cmd(cmd="reject")
    sa = A.wait(lambda s: s.get("call", {}).get("state") in ("ended", "idle"),
                timeout=10, label="rejected")
    check("J2 拒接后呼叫方结束",
          bool(sa and sa.get("call", {}).get("state") in ("ended", "idle")),
          str((sa or {}).get("call")))
    stop_call(A, B)

    log("=== J3 重连 ===")
    A.cmd(cmd="reconnect")
    sa = A.wait(lambda s: s.get("signaling") == "signed_in", timeout=15,
                label="reconnect")
    # name_taken 会自动重试；等到名单里真的能看见对端再继续。
    deadline = time.time() + 15
    while time.time() < deadline:
        A.cmd(cmd="refresh")
        time.sleep(0.8)
        sa = A.state() or {}
        if peer_id(sa, NAME_B) > 0:
            break
    check("J3 重连恢复", bool(sa and sa.get("signaling") == "signed_in"
                               and peer_id(sa, NAME_B) > 0),
          str((sa or {}).get("signaling")) + " peer=" + str(peer_id(sa, NAME_B)))

    log("=== J4 挂断后二次呼叫（disposed-track 回归） ===")
    if start_call(A, B, NAME_A, NAME_B):
        A.cmd(cmd="video_profile", width=640, height=480, fps=30)
        A.cmd(cmd="video_on")
        B.cmd(cmd="video_profile", width=640, height=480, fps=30)
        B.cmd(cmd="video_on")
        B.cmd(cmd="audio_on")
        sa = A.wait(lambda s: frames(s, "inbound", "framesDecoded") > 5,
                    timeout=15, label="J4 A in")
        sb = B.wait(lambda s: frames(s, "outbound", "framesEncoded") > 5,
                    timeout=15, label="J4 B out")
        check("J4 二次呼叫双向出流",
              frames(sa, "inbound", "framesDecoded") > 5
              and frames(sb, "outbound", "framesEncoded") > 5,
              "a=%s b=%s" % ((sa or {}).get("inbound"), (sb or {}).get("outbound")))
        crash = B.shell("run-as", "com.webrtc.console", "cat",
                        "files/crash.log").stdout
        check("J4 无崩溃日志", not crash.strip(),
              crash.splitlines()[-1] if crash.strip() else "")
    else:
        check("J4 二次呼叫双向出流", False, "呼叫失败")
    stop_call(A, B)

    log("=== J5 反向呼叫 ===")
    if start_call(B, A, NAME_B, NAME_A):
        B.cmd(cmd="video_profile", width=640, height=480, fps=30)
        B.cmd(cmd="video_on")
        sa = A.wait(lambda s: frames(s, "inbound", "framesDecoded") > 5,
                    timeout=15, label="J5 A in")
        check("J5 反向呼叫出画面", frames(sa, "inbound", "framesDecoded") > 5,
              str((sa or {}).get("inbound")))
    else:
        check("J5 反向呼叫出画面", False, "呼叫失败")
    stop_call(A, B)

    log("=== J6 ICE 模式（relay/host/srflx） ===")

    def ice_case(mode, expect):
        A.cmd(cmd="ice", mode=mode)
        B.cmd(cmd="ice", mode=mode)
        time.sleep(0.6)
        if not start_call(A, B, NAME_A, NAME_B):
            check("J6 %s 模式" % mode, False, "呼叫失败")
            return
        st = A.wait(lambda s: s.get("pc", {}).get("ice") in
                    ("CONNECTED", "COMPLETED")
                    and (s.get("pc", {}).get("localCandidateType") == expect
                         or s.get("pc", {}).get("remoteCandidateType") == expect),
                    timeout=25, label="ice " + mode)
        types = ((st or {}).get("pc", {}).get("localCandidateType", ""),
                 (st or {}).get("pc", {}).get("remoteCandidateType", ""))
        check("J6 %s 模式选中 %s" % (mode, expect),
              bool(st) and (types[0] == expect or types[1] == expect), str(types))
        stop_call(A, B)

    ice_case("relay", "relay")
    ice_case("host", "host")
    log("J6 srflx 跳过：本 LAN 无 NAT hairpin 条件，不做连接测试")
    A.cmd(cmd="ice", mode="relay")
    B.cmd(cmd="ice", mode="relay")

    A.cmd(cmd="logout")
    B.cmd(cmd="logout")


def main():
    global A, B
    A = Device(TABLET, "tablet")
    B = Device(PHONE, "phone")
    ensure_connected()
    journey()
    independent_cases()
    finish()


if __name__ == "__main__":
    main()
