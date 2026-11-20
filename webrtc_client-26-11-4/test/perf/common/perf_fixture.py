"""性能测试共享夹具：环境元数据、真实摄像头选择。"""
import os
import platform
import time


def env_metadata():
    """记录影响可比性的环境信息。"""
    cpu_model = ""
    try:
        with open("/proc/cpuinfo") as f:
            for line in f:
                if line.startswith("model name"):
                    cpu_model = line.split(":", 1)[1].strip()
                    break
    except OSError:
        pass
    return {
        "cpu_model": cpu_model,
        "cpu_count": os.cpu_count(),
        "kernel": platform.release(),
        "machine": platform.machine(),
        "timestamp": time.strftime("%Y-%m-%d %H:%M:%S"),
    }


def choose_cameras(daemon, count=2, timeout=10):
    """从 daemon 枚举的真实摄像头中选前 count 个；不足则报错。"""
    daemon.send("get_video_devices")
    event = daemon.wait("video_devices", timeout=timeout)
    if not event:
        raise RuntimeError("get_video_devices 超时")
    cameras = [d for d in event.get("devices", []) if not d.get("synthetic")]
    if len(cameras) < count:
        raise RuntimeError(
            "需要至少 %d 台真实摄像头，当前只有 %d 台: %s" %
            (count, len(cameras), [c.get("id") for c in cameras]))
    return [c["id"] for c in cameras[:count]]
