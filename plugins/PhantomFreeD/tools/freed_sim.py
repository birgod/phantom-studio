#!/usr/bin/env python3
"""A pretend FreeD tracked camera: sends D1 messages over UDP, with no hardware.

The head sweeps through pan, tilt and roll while the camera moves about and the
lens zooms and focuses, each on a period of its own, so what follows it can be
seen to follow. Point a FreeD Receiver asset at the same port.

    freed_sim.py [--host 127.0.0.1] [--port 40000] [--camera 1] [--rate 59.94]
"""
import argparse
import math
import socket
import struct
import time


def signed24(value):
    value = max(-0x800000, min(0x7FFFFF, round(value)))
    return (value & 0xFFFFFF).to_bytes(3, "big")


def message(camera, pan, tilt, roll, x, y, height, zoom, focus, spare=0):
    body = bytes([0xD1, camera])
    for degrees in (pan, tilt, roll):
        body += signed24(degrees * 32768)
    for millimetres in (x, y, height):
        body += signed24(millimetres * 64)
    body += int(zoom).to_bytes(3, "big") + int(focus).to_bytes(3, "big")
    body += struct.pack(">H", spare)
    return body + bytes([(0x40 - sum(body)) & 0xFF])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=40000)
    parser.add_argument("--camera", type=int, default=1)
    parser.add_argument("--rate", type=float, default=59.94)
    args = parser.parse_args()

    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    start = time.monotonic()
    sent = 0
    while True:
        t = sent / args.rate
        wait = start + t - time.monotonic()
        if wait > 0:
            time.sleep(wait)
        sock.sendto(
            message(
                args.camera,
                pan=35 * math.sin(t * 0.7),
                tilt=8 * math.sin(t * 0.43),
                roll=3 * math.sin(t * 0.31),
                x=800 * math.sin(t * 0.2),
                y=-3000,
                height=1500 + 200 * math.sin(t * 0.17),
                zoom=0x7FFFFF * (1 + math.sin(t * 0.5)),
                focus=0x7FFFFF * (1 + math.sin(t * 0.23)),
            ),
            (args.host, args.port),
        )
        sent += 1


if __name__ == "__main__":
    main()
