#!/usr/bin/env python3
"""Verify the WebSocket bridge and its real UDP output without an Apple TV."""

import importlib.util
import http.client
import os
from pathlib import Path
import socket
import socketserver
import struct
import subprocess
import tempfile
import threading
import time


ROOT = Path(__file__).resolve().parents[1]
module = importlib.util.spec_from_file_location("webpad", ROOT / "tools/test-webpad.py")
webpad = importlib.util.module_from_spec(module)
module.loader.exec_module(webpad)


with (
    tempfile.TemporaryDirectory() as temporary,
    socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as app,
    socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as home,
):
    directory = Path(temporary)
    app.bind(("127.0.0.1", 0))
    home.bind(("127.0.0.1", 0))
    input_port = app.getsockname()[1]
    pidfile = directory / "pid"
    power_log = directory / "power-actions"
    power_helper = directory / "power-helper"
    power_helper.write_text(
        '#!/bin/sh\nIFS= read -r key || exit 1\n'
        'test "$key" = 0123456789abcdef0123456789abcdef || exit 1\n'
        f'printf "%s\\n" "$1" >> "{power_log}"\n'
    )
    power_helper.chmod(0o700)
    pad_status = directory / "bluetooth"
    pad_status.write_text("player1 -\nplayer2 -\n")
    (directory / "atvremote.h").write_text(
        (ROOT / "sdk/atvremote.h").read_text()
        .replace("#define ATVREMOTE_PORT 37777", f"#define ATVREMOTE_PORT {input_port}")
        .replace("#define ATVREMOTE_INJECT_PORT 37778", f"#define ATVREMOTE_INJECT_PORT {home.getsockname()[1]}")
        .replace("/tmp/atvdev.pid", str(pidfile))
        .replace("/tmp/atvpad.status", str(pad_status))
    )
    (directory / "notify.h").write_text(
        'static inline const char *getprogname(void) { return "test"; }\n'
        'static inline int notify_post(const char *name) { (void)name; return 0; }\n'
        '#define NOTIFY_STATUS_OK 0\n'
    )
    text = (ROOT / "atvroms/atvromsd.c").read_text()
    text = text.replace("#include <CoreFoundation/CoreFoundation.h>", "")
    text = text.replace('#include "../sdk/atvremote.h"', '#include "atvremote.h"')
    text = text[:text.index("static void cfstr")] + "static void loadConsoles(void) {}\n" + text[text.index("static Console *consoleNamed"):]
    text = text[:text.index("int main(")] + """
int main(void) {
    signal(SIGPIPE, SIG_IGN);
    strcpy(localPowerKey, "0123456789abcdef0123456789abcdef\\n");
    serve(0);
    return 0;
}
"""
    source = directory / "server.c"
    source.write_text(text)
    binary = directory / "server"
    subprocess.run(
        ["cc", "-D_GNU_SOURCE",
         f'-DWEBPAD_LOCK_DIR="{temporary}"', "-I", temporary, "-I", ROOT / "atvroms",
         f'-DATVPOWER_PROGRAM="{power_helper}"',
         source, "-lz", "-lcrypto", "-o", binary],
        check=True,
    )

    class Handler(socketserver.BaseRequestHandler):
        def handle(self):
            subprocess.run([binary], stdin=self.request, check=True)

    with socketserver.ThreadingTCPServer(("127.0.0.1", 0), Handler) as server:
        server.daemon_threads = True
        worker = threading.Thread(target=server.serve_forever, daemon=True)
        worker.start()
        pidfile.write_text(f"{os.getpid()} Retro 5")
        app.settimeout(2)
        host = f"127.0.0.1:{server.server_address[1]}"
        webpad.test(host)

        def power_request(host_header, origin):
            connection = http.client.HTTPConnection(host, timeout=2)
            try:
                headers = {"Host": host_header, "X-ATV": "1"}
                if origin:
                    headers["Origin"] = origin
                connection.request("POST", "/api/power?action=reboot", headers=headers)
                response = connection.getresponse()
                response.read()
                return response.status
            finally:
                connection.close()

        assert power_request("127.0.0.1", None) == 403
        assert power_request("127.0.0.1", "http://other.invalid") == 403
        assert power_request("other.invalid", "http://other.invalid") == 403
        assert not power_log.exists()
        assert power_request("127.0.0.1", "http://127.0.0.1") == 202
        assert power_log.read_text() == "reboot\n"

        def packet():
            return struct.unpack("<III", app.recv(12))

        one = webpad.Pad(host, 1)
        two = webpad.Pad(host, 2)
        try:
            one.state(1 << 5, (-84, 0, 0, 62, 0, 0))
            assert {packet() for _ in range(3)} == {(0xf000, 5, 1), (0xf000, 0x100, 32768 - 84 * 258),
                                                   (0xf000, 0x103, 32768 + 62 * 258)}
            two.state(1 << 14, (0, 0, 0, 0, 0, 255))
            assert {packet() for _ in range(2)} == {(0xf001, 14, 1), (0xf001, 0x105, 32768 + 255 * 128)}
            neutral = {packet() for _ in range(5)}
            assert neutral == {(0xf000, 5, 0), (0xf000, 0x100, 32768), (0xf000, 0x103, 32768),
                               (0xf001, 14, 0), (0xf001, 0x105, 32768)}
            assert webpad.slots(host) == 0  # timeouts neutralize input without releasing the sessions
            two.state(1 << 14)
            app.settimeout(.18)
            try:
                packet()
                raise AssertionError("A held Start replayed after the watchdog released it")
            except socket.timeout:
                pass
            finally:
                app.settimeout(2)
            two.state()
            two.state(1 << 14)
            assert packet() == (0xf001, 14, 1)
            two.state()
            assert packet() == (0xf001, 14, 0)
            two.state(1 << 7)
            assert packet() == (0xf001, 7, 1)
            two.close()
            assert packet() == (0xf001, 7, 0)
            one.state(1 << 8)
            assert packet() == (0xf000, 8, 1)
            pad_status.write_text("player1 10:20:30:40:50:60 PlayStation\nplayer2 -\n")
            assert one.read() == (8, struct.pack("!H", 1008))
            assert packet() == (0xf000, 8, 0)
            assert webpad.slots(host) == 2
        finally:
            one.close()
            two.close()
        pad_status.write_text("player1 -\nplayer2 -\n")
        for _ in range(20):
            if webpad.slots(host) == 3:
                break
            time.sleep(.05)
        else:
            raise AssertionError("A controller slot is still held")
        pidfile.write_text(f"{os.getpid()} Retro 1")
        pad = webpad.Pad(host, 2)
        try:
            pad.state(axes=(80, -80, 0, 0, 0, 0))
            assert {packet(), packet()} == {(0xf001, 1, 1), (0xf001, 4, 1)}
            pad.state(axes=(48, -48, 0, 0, 0, 0))  # below press, above release
            pad.state(1 << 4, axes=(0, 0, 0, 0, 0, 0))
            assert packet() == (0xf001, 1, 0)
            pad.state()
            assert packet() == (0xf001, 4, 0)
            for player in (1, 2):
                controller = webpad.Pad(host, player) if player == 1 else pad
                try:
                    controller.state((1 << 13) | (1 << 14))
                    page = 0xf000 + player - 1
                    assert {packet(), packet()} == {(page, 13, 1), (page, 14, 1)}
                    controller.state()
                    assert {packet(), packet()} == {(page, 13, 0), (page, 14, 0)}
                finally:
                    if player == 1:
                        controller.close()
        finally:
            pad.close()
        pidfile.write_text("2147483647 Retro 5")
        home.settimeout(2)
        pad = webpad.Pad(host, 2)
        try:
            pad.state(axes=(84, 0, 0, 0, 0, 0))
            assert struct.unpack("<III", home.recv(12)) == (1, 0x8a, 1)
            pad.state()
            assert struct.unpack("<III", home.recv(12)) == (1, 0x8a, 0)
        finally:
            pad.close()
        server.shutdown()
    print("Verified both players' Select and Start, raw axes, digital diagonals and hysteresis, watchdog and disconnect.")
