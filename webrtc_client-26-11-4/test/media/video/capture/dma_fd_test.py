#!/usr/bin/env python3
"""Spawn the native helper with --dma and verify SCM_RIGHTS fd handoff."""

import argparse
import array
import mmap
import os
import socket
import struct
import subprocess
import sys
import time

HANDSHAKE = struct.Struct("<IIIIIIIQ64sII")
MAGIC = 0x444D4131  # "DMA1"


def recv_fds(sock, maxfds=16):
    fds = array.array("i")
    msg, ancdata, flags, addr = sock.recvmsg(
        HANDSHAKE.size, socket.CMSG_SPACE(maxfds * fds.itemsize))
    for level, typ, data in ancdata:
        if level == socket.SOL_SOCKET and typ == socket.SCM_RIGHTS:
            fds.frombytes(data[:len(data) - (len(data) % fds.itemsize)])
    return msg, list(fds)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--helper", default="/tmp/mjpeg_probe/mjpeg_gst_helper_dma")
    ap.add_argument("--device", default="/dev/video21")
    ap.add_argument("--width", type=int, default=1920)
    ap.add_argument("--height", type=int, default=1080)
    ap.add_argument("--duration", type=int, default=6)
    ap.add_argument("--socket", default="/tmp/mjpeg_probe/dma_test.sock")
    ap.add_argument("--shm", default="wc_dma_test")
    ap.add_argument("--no-read", action="store_true")
    args = ap.parse_args()

    if os.path.exists(args.socket):
        os.unlink(args.socket)
    cmd = [
        args.helper,
        "--device", args.device,
        "--width", str(args.width),
        "--height", str(args.height),
        "--fps", "30",
        "--shm-name", args.shm,
        "--dma",
        "--dma-socket", args.socket,
        "--rga",
        "--duration", str(args.duration),
    ]
    print("spawn", " ".join(cmd), flush=True)
    proc = subprocess.Popen(cmd, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, text=True)
    try:
        client = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        for _ in range(100):
            try:
                client.connect(args.socket)
                break
            except (FileNotFoundError, ConnectionRefusedError):
                time.sleep(0.05)
        else:
            raise RuntimeError("dma socket not ready")
        msg, fds = recv_fds(client)
        if len(msg) < HANDSHAKE.size:
            raise RuntimeError("short handshake %r" % msg)
        (magic, ver, consumer_id, slots, w, h, stride, frame_size, ack_name,
         fmt, ver_stride) = HANDSHAKE.unpack(msg[:HANDSHAKE.size])
        print("handshake magic=%#x ver=%d consumer=%d slots=%d %dx%d "
              "stride=%d ver_stride=%d fmt=%d frame_size=%d fds=%d" %
              (magic, ver, consumer_id, slots, w, h, stride, ver_stride, fmt,
               frame_size, len(fds)), flush=True)
        if magic != MAGIC or slots != len(fds) or frame_size <= 0:
            raise RuntimeError("bad handshake")
        time.sleep(2.0)
        total = 0
        if args.no_read:
            print("skip mmap/read", flush=True)
            time.sleep(2.0)
            return 0
        for i, fd in enumerate(fds):
            mm = mmap.mmap(fd, frame_size, mmap.MAP_SHARED, mmap.PROT_READ)
            data = mm[:4096]
            total += sum(data)
            mm.close()
        print("fd checksum=%d" % total, flush=True)
        if total == 0:
            raise RuntimeError("all DMA-BUF slots empty")
        return 0
    finally:
        try:
            proc.terminate()
        except Exception:
            pass
        try:
            out, _ = proc.communicate(timeout=5)
            print("--- helper log ---")
            print("\n".join(out.splitlines()[-20:]))
        except Exception:
            proc.kill()


if __name__ == "__main__":
    sys.exit(main())
