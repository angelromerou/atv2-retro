#!/usr/bin/env python3
"""Use the standard library to verify the Web Gamepad protocol on a LAN Apple TV."""

import argparse
import base64
from contextlib import closing
import hashlib
import http.client
import json
import os
import socket
import statistics
import struct
import time


class Pad:
    def __init__(self, host, player, expected=101, origin=None):
        address, separator, port = host.partition(":")
        self.socket = socket.create_connection((address, int(port) if separator else 80), timeout=4)
        self.socket.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.stream = self.socket.makefile("rb")
        key = base64.b64encode(os.urandom(16)).decode()
        request = (
            f"GET /gamepad/ws?player={player} HTTP/1.1\r\n"
            f"Host: {host}\r\nOrigin: {origin or 'http://' + host}\r\n"
            f"Sec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n"
            "Upgrade: websocket\r\nConnection: Upgrade\r\n\r\n"
        )
        self.socket.sendall(request.encode())
        status = int(self.stream.readline().split()[1])
        assert status == expected, (player, status, expected)
        headers = {}
        while (line := self.stream.readline().strip()):
            name, value = line.split(b":", 1)
            headers[name.lower()] = value.strip()
        if status != 101:
            self.close()
            return
        accept = base64.b64encode(hashlib.sha1((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest())
        assert headers[b"sec-websocket-accept"] == accept
        kind, payload = self.read()
        hello = json.loads(payload)
        assert kind == 1 and hello["version"] == 1 and hello["player"] == player
        self.token = hello["token"]
        self.seq = 0

    def close(self):
        self.stream.close()
        self.socket.close()

    def frame(self, opcode, data):
        mask = os.urandom(4)
        encoded = bytes(byte ^ mask[index % 4] for index, byte in enumerate(data))
        self.socket.sendall(bytes([0x80 | opcode, 0x80 | len(data)]) + mask + encoded)

    def read(self):
        first, length = self.stream.read(2)
        assert first & 0x80 and length < 126
        return first & 15, self.stream.read(length)

    def state(self, buttons=0, axes=(0, 0, 0, 0, 0, 0)):
        self.seq += 1
        self.frame(2, struct.pack("<BIIIbbbbBB", 1, self.token, self.seq, buttons, *axes))

    def ping(self, nonce):
        sent = time.perf_counter()
        packet = struct.pack("<BII", 2, self.token, nonce)
        self.frame(2, packet)
        assert self.read() == (2, packet)
        return (time.perf_counter() - sent) * 1000


def slots(host):
    with closing(http.client.HTTPConnection(host, timeout=4)) as connection:
        connection.request("GET", "/api/gamepad/slots")
        return json.loads(connection.getresponse().read())["available"]


def test(host):
    available = slots(host)
    if available != 3:
        raise SystemExit("Free both test slots before running the two-player protocol test.")
    Pad(host, 1, expected=403, origin="http://example.invalid")
    one = Pad(host, 1)
    two = Pad(host, 2)
    try:
        assert slots(host) == 0
        Pad(host, 1, expected=409)
        rtt = []
        for i in range(40):
            one.state()
            two.state()
            rtt.append(one.ping(i))
            rtt.append(two.ping(i))
            time.sleep(.025)
        one.frame(2, b"wrong")
        kind, code = one.read()
        assert kind == 8 and struct.unpack("!H", code)[0] == 1002
        two.state()
        assert two.ping(100) < 4000
        print(f"Two exclusive sessions, Origin validation, clean framing and rejection verified. "
              f"Median RTT {statistics.median(rtt):.1f} ms, p95 {sorted(rtt)[75]:.1f} ms.")
    finally:
        one.close()
        two.close()
    for _ in range(15):
        if slots(host) == 3:
            print("Both slots released.")
            return
        time.sleep(.1)
    raise AssertionError("A controller slot is still held")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("host")
    parser.add_argument("--player", type=int, default=1, choices=(1, 2))
    parser.add_argument("--tap", action="append", help="Send a button or chord such as cross or select+l3")
    parser.add_argument("--gap", type=float, default=.65, help="Seconds after each test tap")
    args = parser.parse_args()
    if not args.tap:
        test(args.host)
    else:
        buttons = {name: 1 << (index + 1) for index, name in enumerate(
            "up down left right cross circle square triangle l1 r1 l2 r2 select start l3 r3 home".split()
        )}
        with closing(Pad(args.host, args.player)) as pad:
            for chord in args.tap:
                mask = 0
                for button in chord.split("+"):
                    mask |= buttons[button]
                pad.state(mask)
                time.sleep(.14)
                pad.state()
                time.sleep(args.gap)
