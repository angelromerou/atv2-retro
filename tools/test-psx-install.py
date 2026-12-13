#!/usr/bin/env python3
"""Verify install and rollback against an isolated mock Apple TV filesystem."""

import os
from pathlib import Path
import subprocess
import tempfile


root = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory() as temporary:
    directory = Path(temporary)
    target, package, commands = (directory / name for name in ("target", "package", "commands"))
    package.mkdir()
    commands.mkdir()
    (target / "var/root").mkdir(parents=True)

    def create(base, name, content, mode=0o644):
        path = base / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content)
        path.chmod(mode)
        return path

    for name, result in {"id": "echo 0", "sysctl": "echo AppleTV2,1", "chown": "exit 0",
                         "su": "exit 0", "killall": "exit 0", "sleep": "exit 0"}.items():
        create(commands, name, "#!/bin/sh\n" + result + "\n", 0o755)
    create(commands, "launchctl", """#!/bin/sh
case "$1" in
  list) if [ -f "$TEST_JOB" ]; then echo '123 - com.atvdev.atvromsd'; fi ;;
  unload) rm -f "$TEST_JOB" ;;
  load)
    if [ -f "$TEST_FAIL" ] && grep -q '^new' "$TEST_SERVER"; then
      rm -f "$TEST_FAIL"
      exit 1
    fi
    touch "$TEST_JOB" ;;
  *) exit 1 ;;
esac
""", 0o755)

    target_web = target / "usr/share/atvroms"
    server = create(target, "usr/bin/atvromsd", "old server\n", 0o755)
    create(target, "Library/LaunchDaemons/com.atvdev.atvromsd.plist", "launchd\n")
    for name in ("index.html", "remote.html", "gamepad.html"):
        create(target_web, name, f"old {name}\n")
    photos = target / "Applications/AppleTV.app/DefaultNaturePhotos"
    old_photo = create(photos, "original.jpg", "existing photo\n")
    bios = create(target, "var/mobile/Documents/retro/system/psx/scph5502.bin", "existing BIOS\n")
    save = create(target, "var/mobile/Documents/retro/saves/psx/game.srm", "existing save\n")
    install = (root / "tools/psx-webpad-install.sh").read_text()
    for path in ("/var/root/", "/Applications/", "/usr/", "/Library/"):
        install = install.replace(path, str(target) + path)
    manage = create(package, "manage.sh", install)
    create(package, "atvromsd", "new server\n", 0o755)
    create(package, "PlayStation.app/Retro", "new app\n", 0o755)
    create(package, "PlayStation.app/core.dylib", "new core\n")
    for name in ("com.atvdev.appliance.psx.appliance", "com_atvdev_appliance_psx@720.png",
                 "com_atvdev_appliance_psx_shelf.png"):
        create(package, f"PlayStation.app/ATVMenu/{name}", "artwork\n")
    for name in ("index.html", "remote.html", "gamepad.webmanifest",
                 "gamepad-icon-192.png", "gamepad-icon-512.png", "psx.jpg"):
        create(package, name, f"new {name}\n")
    process, fail = directory / "job", directory / "load-failure"
    process.touch()
    env = dict(os.environ, PATH=f"{commands}:{os.environ['PATH']}", TEST_JOB=str(process),
               TEST_FAIL=str(fail), TEST_SERVER=str(server))

    def run(action, expected=0):
        result = subprocess.run(["sh", manage, action], env=env)
        assert result.returncode == expected

    run("install")
    assert server.read_text() == "new server\n" and process.exists()
    assert (target / "Applications/PlayStation.app/Retro").is_file()
    assert (target_web / "gamepad.webmanifest").is_file()
    assert not (target_web / "gamepad.html").exists()
    run("install", 1)
    run("rollback")
    assert server.read_text() == "old server\n" and process.exists()
    assert (target_web / "gamepad.html").read_text() == "old gamepad.html\n"
    assert not (target_web / "gamepad.webmanifest").exists()
    assert not (target / "Applications/PlayStation.app").exists()
    assert old_photo.read_text() == "existing photo\n"
    assert bios.read_text() == "existing BIOS\n"
    assert save.read_text() == "existing save\n"

    fail.touch()
    run("install", 1)
    assert server.read_text() == "old server\n" and process.exists()
    assert not (target / "Applications/PlayStation.app").exists()
    print("Verified PSX/Web Gamepad install, collision detection, rollback and recovery after a failed web launch.")
