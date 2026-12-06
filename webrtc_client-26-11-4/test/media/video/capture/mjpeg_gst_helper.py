#!/usr/bin/env python3
"""Minimal GStreamer helper: V4L2 MJPG -> MPP JPEG decode -> NV16 -> SHM ring.

This is the first-step prototype for the two-process architecture. It does not
depend on WebRTC. Run on the board:

  python3 mjpeg_gst_helper.py --device /dev/video21 \
      --width 1920 --height 1080 --fps 30 --shm-name wc_gst_test

Shared memory layout (little-endian):
  global header (32 bytes):
    magic, version, slots, slot_size, width, height, stride, reserved
  slot area starts at offset 64. Each slot:
    slot header (48 bytes):
      magic, seq, width, height, stride, format, pts_us, size, reserved,
      ver_stride
    NV16 payload: Y plane (stride*height) + UV plane (stride*height)
  seq is odd while writing, even when complete.
"""

import argparse
import ctypes
import os
import signal
import struct
import sys
import time

import gi

gi.require_version("Gst", "1.0")
gi.require_version("GstApp", "1.0")
gi.require_version("GstVideo", "1.0")
from gi.repository import GLib, Gst, GstApp, GstVideo  # noqa: E402

from multiprocessing.shared_memory import SharedMemory  # noqa: E402


def _set_pdeathsig():
    """Kill the helper if the daemon dies without a clean Stop()."""
    try:
        import ctypes
        import signal as _signal
        libc = ctypes.CDLL("libc.so.6", use_errno=True)
        libc.prctl(1, _signal.SIGTERM)  # PR_SET_PDEATHSIG
        if os.getppid() == 1:
            os._exit(0)
    except Exception:
        pass


_set_pdeathsig()

GLOBAL = struct.Struct("<IIIIIIII")
SLOT = struct.Struct("<IIIIIIQIII")
GLOBAL_MAGIC = 0x47535431  # "GST1"
SLOT_MAGIC = 0x544F4C53  # "SLOT"
SLOT_AREA_OFF = 64
FMT_NV16 = 1


