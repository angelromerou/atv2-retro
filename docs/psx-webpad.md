# PlayStation and Web Gamepad

## Use on an Apple TV 2

**PlayStation** appears in the lower app grid. The stock top row already holds five consoles. The separate package includes PlayStation artwork, a shelf image and a screensaver image.

Open the **Add games** page, select **PlayStation**, then upload a CUE and its BIN tracks together. The catalog displays a CUE instead of its referenced tracks. An M3U with one relative filename per line groups multiple discs. PBP, ISO and homebrew EXE files are also accepted. Use **PlayStation** or **Genesis** explicitly for ambiguous BIN files. Keep the original filenames and put any PAL SBI sidecar next to the disc.

The uploader streams PlayStation files to the internal disk. Individual files and flat ZIP archives are limited to 2 GiB and available storage. A ZIP can hold one game or one multidisc M3U with its referenced images. It must use ordinary ZIP32 entries, with the files at the root of the archive. The importer validates member names and CRCs and publishes the disc set once extraction and reference checks finish.

Use the **Choose BIOS** button in the PlayStation row to add an authorized copy of a supported BIOS. The page checks names, sizes and MD5 hashes. A green PlayStation status means at least one approved BIOS is present. Select a matching region where possible. PCSX ReARMed can also boot in HLE mode. The Neo Geo row shows whether it found `neogeo.zip`; the core checks game and BIOS compatibility at launch.

Game Boy and Game Boy Color cartridges boot directly in Gambatte. gpSP includes a replacement BIOS, and the optional official `gba_bios.bin` can be added from the Game Boy Advance row. FCEUmm needs `disksys.rom` for Famicom Disk System games. NES cartridges work without it. The package carries no proprietary firmware or games.

- Memory cards live under `/var/mobile/Documents/retro/saves/psx/` and are flushed during play and on return to the game list.
- Player 1 can press **Select + L3** to write one save state, **Select + R3** to restore it, and **Select + L1** to cycle discs. Save states are tied to the core build. Loading a state preserves the current memory card.
- Both PSX ports default to DualShock. Set `pad1` or `pad2` to `digital` in `/var/mobile/Documents/retro/system/psx/` for a game that needs an original digital pad. A `bilinear` file enables linear filtering and a `frameskip-auto` file enables optional audio-driven frameskip. Defaults are nearest filtering, original resolution and no core frameskip.

## Web Gamepad

Open **Remote** and rotate to landscape to use the **Gamepad**. Tap **P1** or **P2**, then confirm. The assigned player lights up in blue. Tap it again to disconnect or tap the other button to change players. Both actions ask for confirmation. On the Apple TV home screen, the directional ring moves, **A** selects, **B** and **Menu** send Menu, and the Play/Pause symbol sends Play/Pause. The touchscreen and any physical controller exposed by the browser feed the same player. The **Physical** LED lights up when the browser recognizes a controller. Tap **Physical** for diagnostics. Touch supports independent fingers on the directional ring, buttons and both sticks.

The face labels are positional. From the top clockwise, **Y**, **B**, **A**, **X** still send the same inputs as Triangle, Circle, Cross and Square. RetroPad receives X, A, B and Y at those positions. Inside a game, the landscape **Menu** key sends the Gamepad Home action and Play/Pause sends Start. The portrait **Menu** and Play/Pause keys send Apple remote events. **Close app** terminates the app that owns input.

Open **Keys** to see the shortcuts. Without an assigned player, the portrait page keeps the traditional remote shortcuts. Confirm **P1** or **P2** in either orientation to use the full keyboard Gamepad. Multiple keys can be held together, including stick directions. Rotating preserves the assigned slot and releases held inputs. Losing focus also releases held inputs.

**Power** offers Shutdown, Reboot, Respring and Standby. Open Remote by its local IP address on the same subnet, select an action and confirm with OK. Respring restarts the Apple TV menu. Standby uses the device's IOKit sleep interface. The optional ARMv7 `atvpower` helper is disabled on normal installations. To enable it, sign the binary for the device and install it as `/usr/bin/atvpower`, owned by root:wheel with mode 4755. Generate the private device credential with `openssl rand -hex 16`, write its single line to `/var/root/.atvpower-key` with root ownership and mode 600, and restart `atvromsd` so it can load the credential before dropping privileges. The web browser only submits the chosen action. Removing the helper disables the power actions.

On iPhone, open `/remote` in Safari and use **Share → Add to Home Screen → Open as Web App**, where that switch is available. On Android the browser may offer a Home-screen shortcut over LAN HTTP. Chrome's promoted standalone PWA installation requires an eligible HTTPS origin. The controller needs the Apple TV on the local network to play.

