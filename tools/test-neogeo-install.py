import os
from pathlib import Path
import re
import subprocess
import tarfile
import tempfile


with tempfile.TemporaryDirectory() as temp:
    temp = Path(temp)
    target = temp / "target"
    commands = temp / "mocks"
    commands.mkdir()
    with tarfile.open("build/atv2-neogeo-ios6-armv7.tar.gz") as archive:
        archive.extractall(temp, filter="data")
    manage = temp / "atv2-neogeo/manage.sh"
    script = manage.read_text()
    script = re.sub(r'(?<=[=\s"])/(?:var/root|Applications|System|usr/bin|usr/share|Library)(?=/)',
                    lambda match: str(target) + match[0], script)
    manage.write_text(script)

    def file(path, data, mode=0o644):
        destination = target / path
        destination.parent.mkdir(parents=True, exist_ok=True)
        destination.write_text(data)
        destination.chmod(mode)
        return destination

    def command(name, body):
        path = commands / name
        path.write_text("#!/bin/sh\n" + body)
        path.chmod(0o755)

    command("id", "echo 0")
    command("sysctl", "echo AppleTV2,1")
    for name in ("chown", "killall", "su", "sleep"):
        command(name, "exit 0")
    command("launchctl", '''
case "$1" in
    list) if [ -f "$MOCK_JOB" ]; then echo '123 - com.atvdev.atvromsd'; fi ;;
    unload) rm -f "$MOCK_JOB" ;;
    load) if [ "$MOCK_FAIL_NEW" = 1 ] && ! grep -q '^original$' "$MOCK_DAEMON"; then exit 1; fi
          touch "$MOCK_JOB" ;;
esac
''')
    (target / "var/root").mkdir(parents=True)
    service = file("usr/bin/atvromsd", "original\n", 0o755)
    page = file("usr/share/atvroms/index.html", "original page")
    existing_console = file("Applications/NES.app/Retro", "NES")
    file("Applications/AppleTV.app/existing-entry", "menu")
    stock_photo = file("Applications/AppleTV.app/DefaultNaturePhotos/existing.jpg", "photo")
    file("System/Library/CoreServices/SystemVersion.plist", "<string>6.1.4</string>")
    file("Library/LaunchDaemons/com.atvdev.atvromsd.plist", "launchd")
    launcher = file("Library/MobileSubstrate/DynamicLibraries/ATVLaunch.dylib", "existing tweak")
    job = file("job-running", "")
    bios = file("var/mobile/Media/ROMs/neogeo/neogeo.zip", "existing BIOS")
    env = dict(os.environ, PATH=f"{commands}:{os.environ['PATH']}", MOCK_JOB=str(job), MOCK_DAEMON=str(service),
               MOCK_FAIL_NEW="0")

    def run(action, success, **overrides):
        result = subprocess.run(["sh", manage, action], env=env | overrides, text=True, capture_output=True)
        print(result.stdout.strip(), result.stderr.strip())
        assert (result.returncode == 0) == success

    def original_restored():
        assert job.exists() and service.read_text() == "original\n" and page.read_text() == "original page"
        assert launcher.read_text() == "existing tweak" and existing_console.read_text() == "NES"
        assert bios.read_text() == "existing BIOS" and not (target / "Applications/NeoGeo.app").exists()
        assert not any((target / "Applications/AppleTV.app").glob("*neogeo*"))
        assert stock_photo.read_text() == "photo" and not stock_photo.with_name("atv2-retro-neogeo.jpg").exists()

    run("install", True)
    assert (target / "Applications/NeoGeo.app/core.dylib").is_file()
    assert (target / "Applications/AppleTV.app/com.atvdev.appliance.neogeo.appliance").is_file()
    assert (target / "Applications/AppleTV.app/com_atvdev_appliance_neogeo_shelf.png").is_file()
    assert stock_photo.with_name("atv2-retro-neogeo.jpg").is_file()
    assert page.read_text() != "original page"
    run("install", False)
    run("rollback", True)
    original_restored()
    run("install", False, MOCK_FAIL_NEW="1")
    original_restored()
    print("Installer checks passed (install, collision, rollback, service-start failure).")
