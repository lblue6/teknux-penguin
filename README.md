# Teknux Penguin

A Lichii-inspired **C++20 + Qt 6 Widgets** frontend exclusively for **TeknoParrot-compatible arcade games** on **Linux & SteamOS (Steam Deck)**, styled strictly with the **Red (`#E01A22`), Blue (`#1BA1E2`), Charcoal (`#0F141C`), and Ice White (`#F2F6FA`)** palette from the Teknux Penguin splash artwork.

## Preview

### Splash Screen
![Teknux Penguin Splash Screen](docs/splash_screen.jpg)

### Interface
![Teknux Penguin Interface](docs/ui_preview.jpg)

## Supported Game Runners (**504 games**, **263 AMD OK**)
- `TeknoParrot` (350 — Windows arcade PC titles)
- `ElfLdr2` (120 — native Linux ELF titles)
- `Lindbergh` (17 — SEGA Lindbergh)
- `cxbxr` (15 — SEGA Chihiro, **all 15 AMD OK**; requires `EmuMediaBoard` BIOS)
- `SegaTools` (2)

## Plug-and-Play Formats
- **Game Folders** (e.g. `Contra - Evolution (2011-01-18)[Konami PC][TP]`)
- **`.zip` Archives** (instant central-directory matching — no extraction needed)
- **Executables** (`.exe`, `.elf`)
- **Drag & Drop** directly onto the window

## SEGA Chihiro (`cxbxr`) Setup — 15 Games (`AMD OK`)
All 15 SEGA Chihiro arcade profiles included in Teknux Penguin are rated **`AMD OK`** on Steam Deck:

1. Crazy Taxi High Roller (`CTHR`)
2. Ghost Squad (`GhostSquad`)
3. Gundam Battle Operating Simulator (`GBOS`)
4. Ollie King (`OllieKing`)
5. OutRun 2 (`or2`)
6. OutRun 2 Beta (`or2b`)
7. OutRun 2 Special Tours (`or2sp`)
8. Sega Golf Club Network Pro Tour 2005 (`SGC05`)
9. Sega Golf Club Version 2006: Next Tours (`SGC06`)
10. The House of the Dead III (`HOTD3`)
11. Virtua Cop 3 (`vc3`)
12. Wangan Midnight Maximum Tune (Export) (`WMMT1`)
13. Wangan Midnight Maximum Tune (Japan) (`WMMT1J`)
14. Wangan Midnight Maximum Tune 2 (Export) (`WMMT2`)
15. Wangan Midnight Maximum Tune 2 (Japan) (`WMMT2j`)

### How to run them on Steam Deck
1. Place your own `EmuMediaBoard` firmware folder (`fpr21042_m29w160et.bin` and `Chihiro/`) inside your **`TeknoParrotUi`** folder or your shared **Games + BIOS** folder:
   ```text
   TeknoParrotUi/
   ├── TeknoParrotUi
   ├── GameProfiles/
   ├── Metadata/
   └── EmuMediaBoard/
       ├── fpr21042_m29w160et.bin
       └── Chihiro/
   ```
2. Open **Teknux Penguin** and click **`Set BIOS / TP Folder...`** (or select the shared folder with **`Scan Games Folder`**).
3. Confirm the bottom status bar shows **`BIOS: OK`**.
4. Select any Chihiro title under **`SEGA Chihiro (cxbxr)`** in the sidebar and click **Play**.
5. Download the Required files: https://retrovault.ch/rom/cxbxr-bios-firmware-for-sega-chihiro

## Build on Linux / SteamOS
```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
ctest --test-dir build --output-on-failure
```

## Run on Steam Deck
```bash
chmod +x TeknuxPenguin-x86_64.AppImage
TEKNOPARROT_ROOT=/path/to/TeknoParrotUi-2.0.0.196-linux-x64 ./TeknuxPenguin-x86_64.AppImage
```

## CLI (for SteamOS Non-Steam shortcuts)
```bash
./build/parrotlichii-cli --env-info
./build/parrotlichii-cli --tp-root "$TEKNOPARROT_ROOT" --list
./build/parrotlichii-cli --tp-root "$TEKNOPARROT_ROOT" --open-file "/path/to/game_folder_or_zip"
./build/parrotlichii-cli --tp-root "$TEKNOPARROT_ROOT" --game 2SpicyElf2 --test --gamescope
```
