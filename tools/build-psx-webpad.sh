#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
bash tools/build-psx.sh
stage=$(mktemp -d)
trap 'rm -rf "$stage"' EXIT
toolchain/atv-cc -O2 -Wall -Wno-unused-function atvroms/atvromsd.c \
    -framework CoreFoundation -lz -o "$stage/atvromsd"
toolchain/atv-cc -O2 -Wall -Wextra atvroms/atvpower.c -framework IOKit -o "$stage/atvpower"
cp -R apps/psx/PlayStation.app "$stage/"
cp atvroms/{index,remote}.html "$stage/"
cp atvroms/gamepad.webmanifest atvroms/gamepad-icon-{192,512}.png "$stage/"
cp build/screensaver/psx.jpg "$stage/"
cp tools/psx-webpad-install.sh "$stage/manage.sh"
cp docs/psx-webpad.md "$stage/README.md"
cp docs/controllers.md "$stage/"
mkdir -p "$stage/core-source"
cp build/pcsx-rearmed/COPYING "$stage/core-source/PCSX-COPYING"
cp tools/patches/pcsx-rearmed-ios-path-abi.patch "$stage/core-source/"
git -C build/pcsx-rearmed archive --format=tar.gz --prefix=pcsx-rearmed/ HEAD > "$stage/core-source/pcsx-rearmed.tar.gz"
git -C build/pcsx-rearmed rev-parse HEAD > "$stage/core-source/revision"
tar -czf build/atv2-psx-webpad-armv7.tar.gz -C "$stage" .
