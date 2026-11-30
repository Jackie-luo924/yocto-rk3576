#!/usr/bin/env python3
"""
probe.py - minimal scrcpy 5.0.1 TCP video probe.

Connects to the patched scrcpy server (scripts/rkremote-start.sh), reads the
12-byte frame headers, writes the H.264 payload to --out, and prints fps/bitrate.

Usage:
    python3 probe.py 192.168.0.70
    python3 probe.py 192.168.0.70 --start-app com.android.settings --seconds 15
    ffplay -f h264 capture.h264

Protocol notes (scrcpy 5.0.1):
    header = 8-byte PTS|flags (big endian) + 4-byte size (big endian)
    flags  = SESSION(1<<63) | CONFIG(1<<62) | KEY_FRAME(1<<61)
    The PTS field contains flags in the high bits; mask them before using PTS.
"""

import argparse
import socket
import struct
import sys
import time

PACKET_FLAG_SESSION = 1 << 63
PACKET_FLAG_CONFIG = 1 << 62
PACKET_FLAG_KEY_FRAME = 1 << 61
PACKET_FLAG_MASK = PACKET_FLAG_SESSION | PACKET_FLAG_CONFIG | PACKET_FLAG_KEY_FRAME

TYPE_START_APP = 16


def recv_exact(sock, size):
    data = bytearray()
    while len(data) < size:
        chunk = sock.recv(size - len(data))
        if not chunk:
            raise EOFError("peer closed the connection")
        data += chunk
    return bytes(data)


def send_start_app(sock, package_name):
    # scrcpy control message: type(1) + string length(1) + UTF-8 bytes
    name = package_name.encode("utf-8")
    if len(name) > 255:
        raise ValueError("package name too long")
    sock.sendall(bytes([TYPE_START_APP, len(name)]) + name)


def main():
    parser = argparse.ArgumentParser(description="scrcpy TCP video probe")
    parser.add_argument("host", help="device IP")
    parser.add_argument("--video-port", type=int, default=18788)
    parser.add_argument("--control-port", type=int, default=18789)
    parser.add_argument("--seconds", type=float, default=10.0,
                        help="capture duration, 0 means until Ctrl-C")
    parser.add_argument("--out", default="capture.h264")
    parser.add_argument("--start-app", default=None,
                        help="send scrcpy START_APP after connecting")
    parser.add_argument("--skip-dummy", action="store_true",
                        help="skip the 1 dummy byte sent by tunnel_forward=true")
    parser.add_argument("--skip-device-meta", action="store_true",
                        help="skip the 64-byte device name (send_device_meta=true)")
    parser.add_argument("--timeout", type=float, default=10.0)
    args = parser.parse_args()

    video = socket.create_connection((args.host, args.video_port), timeout=args.timeout)
    video.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
    video.settimeout(args.timeout)

    if args.skip_dummy:
        recv_exact(video, 1)
    if args.skip_device_meta:
        recv_exact(video, 64)

    control = socket.create_connection((args.host, args.control_port), timeout=args.timeout)
    control.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)

    if args.start_app:
        time.sleep(0.3)
        send_start_app(control, args.start_app)

    out = open(args.out, "wb")
    start = time.monotonic()
    last_report = start
    frames = 0
    keyframes = 0
    configs = 0
    total_bytes = 0
    first_headers = []

    try:
        while True:
            header = recv_exact(video, 12)
            pts_flags, size = struct.unpack(">QI", header)
            payload = recv_exact(video, size)

            is_session = bool(pts_flags & PACKET_FLAG_SESSION)
            is_config = bool(pts_flags & PACKET_FLAG_CONFIG)
            is_key = bool(pts_flags & PACKET_FLAG_KEY_FRAME)
            pts = pts_flags & ~PACKET_FLAG_MASK

            if len(first_headers) < 5:
                first_headers.append((pts, size, is_session, is_config, is_key))

            if is_session:
                # session metadata, not H.264
                total_bytes += size
            else:
                out.write(payload)
                total_bytes += size

            frames += 1
            if is_config:
                configs += 1
            if is_key:
                keyframes += 1

            now = time.monotonic()
            if now - last_report >= 1.0:
                elapsed = now - start
                fps = frames / elapsed if elapsed > 0 else 0
                kbps = total_bytes * 8 / elapsed / 1000 if elapsed > 0 else 0
                print(f"[{elapsed:5.1f}s] frames={frames} fps={fps:5.1f} "
                      f"kbps={kbps:7.1f} key={keyframes} config={configs}", flush=True)
                last_report = now

            if args.seconds and now - start >= args.seconds:
                break
    except KeyboardInterrupt:
        pass
    except EOFError as e:
        print(f"probe: {e}", file=sys.stderr)
        return 1
    finally:
        out.close()
        video.close()
        control.close()

    elapsed = time.monotonic() - start
    fps = frames / elapsed if elapsed > 0 else 0
    kbps = total_bytes * 8 / elapsed / 1000 if elapsed > 0 else 0
    print("---")
    print(f"wrote {args.out}: {frames} packets, {total_bytes} bytes, "
          f"{elapsed:.1f}s, {fps:.1f} fps, {kbps:.1f} kbps")
    print(f"keyframes={keyframes} configs={configs}")
    print("first headers (pts, size, session, config, key):")
    for item in first_headers:
        print("  ", item)
    print(f"play: ffplay -f h264 {args.out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
