# Dead Block Recompiled

A native Windows x64 PC port of **Dead Block** (Xbox 360 / XBLA, Title ID `58410B48`), created via static recompilation with **ReXGlue SDK v0.15.0**.

> **No copyrighted game files or assets are included.** You must supply your own legally obtained Xbox 360 copy of *Dead Block* (and optionally the *More Dead to Block Map Pack* DLC).

## Features
- **Native Windows x64 executable** (Direct3D 12 / Vulkan via ReXGlue, no emulator required)
- **Native 60 FPS** unlocked by default (with configurable 30 / 60 / 120 / 144 / Unlimited targets)
- **Full Game + DLC Support** — automatically unlocks the full XBLA license and mounts the optional *More Dead to Block Map Pack* DLC (`58410B48/00000002`)
- **Built-in PC Settings Menu (`F1`)** — configure Frame Rate, VSync, Internal Resolution Scale (720p / 1440p / 4K), Anisotropic Filtering (up to 16x), Fullscreen / Windowed mode, Aspect Ratio, and Audio volume, saved to `deadblock.toml`
- **Live FPS HUD (`F2`)** — toggleable corner FPS and frame-time overlay
- **Recomp Launcher Ready** — includes `recomplauncher.json` for one-click Easy Setup, plus a built-in First-Time Setup GUI if launched standalone

## How to Play

### Option 1: Recomp Launcher (Recommended)
1. Install **Dead Block Recompiled** through Recomp Launcher.
2. When prompted by **Easy Setup**, select your Xbox 360 XBLA package for Dead Block (`58410B48/000D0000/...`) or an extracted folder containing `default.xex`.
3. *(Optional)* Select your *More Dead to Block Map Pack* DLC package (`58410B48/00000002/...`).
4. Click **Play**.

### Option 2: Standalone (Without Recomp Launcher)
1. Extract the release zip to any folder and run `deadblock.exe`.
2. On first launch, the **Dead Block PC — First-Time Setup** window will appear.
3. Click **Select Xbox 360 Game File (STFS)** (or **Select Game Folder**) and pick your legally dumped copy of Dead Block (`58410B48`).
4. *(Optional)* Click **Add DLC Package** to add the *More Dead to Block Map Pack*.
5. Click **Launch Dead Block PC**.

## Controls & Hotkeys
- **`F1`** — Open / Close PC Settings & Cheats Menu (Graphics, Display, Audio, Cheats)
- **`F2`** — Toggle FPS Counter HUD
- **`F3`** — Open Cheats Tab directly (Game Speed / Slow-Mo / Turbo, Achievement Unlocker, Live Resource & Health Trainer)
- Standard Xbox / XInput / SDL3 gamepads are supported automatically.

## Credits
- Built with [ReXGlue SDK](https://github.com/rexglue/rexglue-sdk) (BSD-3-Clause).
