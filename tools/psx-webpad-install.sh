#!/bin/sh
set -eu
case ${1:-} in install|rollback) action=$1 ;; *) echo "Usage: sh manage.sh install|rollback" >&2; exit 2 ;; esac
[ "$(id -u)" = 0 ] && [ "$(sysctl -n hw.machine)" = AppleTV2,1 ]
cd "$(dirname "$0")"
package=$PWD
umask 022
state=/var/root/atv2-retro-psx-webpad
app=/Applications/PlayStation.app
menu=/Applications/AppleTV.app
saver=$menu/DefaultNaturePhotos/atv2-retro-psx.jpg
web=/usr/share/atvroms
server=/usr/bin/atvromsd
job=/Library/LaunchDaemons/com.atvdev.atvromsd.plist
label='com[.]atvdev[.]atvromsd$'
entry=com.atvdev.appliance.psx.appliance
icon=com_atvdev_appliance_psx@720.png
shelf=com_atvdev_appliance_psx_shelf.png
webpad_assets="gamepad.webmanifest gamepad-icon-192.png gamepad-icon-512.png"
webpad_files="gamepad.html $webpad_assets"

replace() {
    cp -p "$1" "$2.psx-new" && chown root:wheel "$2.psx-new" &&
        chmod "$3" "$2.psx-new" && mv -f "$2.psx-new" "$2"
}
stop_web() {
    if launchctl list | grep -Eq "[[:space:]]$label"; then launchctl unload "$job"; fi
}
start_web() {
    launchctl load "$job" || return 1
    for attempt in 1 2 3 4 5; do
        sleep 1
        if launchctl list | grep -Eq "^[[:space:]]*[0-9]+[[:space:]].*[[:space:]]$label"; then return 0; fi
    done
    return 1
}
refresh_menu() {
    (cd / && su mobile -c uicache) && killall AppleTV
}
restore() {
    stop_web && replace "$state/atvromsd" "$server" 755 &&
        replace "$state/index.html" "$web/index.html" 644 &&
        replace "$state/remote.html" "$web/remote.html" 644 &&
        rm -f "$menu/$entry" "$menu/$icon" "$menu/$shelf" "$saver" &&
        rm -rf "$app" || return 1
    for file in $webpad_files; do
        if [ -f "$state/$file" ]; then replace "$state/$file" "$web/$file" 644 || return 1
        else rm -f "$web/$file" || return 1; fi
    done
    start_web && refresh_menu || return 1
    for file in $webpad_files; do rm -f "$state/$file"; done
    rm -f "$state/atvromsd" "$state/index.html" "$state/remote.html" "$state/ready"
    rmdir "$state"
}
restore_on_error=0
lock=$state.lock
mkdir -m 700 "$lock"
finish() {
    result=$?
    trap - 0 HUP INT TERM
    if [ "$result" -ne 0 ] && [ "$restore_on_error" -eq 1 ]; then
        restore || echo "Rollback incomplete. Backup: $state" >&2
    fi
    rmdir "$lock" || true
    exit "$result"
}
trap finish 0
trap 'exit 1' HUP INT TERM

if [ "$action" = rollback ]; then
    [ -f "$state/ready" ]
    restore
    exit 0
fi

[ -x "$package/PlayStation.app/Retro" ] && [ -f "$package/PlayStation.app/core.dylib" ] &&
    [ -x "$package/atvromsd" ] && [ -f "$job" ] && [ -x "$server" ]
for file in "$state" "$app" "$menu/$entry" "$menu/$icon" "$menu/$shelf" "$saver"; do
    if [ -e "$file" ] || [ -L "$file" ]; then echo "Already exists: $file" >&2; exit 1; fi
done
mkdir -m 700 "$state"
if ! (cp -p "$server" "$web/index.html" "$web/remote.html" "$state/" && touch "$state/ready"); then
    rm -f "$state/atvromsd" "$state/index.html" "$state/remote.html"
    rmdir "$state"
    exit 1
fi
for file in $webpad_files; do
    if [ -f "$web/$file" ]; then cp -p "$web/$file" "$state/"; fi
done
restore_on_error=1

cp -R "$package/PlayStation.app" "$app"
chown -R root:wheel "$app"
for file in "$entry" "$icon" "$shelf"; do replace "$app/ATVMenu/$file" "$menu/$file" 644; done
if [ -f "$package/psx.jpg" ] && [ -d "$menu/DefaultNaturePhotos" ]; then replace "$package/psx.jpg" "$saver" 644; fi
stop_web
replace "$package/atvromsd" "$server" 755
for file in index.html remote.html $webpad_assets; do replace "$package/$file" "$web/$file" 644; done
rm -f "$web/gamepad.html"
start_web
refresh_menu
restore_on_error=0
echo "PlayStation and Web Gamepad installed. Rollback backup: $state"
