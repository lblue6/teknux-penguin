# Teknux Penguin

A Lichii-inspired **C++20 + Qt 6 Widgets** frontend exclusively for **TeknoParrot-compatible arcade games** on **Linux & SteamOS (Steam Deck)**, styled strictly with the **Red (`#E01A22`), Blue (`#1BA1E2`), Charcoal (`#0F141C`), and Ice White (`#F2F6FA`)** palette from the Teknux Penguin splash artwork.

## Included Game Runners
Strictly includes the TeknoParrot ecosystem while excluding unrelated MAME/CPS/NAOMI/MVS/PS2 profiles:
- `TeknoParrot` (Windows arcade PC titles)
- `ElfLdr2` (native Linux ELF titles)
- `Lindbergh` (SEGA Lindbergh)
- `SegaTools`

## Build on Linux / SteamOS
```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
ctest --test-dir build --output-on-failure
```

## Run
```bash
export TEKNOPARROT_ROOT=/path/to/TeknoParrotUi-2.0.0.196-linux-x64
./build/parrotlichii
```

## CLI (for SteamOS Non-Steam shortcuts)
```bash
./build/parrotlichii-cli --env-info
./build/parrotlichii-cli --tp-root "$TEKNOPARROT_ROOT" --list
./build/parrotlichii-cli --tp-root "$TEKNOPARROT_ROOT" --open-file /path/to/game.exe
./build/parrotlichii-cli --tp-root "$TEKNOPARROT_ROOT" --game 2SpicyElf2 --test --gamescope
```

## Package as AppImage
```bash
chmod +x packaging/build_appimage.sh
./packaging/build_appimage.sh
```
