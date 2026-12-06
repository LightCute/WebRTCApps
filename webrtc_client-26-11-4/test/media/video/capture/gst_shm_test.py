#!/usr/bin/env python3
"""Spawn mjpeg_gst_helper.py, read its NV16 SHM ring, report fps/CPU.

  python3 gst_shm_test.py --width 1920 --height 1080 --duration 8
"""

import argparse
import os
import struct
import subprocess
import sys
import time

from multiprocessing.shared_memory import SharedMemory

GLOBAL = struct.Struct("<IIIIIIII")
SLOT = struct.Struct("<IIIIIIQIII")
GLOBAL_MAGIC = 0x47535431
SLOT_MAGIC = 0x544F4C53
SLOT_AREA_OFF = 64


def proc_cpu(pid):
    try:
        with open(f"/proc/{pid}/stat") as f:
            p = f.read().split()
        return (int(p[13]) + int(p[14])) / os.sysconf("SC_CLK_TCK")
    except (FileNotFoundError, ProcessLookupError):
        return 0.0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--device", default="/dev/video21")
    ap.add_argument("--width", type=int, default=1920)
    ap.add_argument("--height", type=int, default=1080)
    ap.add_argument("--fps", type=int, default=30)
    ap.add_argument("--duration", type=float, default=8.0)
    ap.add_argument("--shm-name", default="wc_gst_test")
    ap.add_argument("--slots", type=int, default=3)
    ap.add_argument("--helper", default=os.path.join(
        os.path.dirname(os.path.abspath(__file__)), "mjpeg_gst_helper.py"))
    args = ap.parse_args()

    log_path = "/tmp/mjpeg_probe/gst_helper.log"
    os.makedirs(os.path.dirname(log_path), exist_ok=True)
    logf = open(log_path, "w")
    cmd = ([sys.executable] if args.helper.endswith(".py") else []) + [
        args.helper,
        "--device", args.device,
        "--width", str(args.width),
        "--height", str(args.height),
        "--fps", str(args.fps),
        "--shm-name", args.shm_name,
        "--slots", str(args.slots),
    ]
    print("driver: spawn", " ".join(cmd), flush=True)
    proc = subprocess.Popen(cmd, stdout=logf, stderr=subprocess.STDOUT)

    shm = None
    try:
        for _ in range(60):
            try:
                shm = SharedMemory(name=args.shm_name, create=False)
                break
            except FileNotFoundError:
                if proc.poll() is not None:
                    break
                time.sleep(0.1)
        if shm is None:
            print("driver: helper did not create SHM", flush=True)
            return 1

        magic, ver, slots, slot_size, gw, gh, gstride, _ = GLOBAL.unpack_from(
            shm.buf, 0)
        if magic != GLOBAL_MAGIC or ver != 2:
            print(f"driver: bad global header magic={magic:#x} ver={ver}",
                  flush=True)
            return 1
        print(
            f"driver: shm slots={slots} slot_size={slot_size} "
            f"global={gw}x{gh} stride={gstride}",
            flush=True,
        )

        hc0 = proc_cpu(proc.pid)
        rc0 = time.process_time()
        t0 = time.monotonic()
        last_seq = -1
        frames = 0
        last_info = None
        last_print = t0
        checksum = 0

        while time.monotonic() - t0 < args.duration:
            best = None
            for i in range(slots):
                off = SLOT_AREA_OFF + i * slot_size
                try:
                    m, seq, w, h, stride, fmt, pts, size, _r, ver_stride = \
                        SLOT.unpack_from(shm.buf, off)
                except struct.error:
                    continue
                if m != SLOT_MAGIC or seq % 2 != 0 or seq <= last_seq:
                    continue
                if size <= 0 or size > slot_size - SLOT.size:
                    continue
                if best is None or seq > best[1]:
                    best = (off, seq, w, h, stride, fmt, pts, size)
            if best is not None:
                off, seq, w, h, stride, fmt, pts, size = best
                last_seq = seq
                frames += 1
                data_off = off + SLOT.size
                checksum = sum(shm.buf[data_off:data_off + min(4096, size)])
                last_info = (w, h, stride, fmt, size, pts)

            if proc.poll() is not None and frames == 0:
                break

            now = time.monotonic()
            if now - last_print >= 2.0:
                fps = frames / (now - t0) if now > t0 else 0
                print(
                    f"driver: t={now - t0:.1f}s frames={frames} fps={fps:.1f} "
                    f"last={last_info}",
                    flush=True,
                )
                last_print = now
            time.sleep(0.005)

        elapsed = time.monotonic() - t0
        hc1 = proc_cpu(proc.pid) if proc.poll() is None else hc0
        rc1 = time.process_time()
        print(
            "driver: SUMMARY "
            f"frames={frames} elapsed={elapsed:.2f}s "
            f"fps={frames / elapsed if elapsed else 0:.2f} "
            f"helper_cpu={hc1 - hc0:.2f}s receiver_cpu={rc1 - rc0:.2f}s "
            f"last={last_info} checksum={checksum}",
            flush=True,
        )
        return 0 if frames > 0 else 1
    finally:
        try:
            proc.terminate()
        except Exception:
            pass
        try:
            proc.wait(timeout=5)
        except Exception:
            proc.kill()
        logf.close()
        if shm is not None:
            shm.close()
        if os.path.exists(log_path):
            print("--- helper log tail ---", flush=True)
            with open(log_path, errors="replace") as f:
                for line in f.readlines()[-15:]:
                    print(line.rstrip(), flush=True)


if __name__ == "__main__":
    sys.exit(main())
