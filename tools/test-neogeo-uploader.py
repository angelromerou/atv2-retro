import io
import json
from pathlib import Path
import random
import socket
import subprocess
import tempfile
import urllib.parse
import zipfile


def archive(name, content):
    buffer = io.BytesIO()
    with zipfile.ZipFile(buffer, "w", compression=zipfile.ZIP_DEFLATED) as z:
        z.writestr(name, content)
    return buffer.getvalue()


with tempfile.TemporaryDirectory() as temp:
    directory = Path(temp)
    romdir = directory / "roms"
    code = Path("atvroms/atvromsd.c").read_text()
    code = code.replace("#include <CoreFoundation/CoreFoundation.h>", "#include <stdint.h>")
    code = code.replace('#include "../sdk/atvremote.h"', f'''
#include "../sdk/atvremote.h"
#undef ATVGAME_ROM_DIR
#undef ATVSHOT_FILE
#define ATVGAME_ROM_DIR "{romdir}"
#define ATVSHOT_FILE "{directory / "unused.png"}"
''')
    start = code.index("static void cfstr")
    end = code.index("static Console *consoleNamed", start)
    code = code[:start] + """
static void loadConsoles(void) {
    consoles[0] = (Console){ "gb", "Game Boy", {"gb", "gbc"}, 2 };
    consoles[1] = (Console){ "neogeo", "Neo Geo", {"zip"}, 1 };
    consoles[2] = (Console){ "psx", "PlayStation", {"bin", "cue", "m3u", "iso"}, 4 };
    nconsoles = 3;
}
""" + code[end:]
    code = code[:code.index("int main(")] + """
int main(void) {
    serve(0);
    return 0;
}
"""
    source = directory / "server.c"
    source.write_text(code)
    server = directory / "server"
    (directory / "notify.h").write_text("""
static inline const char *getprogname(void) { return "test"; }
static inline int notify_post(const char *name) { (void)name; return 0; }
#define NOTIFY_STATUS_OK 0
""")
    subprocess.run(["cc", "-D_GNU_SOURCE",
                    "-I", str(directory), "-I", "atvroms", "-Wall", "-Wextra", "-Wno-unused-parameter",
                    "-Wno-unused-function", str(source),
                    "-lz", "-lcrypto", "-o", str(server)], check=True)

    def request(method, path, body=b""):
        client, connection = socket.socketpair()
        with client, connection, subprocess.Popen([server], stdin=connection) as process:
            connection.close()
            client.sendall(f"{method} {path} HTTP/1.0\r\nX-ATV: 1\r\nContent-Length: {len(body)}\r\n\r\n".encode() + body)
            client.shutdown(socket.SHUT_WR)
            with client.makefile("rb") as stream:
                status, payload = stream.read().split(b"\r\n\r\n", 1)
            assert process.wait() == 0
        return int(status.split()[1]), json.loads(payload)

    def upload(name, body, system=None):
        parameters = {"name": name}
        if system is not None:
            parameters["system"] = system
        return request("POST", "/api/upload?" + urllib.parse.urlencode(parameters), body)

    def disc_zip(entries, compression=zipfile.ZIP_DEFLATED):
        blob = io.BytesIO()
        with zipfile.ZipFile(blob, "w", compression=compression) as output:
            for name, body in entries.items():
                output.writestr(name, body)
        return blob.getvalue()

    neo = archive("program.rom", random.Random(12).randbytes(100000))
    bios = archive("firmware.rom", b"synthetic upload only")
    assert upload("mslug.ZIP", neo, "neogeo")[1]["saved"] == ["mslug.zip"]
    assert (romdir / "neogeo/mslug.zip").read_bytes() == neo
    assert upload("NEOGEO.ZIP", bios)[1]["bios"]
    assert (romdir / "neogeo/neogeo.zip").read_bytes() == bios
    assert upload("bad.zip", b"plain data", "neogeo")[0] == 400
    assert upload("bare.rom", b"test", "neogeo")[0] == 400
    assert upload("legacy.zip", archive("nested/one.gb", b"old"))[1]["saved"] == ["one.gb"]
    assert upload("legacy2.zip", archive("two.gbc", b"old"), "gb")[1]["saved"] == ["two.gbc"]
    assert (romdir / "gb/one.gb").read_bytes() == b"old"
    assert upload("wrapped.zip", archive("nested.zip", neo))[0] == 400
    assert request("POST", "/api/delete?system=neogeo&name=NEOGEO.ZIP")[0] == 400
    status, consoles = request("GET", "/api/consoles")
    assert status == 200 and consoles[1]["games"] == ["mslug.zip"]
    assert consoles[0]["games"] == ["one.gb", "two.gbc"]
    assert consoles[1]["bios"]["present"] and consoles[0]["bios"]["kind"] == "gb"
    assert not consoles[2]["bios"]["present"]
    assert upload("track.bin", b"raw")[0] == 400
    assert upload("scph5501.bin", bytes(524288), "psx")[0] == 400
    sheet = b'FILE "track.bin" BINARY\n TRACK 01 MODE2/2352\n INDEX 01 00:00:00\n'
    assert upload("track.bin", b"raw", "psx")[0] == 200
    assert upload("single.cue", sheet, "psx")[0] == 200
    assert request("GET", "/api/consoles")[1][2]["games"] == ["single.cue"]
    discs = {
        "disc 1.cue": sheet,
        "disc 2.cue": sheet.replace(b"track.bin", b"track 2.bin"),
        "track.bin": b"raw 1" * 10000,
        "track 2.bin": b"raw 2" * 10000,
        "two discs.m3u": b"disc 1.cue\ndisc 2.cue\n",
    }
    assert upload("disc.zip", disc_zip(discs), "psx")[1]["saved"] == ["disc.psxset"]
    assert request("GET", "/api/consoles")[1][2]["games"] == ["disc.psxset", "single.cue"]
    assert (romdir / "psx/disc.psxset/track 2.bin").read_bytes() == discs["track 2.bin"]
    assert upload("escape.zip", disc_zip({"../other.bin": b"a"}), "psx")[0] == 400
    assert upload("escape2.zip", disc_zip({"other.cue": sheet.replace(b"track.bin", b"../track.bin")}), "psx")[0] == 400
    invalid_crc = disc_zip({"bad.bin": b"disc contents"}, zipfile.ZIP_STORED).replace(b"disc contents", b"fake contents")
    assert upload("crc.zip", invalid_crc, "psx")[0] == 400
    assert request("POST", "/api/delete?system=psx&name=disc.psxset")[0] == 200
    assert request("GET", "/api/consoles")[1][2]["games"] == ["single.cue"]
    print("Uploader checks passed (legacy ZIPs, Neo Geo game/BIOS, PSX disc grouping, CRC, path validation and deletion).")
