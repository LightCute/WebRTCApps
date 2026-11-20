#!/usr/bin/env python3
"""性能矩阵：2 个 daemon + 2 个 UI，真实摄像头。

阶段：S0 空闲 / S1 仅 DC / S2 视频 / S2-off 视频关渲染 /
      S3 音频 / S4 视频+音频 / S4-off 视频+音频关渲染。

每个阶段：预热 → 采样窗口 × repeats → 输出 JSON（/tmp/perf_results）。
用法：
  python3 test/perf/perf_matrix.py                    # 全矩阵
  python3 test/perf/perf_matrix.py --stages S0,S1 --warmup 3 --window 5
"""
import argparse
import json
import os
import sys
import tempfile
import time

_TEST_ROOT = os.path.dirname(os.path.abspath(__file__))
while not os.path.isfile(os.path.join(_TEST_ROOT, "common", "harness.py")):
    parent = os.path.dirname(_TEST_ROOT)
    if parent == _TEST_ROOT:
        break
    _TEST_ROOT = parent
sys.path.insert(0, _TEST_ROOT)

from ui.common.ui_fixture import Cluster  # noqa: E402
from ui.common.ui_process import UiProcess  # noqa: E402
from perf.common.perf_fixture import choose_cameras, env_metadata  # noqa: E402
from perf.common.perf_probe import PerfSampler, summarize  # noqa: E402

STAGES = [
    {"key": "S0", "desc": "空闲基线", "video": False, "audio": False,
     "render": False},
    {"key": "S1", "desc": "通话 · 仅 DataChannel", "video": False,
     "audio": False, "render": False},
    {"key": "S2", "desc": "通话 · 视频 · 渲染开", "video": True,
     "audio": False, "render": True},
    {"key": "S2-off", "desc": "通话 · 视频 · 渲染关", "video": True,
     "audio": False, "render": False},
    {"key": "S3", "desc": "通话 · 音频", "video": False, "audio": True,
     "render": False},
    {"key": "S4", "desc": "通话 · 视频+音频 · 渲染开", "video": True,
     "audio": True, "render": True},
    {"key": "S4-off", "desc": "通话 · 视频+音频 · 渲染关", "video": True,
     "audio": True, "render": False},
]


def setup_media(a, b, peer_id, cameras, need_video, need_audio):
    """建立通话并按需开启媒体。"""
    a.send("call %d" % peer_id)
    if not a.wait("peer_connection.state",
                  lambda e: e.get("state") == "connected", timeout=20):
        raise RuntimeError("通话未建立")

    if need_video:
        for daemon, camera in ((a, cameras[0]), (b, cameras[1])):
            daemon.send("set_video_device " + camera)
            if not daemon.wait("video_device",
                               lambda e: e.get("result") == "success",
                               timeout=10):
                raise RuntimeError("设置摄像头失败: " + camera)
            daemon.send("set_video_profile 640 480 30")
            if not daemon.wait("video_profile",
                               lambda e: e.get("result") == "success",
                               timeout=10):
                raise RuntimeError("640x480@30 档位不受支持: " + camera)
            daemon.send("video_on")
            if not daemon.wait(
                    "video_switched",
                    lambda e: e.get("result") == "success" and
                    e.get("enabled") is True, timeout=25):
                raise RuntimeError("video_on 失败: " + camera)

    if need_audio:
        for daemon in (a, b):
            daemon.send("audio_on")
            if not daemon.wait(
                    "audio_switched",
                    lambda e: e.get("result") == "success" and
                    e.get("enabled") is True, timeout=25):
                raise RuntimeError("audio_on 失败")


def segment_usage(states):
    """只统计本阶段两个 daemon 实际使用的 SHM 段。"""
    segments = {}
    for state in states:
        render = state.get("video", {}).get("render", {})
        for key in ("local", "remote"):
            name = render.get(key, {}).get("name", "")
            if not name:
                continue
            path = "/dev/shm/" + name.lstrip("/")
            try:
                segments[name] = os.path.getsize(path)
            except OSError:
                continue
    return {"segments": segments, "total_bytes": sum(segments.values())}


def ui_script(stage, total_ms):
    lines = ["wait 1500"]
    if stage["video"] and not stage["render"]:
        lines += ["check renderRemoteCheck off", "check renderLocalCheck off",
                  "wait 300"]
    lines += ["wait %d" % total_ms, "exit 0"]
    return lines


