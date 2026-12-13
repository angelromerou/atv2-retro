# Neo Geo on Apple TV 2

This add-on targets AppleTV2,1 (ARMv7 Cortex-A8, 256 MB), Apple TV Software 5.3 (iOS 6.1.4) and an existing atv2-retro installation. It adds a Neo Geo tile to the lower menu grid and reuses the Retro frontend, ATVLaunch and the Bluetooth controller service.

## Build and verify in Ubuntu on WSL

Use the existing `toolchain/setup.sh` setup and install Python Pillow (`python3-pil` on Ubuntu). In a Linux filesystem checkout run:

```sh
bash tools/build-neogeo.sh
tar -xzf build/atv2-neogeo-ios6-armv7.tar.gz
(cd atv2-neogeo && sha256sum -c SHA256SUMS)
```

The script pins the Neo Geo-only FB Alpha 2012 core at commit `e092097037d494c50d17c5144a2758d68538061b`, targets iOS 6.0 with the existing iOS 6.1 SDK toolchain, and links against SDK zlib instead of the bundled zlib. It verifies the Mach-O architecture, minimum iOS version and libretro exports. The patch handles archive-directory and frame allocation failures, clears BIOS selection between games, and releases libretro input and frame allocations. The archive includes the upstream license, the source revision and the patch. Refer to that license for its noncommercial, source disclosure and dynamic-linking terms. The package contains no games, BIOS, Apple SDK or other console apps.

The WSL tests exercise the uploader against temporary files and simulate installer filesystem and service commands. The native libretro harness checks repeated initialization, path-only ZIP loading and clean failures for unknown or missing sets:

```sh
python3 tools/test-neogeo-uploader.py
python3 tools/test-neogeo-install.py
git clone --shared build/fbalpha2012-neogeo build/neogeo-host
git -C build/neogeo-host apply "$PWD/tools/patches/fbalpha2012-neogeo.patch"
make -C build/neogeo-host -f makefile.libretro platform=unix EXTERNAL_ZLIB=1 \
  CC=clang CXX=clang++ LD=clang++ -j"$(nproc)"
cc tools/test-neogeo-core.c -ldl -o build/test-neogeo-core
scratch=$(mktemp -d)
build/test-neogeo-core "$PWD/build/neogeo-host/fbalpha2012_neogeo_libretro.so" "$scratch" MVS
```

For a native positive test, append the absolute paths to authorized `mslug.zip` and `pbobblen.zip` beside a matching `neogeo.zip`. The harness expects video, audio and input polling from both games and runs a failed load between them in the same process. Use a separate scratch directory for the harness saves. This validates the Linux core path, not ARMv7 performance, AudioQueue, or the real launchd and UI restart.

## Manual installation and rollback

Install during a time when nobody is using the TV. The ROM uploader and Apple TV menu restart briefly. The existing `ATVLaunch`, MobileSubstrate, Bluetooth service, launchd configuration, other console apps, and jailbreak files are left in place.

After verifying the checksums in WSL, copy the archive over SSH into a root-owned temporary directory. Replace the sample IP with the Apple TV address. If you already trust the host key on a different client, compare it with the key shown by this client before accepting it.

```sh
host=192.168.1.80
stage=$(ssh -o HostKeyAlgorithms=+ssh-rsa "root@$host" 'mktemp -d /var/tmp/atv2-neo.XXXXXX')
scp -O -o HostKeyAlgorithms=+ssh-rsa build/atv2-neogeo-ios6-armv7.tar.gz "root@$host:$stage/"
ssh -o HostKeyAlgorithms=+ssh-rsa "root@$host" "cd '$stage' && tar xzf atv2-neogeo-ios6-armv7.tar.gz && sh atv2-neogeo/manage.sh install"
```

The installer checks the model, OS, existing ROM service and path collisions before copying files. It backs up `atvromsd` and the uploader page to `/var/root/atv2-retro-neogeo`, replaces those two files, installs `NeoGeo.app`, its menu assets and its screensaver photo, checks the service process and refreshes the menu. A failed install after backups were created attempts rollback. Keep the extracted directory or a copy of the package so you can run rollback:

