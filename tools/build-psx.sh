#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
root=$PWD
revision=739260736b4d6ab22921ffd2391762476199c434
source=build/pcsx-rearmed
url=https://github.com/libretro/pcsx_rearmed.git
mkdir -p build/cores
if [ ! -d "$source/.git" ]; then git init -q "$source"; fi
if ! git -C "$source" cat-file -e "$revision^{commit}" 2>/dev/null; then
    git -C "$source" fetch -q --depth 1 "$url" "$revision"
fi
git -C "$source" -c advice.detachedHead=false checkout -q --detach "$revision"
patch="$root/tools/patches/pcsx-rearmed-ios-path-abi.patch"
if ! git -C "$source" apply --reverse --check "$patch" >/dev/null 2>&1; then
    git -C "$source" apply "$patch"
fi

opt=${PSX_OPT:-3}
drc=${PSX_DYNAREC:-ari64}
chd=${PSX_CHD:-0}
case "$opt:$drc:$chd" in [23]:ari64:[01]|[23]:0:[01]) ;; *) exit 2 ;; esac
(
    cd "$source"
    export ATV_CFLAGS="-miphoneos-version-min=6.0 -O$opt"
    # This upstream gas-preprocessor detects the architecture from the -arch argument.
    make -f Makefile.libretro -j"${JOBS:-6}" platform=ios \
        IOSSDK="$HOME/atv/sdks/iPhoneOS6.1.sdk" \
        CC="$root/toolchain/atv-cc" CXX="$root/toolchain/atv-c++" LD="$root/toolchain/atv-cc" \
        CC_AS="perl ./tools/gas-preprocessor.pl $root/toolchain/atv-cc -arch armv7" \
        AR=llvm-ar OBJDIR="obj/atv2-pathabi-$drc-chd$chd-O$opt" DYNAREC="$drc" HAVE_CHD="$chd" \
        HAVE_PHYSICAL_CDROM=0 USE_ASYNC_CDROM=0 USE_ASYNC_GPU=0 USE_ASYNC_SPU=0 \
        NDRC_THREAD=0 USE_LIBRETRO_VFS=0
)
cp "$source/pcsx_rearmed_libretro_ios.dylib" build/cores/pcsx_rearmed.dylib
menu_options=(--psx)
if [ "$chd" = 1 ]; then menu_options+=(--psx-chd); fi
python3 tools/make-menu.py "${menu_options[@]}"
bash apps/retro/build.sh
app=apps/psx/PlayStation.app
cp apps/retro/build/Retro "$app/Retro"
cp build/cores/pcsx_rearmed.dylib "$app/core.dylib"
if command -v ldid >/dev/null; then ldid -S "$app/Retro"; fi
file "$app/Retro" "$app/core.dylib"
otool="$HOME/atv/toolchain/bin/arm-apple-darwin11-otool"
"$otool" -l "$app/core.dylib" | sed -n '/LC_VERSION_MIN_IPHONEOS/,+4p'
"$otool" -L "$app/core.dylib"
