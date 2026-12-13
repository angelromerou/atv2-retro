#!/bin/sh
# Run manually as root on the Apple TV, from the extracted Neo Geo package.
set -eu
case ${1:-} in install|rollback) action=$1 ;; *) echo "Usage: sh manage.sh install|rollback" >&2; exit 2 ;; esac

if [ "$(id -u)" != 0 ] || [ "$(sysctl -n hw.machine)" != AppleTV2,1 ] ||
   ! grep -q '<string>6.1.4</string>' /System/Library/CoreServices/SystemVersion.plist; then
    echo "This package requires root on an Apple TV 2 running iOS 6.1.4." >&2
    exit 1
fi

package=$(cd "$(dirname "$0")" && pwd)
cd /
umask 022
state=/var/root/atv2-retro-neogeo
lock=$state.lock
app=/Applications/NeoGeo.app
menu=/Applications/AppleTV.app
entry=com.atvdev.appliance.neogeo.appliance
icon=com_atvdev_appliance_neogeo@720.png
shelf=com_atvdev_appliance_neogeo_shelf.png
saver=$menu/DefaultNaturePhotos/atv2-retro-neogeo.jpg
daemon=/usr/bin/atvromsd
page=/usr/share/atvroms/index.html
job=/Library/LaunchDaemons/com.atvdev.atvromsd.plist
label_pattern='com[.]atvdev[.]atvromsd$'
restore_on_error=0

fail() { echo "$*" >&2; exit 1; }
job_loaded() { launchctl list | grep -Eq "[[:space:]]$label_pattern"; }
job_running() { launchctl list | grep -Eq "^[[:space:]]*[0-9]+[[:space:]].*[[:space:]]$label_pattern"; }
stop_job() { if job_loaded; then launchctl unload "$job"; fi; }
start_job() {
    launchctl load "$job" || return 1
    for attempt in 1 2 3 4 5; do
        if job_running; then sleep 1; job_running && return 0; fi
        sleep 1
    done
    return 1
}

replace_file() {
    cp -p "$1" "$2.atv2-neogeo" &&
        chown root:wheel "$2.atv2-neogeo" &&
        chmod "$3" "$2.atv2-neogeo" &&
        mv -f "$2.atv2-neogeo" "$2"
}

refresh_menu() {
    su mobile -c uicache || return 1
    # launchd relaunches the Apple TV UI and loads its existing ATVLaunch tweak.
    killall AppleTV
}

restore() {
    [ -f "$state/atvromsd" ] && [ -f "$state/index.html" ] || return 1
    stop_job || return 1
    replace_file "$state/atvromsd" "$daemon" 755 || return 1
    replace_file "$state/index.html" "$page" 644 || return 1
    for path in "$menu/$entry" "$menu/$icon" "$menu/$shelf" "$saver"; do
        rm -f "$path" "$path.atv2-neogeo" || return 1
    done
    rm -rf "$app" || return 1
    start_job || return 1
    refresh_menu || return 1
    rm -f "$state/atvromsd" "$state/index.html" "$state/ready" || return 1
    rmdir "$state"
}

finish() {
    status=$?
    trap - 0 HUP INT TERM
    if [ "$status" -ne 0 ] && [ "$restore_on_error" -eq 1 ]; then
        echo "Install failed. Restoring the previous ROM service and menu." >&2
        restore || echo "Automatic rollback needs attention. Backups are in $state." >&2
    fi
    rmdir "$lock" || true
    exit "$status"
}

mkdir -m 700 "$lock" || fail "Neo Geo management is already running, or its lock needs inspection."
trap finish 0
trap 'exit 1' HUP INT TERM

if [ "$action" = rollback ]; then
    [ -f "$state/ready" ] || fail "No Neo Geo installation backup found in $state."
    restore || fail "Rollback incomplete. Backups remain in $state. Retry rollback after checking the error."
    echo "Neo Geo removed. Original ROM service restored. Neo Geo ROMs and saves were kept."
    exit 0
fi

[ -x "$daemon" ] && [ -f "$page" ] && [ -f "$job" ] && job_running ||
    fail "The original atv2-retro ROM service must be running."
[ -f /Library/MobileSubstrate/DynamicLibraries/ATVLaunch.dylib ] || fail "The existing ATVLaunch tweak is required."
[ -x "$package/NeoGeo.app/Retro" ] && [ -f "$package/NeoGeo.app/core.dylib" ] &&
    [ -f "$package/NeoGeo.app/Info.plist" ] && [ -x "$package/atvroms/atvromsd" ] &&
    [ -f "$package/atvroms/index.html" ] && [ -f "$package/NeoGeo.app/ATVMenu/$entry" ] &&
    [ -f "$package/NeoGeo.app/ATVMenu/$icon" ] && [ -f "$package/NeoGeo.app/ATVMenu/$shelf" ] &&
    [ -f "$package/neogeo.jpg" ] || fail "Package files are missing."
for path in "$state" "$app" "$menu/$entry" "$menu/$icon" "$menu/$shelf" "$saver" \
            "$menu/$entry.atv2-neogeo" "$menu/$icon.atv2-neogeo" "$menu/$shelf.atv2-neogeo" \
            "$saver.atv2-neogeo" "$daemon.atv2-neogeo" "$page.atv2-neogeo"; do
    if [ -e "$path" ] || [ -L "$path" ]; then fail "Existing path requires inspection: $path"; fi
done

mkdir -m 700 "$state"
if ! (cp -p "$daemon" "$state/atvromsd" && cp -p "$page" "$state/index.html" && touch "$state/ready"); then
    rm -f "$state/atvromsd" "$state/index.html" "$state/ready"
    rmdir "$state"
    fail "Could not back up the ROM service."
fi
restore_on_error=1

cp -R "$package/NeoGeo.app" "$app"
chown -R root:wheel "$app"
chmod 755 "$app/Retro"
replace_file "$package/NeoGeo.app/ATVMenu/$entry" "$menu/$entry" 644
replace_file "$package/NeoGeo.app/ATVMenu/$icon" "$menu/$icon" 644
replace_file "$package/NeoGeo.app/ATVMenu/$shelf" "$menu/$shelf" 644
if [ -d "$menu/DefaultNaturePhotos" ]; then
    replace_file "$package/neogeo.jpg" "$saver" 644
fi
stop_job
replace_file "$package/atvroms/atvromsd" "$daemon" 755
replace_file "$package/atvroms/index.html" "$page" 644
start_job || fail "Updated ROM service did not stay running."
refresh_menu || fail "Could not refresh the Apple TV menu."
restore_on_error=0
echo "Neo Geo installed. Backup: $state"