class Helper:
    def __init__(self, args):
        self.args = args
        self.seq = 0
        self.frames = 0
        self.t0 = time.monotonic()
        self.last_report = self.t0
        self.loop = GLib.MainLoop()
        self.pipeline = None
        self.sink = None
        self.shm = None
        self.slot_size = 0
        self.max_payload = 0

    def create_shm(self):
        a = self.args
        max_stride = ((a.width + 31) // 32) * 32
        self.max_payload = max_stride * a.height * 2
        self.slot_size = SLOT.size + self.max_payload
        total = SLOT_AREA_OFF + a.slots * self.slot_size
        try:
            old = SharedMemory(name=a.shm_name, create=False)
            old.close()
            old.unlink()
        except FileNotFoundError:
            pass
        self.shm = SharedMemory(name=a.shm_name, create=True, size=total)
        GLOBAL.pack_into(
            self.shm.buf,
            0,
            GLOBAL_MAGIC,
            2,
            a.slots,
            self.slot_size,
            a.width,
            a.height,
            max_stride,
            0,
        )
        print(
            f"helper: shm={a.shm_name} size={total} slots={a.slots} "
            f"slot_size={self.slot_size}",
            flush=True,
        )

    def build_pipeline(self):
        a = self.args
        nb = f" num-buffers={a.num_frames}" if a.num_frames > 0 else ""
        desc = (
            f"v4l2src device={a.device}{nb} ! "
            f"image/jpeg,width={a.width},height={a.height},framerate={a.fps}/1 ! "
            "jpegparse ! mppjpegdec ! video/x-raw,format=NV16 ! "
            "appsink name=sink emit-signals=true max-buffers=2 drop=true sync=false"
        )
        print("helper: pipeline:", desc, flush=True)
        self.pipeline = Gst.parse_launch(desc)
        self.sink = self.pipeline.get_by_name("sink")
        self.sink.connect("new-sample", self.on_sample)
        bus = self.pipeline.get_bus()
        bus.add_signal_watch()
        bus.connect("message", self.on_message)

    def on_message(self, _bus, msg):
        if msg.type == Gst.MessageType.ERROR:
            err, dbg = msg.parse_error()
            print(f"helper: ERROR {err.message} ({dbg})", flush=True)
            self.loop.quit()
        elif msg.type == Gst.MessageType.EOS:
            print("helper: EOS", flush=True)
            self.loop.quit()

    def on_sample(self, sink):
        sample = sink.emit("pull-sample")
        if sample is None:
            return Gst.FlowReturn.EOS
        caps = sample.get_caps()
        info = GstVideo.VideoInfo.new_from_caps(caps)
        buf = sample.get_buffer()
        ok, mi = buf.map(Gst.MapFlags.READ)
        if not ok:
            return Gst.FlowReturn.ERROR
        try:
            w = info.width
            h = info.height
            stride = info.stride[0] or w
            stride_uv = info.stride[1] or stride
            off_y = info.offset[0]
            off_uv = info.offset[1]
            y_size = stride * h
            uv_size = stride_uv * h
            size = y_size + uv_size
            if size > self.max_payload or off_uv + uv_size > len(mi.data):
                print(
                    f"helper: bad frame {w}x{h} stride={stride} size={size} "
                    f"off_uv={off_uv} raw={len(mi.data)}",
                    flush=True,
                )
                return Gst.FlowReturn.ERROR

            slot = self.frames % self.args.slots
            off = SLOT_AREA_OFF + slot * self.slot_size
            seq = self.seq * 2 + 1
            pts_us = time.monotonic_ns() // 1000
            SLOT.pack_into(
                self.shm.buf, off, SLOT_MAGIC, seq, w, h, stride, FMT_NV16,
                pts_us, size, 0, h,
            )
            data_off = off + SLOT.size
            self.shm.buf[data_off:data_off + y_size] = mi.data[off_y:off_y + y_size]
            self.shm.buf[data_off + y_size:data_off + y_size + uv_size] = (
                mi.data[off_uv:off_uv + uv_size]
            )
            SLOT.pack_into(
                self.shm.buf, off, SLOT_MAGIC, seq + 1, w, h, stride, FMT_NV16,
                pts_us, size, 0, h,
            )
            self.seq += 1
            self.frames += 1
        finally:
            buf.unmap(mi)

        now = time.monotonic()
        if now - self.last_report >= 1.0:
            fps = (self.frames - getattr(self, "_last_frames", 0)) / (
                now - self.last_report
            )
            self._last_frames = self.frames
            self.last_report = now
            print(
                f"helper: frames={self.frames} fps={fps:.1f} "
                f"last={w}x{h} stride={stride} size={size}",
                flush=True,
            )
        if self.args.num_frames > 0 and self.frames >= self.args.num_frames:
            self.loop.quit()
        return Gst.FlowReturn.OK

    def run(self):
        self.create_shm()
        self.build_pipeline()
        self.pipeline.set_state(Gst.State.PLAYING)
        if self.args.duration > 0:
            GLib.timeout_add_seconds(self.args.duration, self._quit)
        self.loop.run()
        self.pipeline.set_state(Gst.State.NULL)
        elapsed = time.monotonic() - self.t0
        print(
            f"helper: done frames={self.frames} elapsed={elapsed:.2f}s "
            f"fps={self.frames / elapsed if elapsed else 0:.2f}",
            flush=True,
        )
        self.shm.close()
        self.shm.unlink()

    def _quit(self):
        self.loop.quit()
        return False


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--device", default="/dev/video21")
    ap.add_argument("--width", type=int, default=1920)
    ap.add_argument("--height", type=int, default=1080)
    ap.add_argument("--fps", type=int, default=30)
    ap.add_argument("--num-frames", type=int, default=0)
    ap.add_argument("--duration", type=int, default=0)
    ap.add_argument("--shm-name", default="wc_gst_test")
    ap.add_argument("--slots", type=int, default=3)
    args = ap.parse_args()

    Gst.init(None)
    helper = Helper(args)

    def stop(_sig, _frm):
        GLib.idle_add(helper._quit)

    signal.signal(signal.SIGINT, stop)
    signal.signal(signal.SIGTERM, stop)
    helper.run()


if __name__ == "__main__":
    main()
