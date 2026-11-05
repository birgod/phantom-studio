#!/usr/bin/env python3
"""A Hokuyo UST-10LX over Ethernet, for trying the plugin with no scanner.

Speaks SCIP 2.0 on a TCP port (10940, as the real one does) and scans a room with a
few people walking about in it. Point a Hokuyo URG asset at 127.0.0.1 with its
connection set to Ethernet.

    python3 urg_sim.py [--port 10940] [--people 2] [--x 0 --z 0 --yaw 0]
"""
import argparse
import math
import random
import select
import socket
import time

ARES = 1440  # steps in a turn
AMIN = 0
AMAX = 1080
AFRT = 540
DMIN = 20
DMAX = 30000
SCAN_SECONDS = 0.025

ROOM_HALF_WIDTH = 6.0
ROOM_DEPTH = 8.0


def checksum(text):
    return chr((sum(text.encode()) & 0x3F) + 0x30)


def line(text):
    return text + checksum(text) + "\n"


def parameter(name, value):
    body = f"{name}:{value};"
    return body + checksum(body[:-1]) + "\n"


def encoded(value, digits):
    out = []
    for _ in range(digits):
        out.append(chr((value & 0x3F) + 0x30))
        value >>= 6
    return "".join(reversed(out))


class Room:
    def __init__(self, people, x, z, yaw):
        self.x, self.z, self.yaw = x, z, math.radians(yaw)
        self.people = [
            {
                "x": random.uniform(-ROOM_HALF_WIDTH + 1, ROOM_HALF_WIDTH - 1),
                "z": random.uniform(1, ROOM_DEPTH - 1),
                "angle": random.uniform(0, 2 * math.pi),
                "pause": 0.0,
            }
            for _ in range(people)
        ]
        self.last = time.monotonic()

    def walk(self):
        now = time.monotonic()
        dt, self.last = now - self.last, now
        for person in self.people:
            if person["pause"] > 0:
                person["pause"] -= dt
                continue
            person["x"] += math.sin(person["angle"]) * 1.2 * dt
            person["z"] += math.cos(person["angle"]) * 1.2 * dt
            if not (
                -ROOM_HALF_WIDTH + 0.5 < person["x"] < ROOM_HALF_WIDTH - 0.5
                and 0.5 < person["z"] < ROOM_DEPTH - 0.5
            ):
                person["x"] = max(-ROOM_HALF_WIDTH + 0.6, min(ROOM_HALF_WIDTH - 0.6, person["x"]))
                person["z"] = max(0.6, min(ROOM_DEPTH - 0.6, person["z"]))
                person["angle"] = random.uniform(0, 2 * math.pi)
            elif random.random() < dt * 0.1:
                person["pause"] = random.uniform(2, 5)

    def distance(self, step):
        angle = (step - AFRT) * 2 * math.pi / ARES + self.yaw * -1
        # Scanner frame: forward +z, left -x at no yaw (scene axes on the plane).
        dx = -math.sin(angle)
        dz = math.cos(angle)
        best = None
        for person in self.people:
            ox, oz = self.x - person["x"], self.z - person["z"]
            b = ox * dx + oz * dz
            d = b * b - (ox * ox + oz * oz - 0.04)
            if d >= 0:
                t = -b - math.sqrt(d)
                if t > 0.02 and (best is None or t < best):
                    best = t
        for t in (
            (ROOM_DEPTH - self.z) / dz if dz > 1e-6 else None,
            (-1.0 - self.z) / dz if dz < -1e-6 else None,
            (ROOM_HALF_WIDTH - self.x) / dx if dx > 1e-6 else None,
            (-ROOM_HALF_WIDTH - self.x) / dx if dx < -1e-6 else None,
        ):
            if t is not None and t > 0.02 and (best is None or t < best):
                best = t
        if best is None:
            return 1  # no return
        return min(DMAX, int((best + random.gauss(0, 0.005)) * 1000))


class Client:
    def __init__(self, connection, room):
        self.connection = connection
        self.room = room
        self.pending = ""
        self.echo = None
        self.first = AMIN
        self.last = AMAX
        self.clock = 0

    def answer(self, command):
        if command == "QT":
            self.echo = None
            return "QT\n00P\n\n"
        if command == "BM":
            return "BM\n00P\n\n"
        if command == "PP":
            return (
                "PP\n00P\n"
                + parameter("MODL", "UST-10LX (simulated)")
                + parameter("DMIN", DMIN)
                + parameter("DMAX", DMAX)
                + parameter("ARES", ARES)
                + parameter("AMIN", AMIN)
                + parameter("AMAX", AMAX)
                + parameter("AFRT", AFRT)
                + parameter("SCAN", 2400)
                + "\n"
            )
        if command == "VV":
            return (
                "VV\n00P\n"
                + parameter("VEND", "Phantom Studio")
                + parameter("PROD", "UST-10LX (simulated)")
                + parameter("FIRM", "0")
                + parameter("PROT", "SCIP 2.0")
                + parameter("SERI", "SIM0001")
                + "\n"
            )
        if len(command) == 15 and command[:2] in ("MD", "ME"):
            self.first = int(command[2:6])
            self.last = int(command[6:10])
            self.echo = command
            return command + "\n00P\n\n"
        return command + "\n0E?\n\n"

    def take(self, text):
        self.pending += text
        out = ""
        while "\n" in self.pending:
            command, self.pending = self.pending.split("\n", 1)
            command = command.strip()
            if command:
                out += self.answer(command)
        return out

    def scan(self):
        if not self.echo:
            return ""
        out = self.echo + "\n" + line("99") + line(encoded(self.clock & 0xFFFFFF, 4))
        self.clock += 25
        data = ""
        for step in range(self.first, self.last + 1):
            data += encoded(self.room.distance(step), 3)
            if self.echo[1] == "E":
                data += encoded(3000, 3)
        for at in range(0, len(data), 64):
            out += line(data[at : at + 64])
        return out + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=int, default=10940)
    parser.add_argument("--people", type=int, default=2)
    parser.add_argument("--x", type=float, default=0.0)
    parser.add_argument("--z", type=float, default=0.0)
    parser.add_argument("--yaw", type=float, default=0.0)
    arguments = parser.parse_args()

    room = Room(arguments.people, arguments.x, arguments.z, arguments.yaw)
    listener = socket.create_server(("127.0.0.1", arguments.port))
    print(f"Simulated scanner on 127.0.0.1:{arguments.port}", flush=True)
    while True:
        connection, _ = listener.accept()
        connection.setblocking(False)
        client = Client(connection, room)
        following = time.monotonic()
        try:
            while True:
                readable, _, _ = select.select([connection], [], [], 0.002)
                if readable:
                    data = connection.recv(4096)
                    if not data:
                        break
                    connection.sendall(client.take(data.decode()).encode())
                if time.monotonic() >= following:
                    following = time.monotonic() + SCAN_SECONDS
                    room.walk()
                    connection.sendall(client.scan().encode())
        except (ConnectionError, BlockingIOError):
            pass
        connection.close()


if __name__ == "__main__":
    main()