The WebSocket bridge runs in the existing `atvromsd` process model. It checks the origin and socket handshake, reserves one player per connection, then accepts bounded masked packets with a session token and sequence number. It releases held input after about 400 ms without valid input, and frees an abandoned player after eight seconds. Direct Bluetooth assignments take precedence over a conflicting web slot. The screenshot refresh runs only while Remote is visible in portrait. Rotating to landscape aborts the browser's pending request and clears the image.

## Build, install and rollback

```sh
bash tools/build-psx-webpad.sh
```

The build requires the existing ARMv7 WSL toolchain and Pillow. It pins PCSX ReARMed at `739260736b4d6ab22921ffd2391762476199c434`. The included Darwin `PcsxConfig` patch makes its path-array layout consistent across translation units. Without that patch the core could recognize a BIOS and then boot with HLE.

The default core uses the Cortex-A8 NEON renderer, ARMv7 ari64 and O3. Optional build parameters are `PSX_CHD=1`, `PSX_OPT=2` and `PSX_DYNAREC=0` for a diagnostic interpreter binary. Threaded dynarec and asynchronous CD, GPU and SPU flags are disabled for the baseline. Add no global OS permission changes.

Copy `build/atv2-psx-webpad-armv7.tar.gz` into a temporary directory on the Apple TV. Extract it and run `sh manage.sh install` as root. The installer stores the previous web daemon and pages in `/var/root/atv2-retro-psx-webpad`. From the extracted package, run `sh manage.sh rollback` to restore them and remove the PlayStation app and menu art. ROMs and saves remain in place.

The direct Bluetooth analog path is compiled by `bash atvpad/build.sh`. Raw axes are forwarded only to applications that request them. Web and Bluetooth use the same digital stick thresholds for digital targets and libraries. Rebuild and redeploy the shared Retro frontend to apply the input acquisition and retry fix to existing console apps. [Controller mapping](controllers.md)

## Tests and measurements

```sh
# WSL needs Python 3, a C compiler, zlib development headers and libssl-dev.
python3 tools/test-neogeo-uploader.py
python3 tools/test-psx-install.py
python3 tools/test-webpad-wsl.py
node tools/test-webpad-ui.cjs
python3 tools/test-webpad.py ATV_IP
python3 tools/test-psx-core.py /path/to/pcsx.so /path/to/game.cue
```

The host tests cover legacy ZIP handling, Neo Geo BIOS hiding, PlayStation ZIP CRCs and paths, two WebSocket sessions, UDP input payloads, analog values, watchdog neutralization and a competing Bluetooth player. Simulated browser events cover simultaneous touch and physical input. The device test reports LAN RTT. To send a test input use `python3 tools/test-webpad.py ATV_IP --tap cross`. RTT does not measure input-to-display latency.

On Apple TV 2, the 240p Test Suite booted in HLE in NTSC. The user's Crash Bandicoot PAL disc booted with the regional `scph5502.bin` and dynarec execution passed. The log shows approximately 50 emulated fps in PAL and 60 in NTSC when disk transfer is idle. High traffic during the initial 600 MiB upload produced underruns. LAN WebSocket tests recorded 7.7 ms median and 14.3 ms P95 in one two-session run. The user's Safari diagnostic displayed both button and axis events from their MFi controller over local HTTP.

A 30-minute PAL run on the device had a median of 50.0 fps and peaked at 27.7 MiB RSS. After the first sample, 147 of 179 ten-second windows had zero audio underruns. The optional CHD build passed host tests. On the device that build loaded the Tetrade CUE and created a 128 KiB memory card, then stalled before producing video. The previous PlayStation build was restored and the home screen recovered after reboot. CHD playback and the 2D game remain unverified on hardware.

The input recovery test left an older PlayStation process occupying the wildcard UDP socket. The updated frontend used loopback for Remote, Web Gamepad and Bluetooth input, and released that socket when leaving the game list. Eight later Crash launches returned to the grid on the Apple TV 2. A separate intermittent startup stall had occurred after the BIOS loaded. The log now identifies display-link startup, the first core step and the first frame submission to narrow down any recurrence.

The live log at `/tmp/retro-psx.log` records renderer, dynarec, firmware, audio underruns, video pacing and RSS. Physical two-phone multiplayer, separate CD Audio/XA listening tests and standalone Home-screen behavior depend on the devices available for the test. See the [PlayStation core manual](https://docs.libretro.com/library/pcsx_rearmed/) and [Gamepad API reference](https://developer.mozilla.org/en-US/docs/Web/API/Gamepad_API).
