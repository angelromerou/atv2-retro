# Controller mapping

The Web Gamepad labels **A / B / X / Y** identify the south, east, west and north buttons respectively. On a PlayStation-style Bluetooth or browser controller those positions are Cross, Circle, Square and Triangle. The Retro frontend sends the same positional RetroPad layout to each core. The symbols in the following table describe what the emulated console receives.

| System | Web A (south) | Web B (east) | Web X (west) | Web Y (north) | Shoulders | Select | Start | Sticks and L3/R3 |
|---|---|---|---|---|---|---|---|---|
| NES (FCEUmm) | B | A | Turbo B | Turbo A | L2 for palette shortcuts when enabled in the core | Select | Start | Left stick → D-pad. L3 sends A+B. R3 is used by the core's turbo handling. |
| SNES (Snes9x 2010) | B | A | Y | X | L1/R1 → L/R | Select | Start | Left stick → D-pad |
| Game Boy / Color (Gambatte) | B | A | — | — | — | Select | Start | Left stick → D-pad |
| Game Boy Advance (gpSP) | B | A | — | — | L1/R1 → L/R | Select | Start | Left stick → D-pad |
| Genesis (PicoDrive, 3-button pad) | B | C | A | — | — | — | Start | Left stick → D-pad |
| Neo Geo (FB Alpha 2012) | A | B | C | D | R2 is the core's native Select input in MVS/UniBIOS | Coin in MVS and UniBIOS, Select with the AES setting | Start | Left stick → D-pad |
| PlayStation (PCSX ReARMed) | Cross | Circle | Square | Triangle | L1/R1/L2/R2 as labelled | Select | Start | Both sticks independent of D-pad. L3/R3 pass through with DualShock. |
| Doom | Use / confirm | Back / no | Fire | Next weapon | L1/R1 strafe, L2 run, R2 fire | Automap | Doom menu | Left stick → D-pad. Bluetooth right stick also moves or strafes. |

The D-pad is always available. Where the left stick also sends digital directions, it supports diagonals and presses at about 43% of travel, then releases below 32%. Bluetooth and Web Gamepad use the same calculation and combine the stick with the respective D-pad.

On the Home screen and in the Retro libraries, use directions or the left stick to move and the south button to open. Circle goes back in the library. During gameplay Circle keeps its assigned game action. Use the Gamepad **Menu** button, the controller's PS/Home button where the browser exposes it, or the Apple remote's **Menu** to leave the game, then press again to leave the library. Doom returns directly to Home with PS/Home.

The Apple remote and the portrait remote's Apple TV buttons act as Player 1. In a Retro game, **Play/Pause** sends Start, and **OK** sends RetroPad A (the Web Gamepad's east button). For Neo Geo Coin, connect as a player and press **Select**, or use the keyboard's **Shift**. Each connected player's Select and Start go to that player's port. An MVS game may share a credit pool even though the two Coin lines are independent. In explicit AES mode Select uses the AES Select line. Title and BIOS support determine its effect. UniBIOS keeps separate Coin and AES Select inputs on Select and R2 respectively.

For PlayStation the frontend requests raw sticks only during a game. PCSX ReARMed polls the axes according to the configured pad type, which does not reveal what the game uses. The default is DualShock, and the per-port `pad1` or `pad2` file under `/var/mobile/Documents/retro/system/psx/` can contain `digital` for games that expect a standard pad. Hold Select with L3 to save a state, with R3 to load it, or with L1 to switch to the next disc of a multi-disc game. [PCSX ReARMed input documentation](https://docs.libretro.com/library/pcsx_rearmed/)

To supply the Neo Geo and PlayStation artwork, put transparent PNGs at `downloads/logos/neogeo.png` and `downloads/logos/psx.png`. Both packages use `tools/make-menu.py` for the Home icon, shelf image and screensaver photo. When one of the source PNGs is absent, its shelf image and photo use the controller silhouette. The five original consoles occupy the Home top row. Neo Geo and PlayStation stay in the lower grid, where this version of Apple TV displays their Home icons. Their shelf images are packaged for top-row use, and both photos are included in the screensaver.

The source PNGs are rasterized from the [SNK Neo Geo wordmark](https://commons.wikimedia.org/wiki/File:Neogeo-logo.svg) and [Sony's original color PlayStation logo](https://commons.wikimedia.org/wiki/File:Playstation_logo_colour.svg).
