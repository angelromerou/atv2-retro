#!/usr/bin/env bash
# WSL Ubuntu. Reuses toolchain/setup.sh and builds a standalone add-on under build/.
set -euo pipefail
cd "$(dirname "$0")/.."
repo=$PWD
revision=e092097037d494c50d17c5144a2758d68538061b
url=https://github.com/libretro/fbalpha2012_neogeo.git
core="$repo/build/fbalpha2012-neogeo"
patch="$repo/tools/patches/fbalpha2012-neogeo.patch"
mkdir -p build
if [[ ! -d "$core/.git" ]]; then
    git init -q "$core"
fi
if ! git -C "$core" cat-file -e "$revision^{commit}" 2>/dev/null; then
    git -C "$core" fetch -q --depth 1 "$url" "$revision"
fi
if [[ $(git -C "$core" rev-parse --verify HEAD 2>/dev/null || true) != "$revision" ]]; then
    git -C "$core" -c advice.detachedHead=false checkout -q --detach "$revision"
fi
if git -C "$core" apply --check "$patch" 2>/dev/null; then
    git -C "$core" apply "$patch"
else
    git -C "$core" apply --reverse --check "$patch"
fi

if [[ ! -x toolchain/atv-cc || ! -x toolchain/atv-c++ ]]; then
    chmod u+x toolchain/atv-cc toolchain/atv-c++
fi
if [[ ! -x "$HOME/atv/toolchain/bin/arm-apple-darwin11-ld" ]]; then
    echo "Run bash toolchain/setup.sh before building Neo Geo." >&2
    exit 1
fi

flags=( -f makefile.libretro platform=ios IOSSDK=/unused EXTERNAL_ZLIB=1
        CC="$repo/toolchain/atv-cc" CXX="$repo/toolchain/atv-c++"
        LD="$repo/toolchain/atv-c++" AR=llvm-ar )
make -C "$core" "${flags[@]}" clean >/dev/null
if ! ATV_CFLAGS="-mcpu=cortex-a8 -marm" make -C "$core" "${flags[@]}" -j"$(nproc)" > build/neogeo-core.log 2>&1; then
    tail -n 40 build/neogeo-core.log >&2
    exit 1
fi

python3 tools/make-menu.py --neogeo
bash apps/retro/build.sh
stage=$(mktemp -d "$repo/build/atv2-neogeo.XXXXXX")
trap 'rm -rf -- "$stage"' EXIT
package="$stage/atv2-neogeo"
mkdir -p "$package/atvroms" "$package/core-source"
cp -R apps/neogeo/NeoGeo.app "$package/"
cp build/screensaver/neogeo.jpg "$package/"
install -m 755 apps/retro/build/Retro "$package/NeoGeo.app/Retro"
install -m 755 "$core/fbalpha2012_neogeo_libretro_ios.dylib" "$package/NeoGeo.app/core.dylib"
toolchain/atv-cc -O2 -Wall -Wno-unused-function atvroms/atvromsd.c \
    -framework CoreFoundation -lz -o "$package/atvroms/atvromsd"
cp atvroms/index.html "$package/atvroms/"
cp tools/neogeo-install.sh "$package/manage.sh"
cp docs/neogeo.md "$package/README.md"
cp docs/controllers.md "$package/"
cp "$core/src/license.txt" "$package/core-source/FB-Alpha-license.txt"
cp "$patch" "$package/core-source/"
printf '%s/tree/%s\n' "${url%.git}" "$revision" > "$package/core-source/upstream.txt"
printf 'Build: make -f makefile.libretro platform=ios EXTERNAL_ZLIB=1 (see tools/build-neogeo.sh)\n' \
    >> "$package/core-source/upstream.txt"

for binary in "$package/NeoGeo.app/Retro" "$package/NeoGeo.app/core.dylib" "$package/atvroms/atvromsd"; do
    header=$(llvm-objdump --macho --private-headers "$binary")
    grep -q 'ARM[[:space:]]*V7' <<< "$header"
    grep -A3 'LC_VERSION_MIN_IPHONEOS' <<< "$header" | grep -q 'version 6\.0'
done
symbols=$(llvm-nm --defined-only "$package/NeoGeo.app/core.dylib")
for symbol in retro_init retro_get_system_info retro_load_game retro_run retro_deinit; do
    grep -q " _${symbol}$" <<< "$symbols"
done
(cd "$package" && find . -type f ! -name SHA256SUMS -print0 | sort -z | xargs -0 sha256sum > SHA256SUMS)
tar -C "$stage" -czf "$stage/package.tar.gz" atv2-neogeo
mv "$stage/package.tar.gz" build/atv2-neogeo-ios6-armv7.tar.gz
echo "Built build/atv2-neogeo-ios6-armv7.tar.gz"