def run_stage(stage, index, args):
    port = args.port_base + index
    cluster = Cluster(port).start()
    uis = []
    result = {"key": stage["key"], "desc": stage["desc"]}
    try:
        a = cluster.daemon("a")
        b = cluster.daemon("b")
        if not cluster.register(a, "robot01"):
            raise RuntimeError("daemon A 注册失败")
        signed_b = cluster.register(b, "beta")
        if not signed_b:
            raise RuntimeError("daemon B 注册失败")
        cameras = choose_cameras(a) if stage["video"] else None

        total_ms = int((args.warmup + args.window * args.repeat +
                        args.gap * max(0, args.repeat - 1) + 30) * 1000)
        config_dir = tempfile.mkdtemp(prefix="wc_perf_cfg_")
        env = {"XDG_CONFIG_HOME": config_dir}
        ui_a = UiProcess("perf-a", a.sock, client_name="perf-a",
                         auto_connect=True, exit_after_ms=total_ms + 30000,
                         env=env)
        ui_b = UiProcess("perf-b", b.sock, client_name="perf-b",
                         auto_connect=True, exit_after_ms=total_ms + 30000,
                         env=env)
        uis += [ui_a, ui_b]
        script = ui_script(stage, total_ms)
        ui_a.start(script)
        ui_b.start(script)
        if not ui_a.wait_state("connection.signedIn", True, timeout=10):
            raise RuntimeError("UI A 未连上 daemon")
        if not ui_b.wait_state("connection.signedIn", True, timeout=10):
            raise RuntimeError("UI B 未连上 daemon")
        time.sleep(1.0)

        setup_media(a, b, signed_b["id"], cameras, stage["video"],
                    stage["audio"])
        time.sleep(args.warmup)

        sampler = PerfSampler({
            "daemon-a": a.proc.pid,
            "daemon-b": b.proc.pid,
            "ui-a": ui_a.proc.pid,
            "ui-b": ui_b.proc.pid,
        }, interval=args.interval)
        sampler.start()
        windows = []
        for repeat in range(args.repeat):
            start = time.monotonic()
            time.sleep(args.window)
            end = time.monotonic()
            windows.append([start, end])
            if repeat + 1 < args.repeat:
                time.sleep(args.gap)
        sampler.stop()

        result["windows"] = [summarize(sampler.samples, start, end)
                             for start, end in windows]
        state_a = ui_a.state()
        state_b = ui_b.state()
        result["shm"] = segment_usage([state_a, state_b])
        video_render = state_a.get("video", {}).get("render", {})
        result["ui_render"] = {
            "remoteEnabled": video_render.get("remoteEnabled"),
            "localEnabled": video_render.get("localEnabled"),
            "mainChannel": video_render.get("mainChannel"),
            "remoteFrames": video_render.get("remote", {}).get("frames", 0),
            "localFrames": video_render.get("local", {}).get("frames", 0),
            "remoteFps": video_render.get("remote", {}).get("displayFps", 0),
            "localFps": video_render.get("local", {}).get("displayFps", 0),
        }
        result["cameras"] = cameras
        return result
    finally:
        for proc in uis:
            proc.cleanup()
        cluster.stop()


def format_stage(result):
    if "error" in result:
        return "[%s] %s -> ERROR: %s" % (result["key"], result["desc"],
                                         result["error"])
    lines = ["[%s] %s" % (result["key"], result["desc"])]
    for window in result.get("windows", []):
        for name, proc in window.get("procs", {}).items():
            threads = ", ".join("%s %.1f%%" % (k, v)
                                for k, v in list(proc["threads"].items())[:4])
            lines.append(
                "  %-8s cpu %5.1f%%  pss %6.1f MB  uss %6.1f MB  thr %d  [%s]"
                % (name, proc["cpu_percent"],
                   proc["pss_kb_median"] / 1024.0,
                   proc["uss_kb_median"] / 1024.0,
                   proc["threads_median"], threads))
        system = window.get("system", {})
        if "busy_percent" in system:
            lines.append("  system  cpu %5.1f%%" % system["busy_percent"])
    render = result.get("ui_render", {})
    if render:
        lines.append("  render  remote %s fps  local %s fps  main %s" %
                     (render.get("remoteFps"), render.get("localFps"),
                      render.get("mainChannel")))
    return "\n".join(lines)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--stages", default="all")
    parser.add_argument("--warmup", type=float, default=10.0)
    parser.add_argument("--window", type=float, default=20.0)
    parser.add_argument("--repeat", type=int, default=2)
    parser.add_argument("--gap", type=float, default=5.0)
    parser.add_argument("--interval", type=float, default=0.5)
    parser.add_argument("--port-base", type=int, default=9930)
    parser.add_argument("--out", default="")
    args = parser.parse_args()

    selected = STAGES
    if args.stages != "all":
        wanted = {s.strip() for s in args.stages.split(",")}
        selected = [s for s in STAGES if s["key"] in wanted]
        if not selected:
            raise SystemExit("没有匹配的阶段: " + args.stages)

    stamp = time.strftime("%Y%m%d_%H%M%S")
    out_dir = args.out or "/tmp/perf_results"
    os.makedirs(out_dir, exist_ok=True)
    out_path = os.path.join(out_dir, "perf_%s.json" % stamp)

    report = {
        "env": env_metadata(),
        "config": vars(args),
        "stages": [],
    }
    for index, stage in enumerate(selected):
        print("== %s %s ==" % (stage["key"], stage["desc"]), flush=True)
        try:
            result = run_stage(stage, index, args)
        except Exception as exc:  # 单阶段失败不影响其余阶段
            result = {"key": stage["key"], "desc": stage["desc"],
                      "error": str(exc)}
        report["stages"].append(result)
        print(format_stage(result), flush=True)
        with open(out_path, "w") as f:
            json.dump(report, f, indent=1)

    print("\n结果已写入: " + out_path)
    print("生成报告: python3 test/perf/perf_report.py " + out_path)


if __name__ == "__main__":
    main()
