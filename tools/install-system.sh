#!/bin/bash
# Installs/updates the system pieces on the Apple TV: ATVLaunch tweak, atvopen, atvpadd and atvromsd (+ launchd jobs),
# and the console-logo screensaver photos (build/screensaver, from tools/make-menu.py).
# Restarts the AppleTV UI and the controller service. Usage (Git Bash): tools/install-system.sh
set -e
HOST=${ATV_HOST:-192.168.0.101}; PASS=${ATV_PASS:-alpine}
cd "$(dirname "$0")/.."
pscp -batch -q -pw "$PASS" -scp atvlaunch/ATVLaunch.dylib atvlaunch/ATVLaunch.plist atvlaunch/atvopen \
  atvpad/atvpadd atvpad/com.atvdev.atvpadd.plist atvroms/atvromsd atvroms/com.atvdev.atvromsd.plist   atvroms/index.html atvroms/remote.html atvroms/gamepad.webmanifest atvroms/gamepad-icon-{192,512}.png root@$HOST:/tmp/
pscp -batch -q -pw "$PASS" -scp -r build/screensaver root@$HOST:/tmp/
plink -batch -ssh -pw "$PASS" root@$HOST '
  cd /tmp
  mv ATVLaunch.dylib ATVLaunch.plist /Library/MobileSubstrate/DynamicLibraries/
  mv atvopen /usr/bin/ && chmod 755 /usr/bin/atvopen
  launchctl unload /Library/LaunchDaemons/com.atvdev.atvpadd.plist 2>/dev/null; killall atvpadd 2>/dev/null; sleep 2
  mv atvpadd /usr/bin/ && chmod 755 /usr/bin/atvpadd
  mv com.atvdev.atvpadd.plist /Library/LaunchDaemons/ && chown root:wheel /Library/LaunchDaemons/com.atvdev.atvpadd.plist
  atvpadd selftest
  launchctl unload /Library/LaunchDaemons/com.atvdev.atvromsd.plist 2>/dev/null
  mv atvromsd /usr/bin/ && chmod 755 /usr/bin/atvromsd
  chown -R mobile:mobile /var/mobile/Media/ROMs 2>/dev/null  # older installs ran the selftest as root, leaving it root-owned
  su mobile -c "atvromsd selftest"  # as root it would create the ROM folder that the mobile-run daemon must write to
  mkdir -p /usr/share/atvroms && mv index.html remote.html gamepad.webmanifest gamepad-icon-192.png gamepad-icon-512.png /usr/share/atvroms/
  mv com.atvdev.atvromsd.plist /Library/LaunchDaemons/ && chown root:wheel /Library/LaunchDaemons/com.atvdev.atvromsd.plist
  launchctl load /Library/LaunchDaemons/com.atvdev.atvromsd.plist
  P=/Applications/AppleTV.app/DefaultNaturePhotos B=/var/mobile/Library/atvdev/DefaultNaturePhotos.orig
  # Back up the stock photos once. Later updates only replace the five base photos.
  if [ ! -d "$B" ]; then
    mkdir -p "${B%/*}" && cp -a "$P" "$B" || exit 1
    for photo in "$B"/*; do
      case "${photo##*/}" in atv2-retro-*.jpg) ;; *) rm -f "$P/${photo##*/}" || exit 1 ;; esac
    done
  fi
  for kind in nes snes md gb gba; do
    mv "screensaver/$kind.jpg" "$P/" || exit 1
  done
  rm -rf screensaver
  killall AppleTV
  launchctl load /Library/LaunchDaemons/com.atvdev.atvpadd.plist
  echo installed'