```sh
ssh -o HostKeyAlgorithms=+ssh-rsa "root@$host" "sh '$stage/atv2-neogeo/manage.sh' rollback"
```

Rollback restores the backed up uploader files and removes the Neo Geo app and menu entries. It keeps all ROMs and saves. If the command reports an incomplete rollback, diagnose the reported error before retrying. Backups are retained until rollback succeeds. An abruptly killed installation can leave the root-only `/var/root/atv2-retro-neogeo.lock` directory. Confirm that no management process is running before removing an empty stale lock and retrying rollback.

## BIOS, romsets and controllers

The Neo Geo core needs **FB Alpha 2012 v0.2.97.29** sets. In the web uploader choose **Neo Geo** explicitly for game ZIPs. Upload an authorized `neogeo.zip` BIOS into the same folder, `/var/mobile/Media/ROMs/neogeo/`. The BIOS upload acknowledges the file but excludes it from both game lists. ZIP contents are preserved, and other consoles continue unpacking their ZIPs. ZIPs above 64 MiB require a direct file transfer as the mobile user. The core also needs any parent ZIPs used by a split set. Keep canonical lowercase set filenames, including `mslug.zip` for Metal Slug 1 and `pbobblen.zip` for the Neo Geo release of Puzzle Bobble.

The default mode is MVS. To request AES or Universe BIOS, put a single line containing `AES` or `UNIBIOS` in `/var/mobile/Documents/retro/saves/neogeo/mode` before starting a game. The folder is created on the first successful preflight, or you can create it as `mobile`. Use a BIOS set that contains the requested firmware and verify the actual BIOS in the log. Some sets are arcade-only, and the core can fall back to another available BIOS. Restore `MVS` or remove the mode file to select arcade mode.

| Neo Geo input | Bluetooth PlayStation-style pad |
|---|---|
| A / B / C / D | Cross / Circle / Square / Triangle |
| Start | Options |
| Coin in MVS, Select in AES | Create / Share |
| Move | D-pad or left stick |
| Return to the game list | PS |

With the PC keyboard bridge, **Enter** sends Start and **Shift** sends Coin/Select. The Apple remote provides direction, B (OK), Start (Play/Pause) and Back (Menu). Use **Select** in the Web Gamepad to insert a coin for your connected player. The [controller table](controllers.md) lists the mappings for both MVS and AES.

## Diagnostics and limits

The app writes `/tmp/retro-neogeo.log`. It includes the selected mode, the archive and BIOS paths, libretro diagnostics, free/inactive host memory estimates and process RSS. A 10-second sample reports emulated fps, render scheduling, silent audio frames, dropped ring-buffer frames and queued frames. Initial audio queue silence is excluded. These counters do not predict the OS memory-kill threshold. The core reads the ZIP through minizip by path and decompresses individual ROM members into emulation memory. Large games still need enough RAM for sprites, samples and driver state. Core frame rate, underruns, and physical Bluetooth input require an on-device test.

Use matching, authorized copies of `neogeo.zip`, `mslug.zip` and `pbobblen.zip` for the device acceptance check. Verify the MVS BIOS in the log, insert a coin, start each game, try the action buttons and play for at least 60 seconds while checking the performance log. Exit to the list and start the other set in the same process, then repeat with the AES mode and an AES-capable title and BIOS. A missing file, unavailable BIOS mode or wrong CRC should be diagnosed before drawing performance conclusions.

In the controller review on Apple TV 2, Metal Slug 2 accepted Coin and Start from both Web Gamepad slots in MVS mode. The same game also booted with the Asia AES BIOS `neo-epo.bin`. These checks used locally supplied files. If a correctly matched set subsequently fails on the device, compare the Neo Geo-only FBNeo target on the same hardware using its own DAT and BIOS set before changing cores.
