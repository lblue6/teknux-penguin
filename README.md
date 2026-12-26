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
