# Dead Block Recompiled

**Created by [DevBummer](https://github.com/DevBummer)**

<a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

A native Windows x64 PC port of **Dead Block** (Xbox 360 / XBLA, Title ID `58410B48`), created via static recompilation with **ReXGlue SDK v0.15.0** — running natively on Windows with **no emulator required**.

> **No copyrighted game files or assets are included.** You must supply your own legally obtained Xbox 360 copy of *Dead Block* (and optionally the *More Dead to Block Map Pack* DLC).

---

## What Was Added

### Native PC Recompilation & Performance
- **Native Windows x64 Executable (`deadblock.exe`)** — statically recompiled from Xbox 360 PowerPC (`default.xex`) with Direct3D 12 rendering and SDL3 video/audio/input.
- **Native 60 FPS Support** — unlocks the Xbox 360 30 FPS VSync cap out of the box (`gpu.vsync = false`, `gpu.frame_limit = 60.0`, `gpu.vblank_rate = 120.0`) with Unreal Engine 3 delta-time scaling so gameplay runs at normal speed at 60+ FPS.
- **Full Game + DLC Auto-Unlock & Mounting** — automatically configures `kernel.license_mask = 0xFFFFFFFF` so players never hit trial/purchase prompts, auto-installs the optional **More Dead to Block Map Pack** DLC (`58410B48/00000002`), and pre-mounts `DLC0:` cleanly at launch.
- **Clean Exit** — closes cleanly without showing "title has exited" restart/exit popups.
- **Official Game Cover Icon** — embedded multi-resolution Windows `.ico` from the Dead Block cover art.

### Built-In PC Settings Menu (`F1`), FPS HUD (`F2`), & Cheat Menu (`F3`)
- **Graphics Settings (`F1` → Graphics):**
  - Quick presets (**720p 60 FPS**, **1440p 60 FPS**, **4K 60 FPS**)
  - Target Frame Rate (`30 / 60 / 120 / 144 / Unlimited`)
  - VSync & Guest VBlank Rate (`Auto / 120 Hz / 240 Hz`)
  - Internal Resolution Scale (`1x 720p`, `2x 1440p`, `3x 4K / 2160p`) with one-click **Restart Game** to apply
  - Anisotropic Filtering (`Game Default`, `Off`, `1x`–`16x`, defaults to `16x`)
- **Display Settings (`F1` → Display):**
  - Borderless Fullscreen, Exclusive Fullscreen, and Windowed modes
  - Aspect Ratio (`stretch`, `16:9`, `16:10`, `21:9`, `32:9`, `4:3`, `5:4`, `3:2`)
  - Instant Windowed Resolution presets (`1280×720`, `1920×1080`, `2560×1440`, `3840×2160`)
  - Cursor Auto-Hide timeout
- **Audio Settings (`F1` → Audio):**
  - Master Volume slider (`0%–200%`), Mute, and Mute When Unfocused
- **Cheat Menu (`F3` or `F1` → Cheats):**
  - **Game Speed (Slow-Mo / Turbo):** live `0.25x`–`3.0x` slider + instant presets (`0.5x`, `1.0x`, `1.5x`, `2.0x`)
  - **Achievement Unlocker:** one-click unlock for all 12 Dead Block achievements
  - **Live Resource & Health Trainer:** built-in Xbox 360 big-endian memory scanner (`New Scan` / `Next Scan` / `Set` / `Freeze`) for Wood, Stone, Metal, Health, and timers
- **Persistent Config:** all settings save to `deadblock.toml` right next to `deadblock.exe`.
- **Live FPS Counter HUD (`F2`):** toggleable top-left FPS, frame-time (`ms`), and speed indicator.

### Built-In Online Co-Op (`F4`) & Relay Server (`server/`)
- **2–4 Player Online Co-Op** built directly into `deadblock.exe` — no external tools required!
- **Host Room:** Press **`F4`** (or `F1` → **Online Co-Op**), enter your relay server address, and click **Host Online Room** to get a 6-character Room Code. Connected friends appear automatically as native Xbox 360 virtual controllers (**Player 2, 3, and 4**) via a compiled-in ReXGlue `IInputDriver` (`rexhid-netplay`), while gameplay video streams to all guests.
- **Join Room:** Press **`F4`**, enter the Room Code (or pick from **Public Rooms**), and click **Join Room** — your controller streams at 60 Hz to the host while the live game displays full-screen in your window.
- **Zero-Dependency Relay Server (`server/deadblock_server.py`):** Includes a pure Python 3.10+ asyncio relay server + `Dockerfile` so anyone can host a server locally (`python server/deadblock_server.py`) or deploy it to any VPS / Docker host.

### Recomp Launcher & Standalone First-Time Setup
- **Recomp Launcher Ready (`recomplauncher.json`):** supports Easy Setup (`--prepare-game` / `--prepare-dlc`), Title ID `58410B48` verification, automatic STFS extraction, and Recomp Launcher Graphics/Display/Audio settings.
- **Standalone First-Time Setup Launcher UI:** if launched without Recomp Launcher and no game files are present yet, opens a custom **Dead Block PC — First-Time Setup** launcher featuring the Dead Block logo/cover art background and large, crisp Segoe UI typography with native Windows file/folder pickers for the base game and optional DLC.

---

## How to Play

### Option 1: Recomp Launcher (Recommended)
1. Add/install **Dead Block Recompiled** in Recomp Launcher.
2. When prompted by **Easy Setup**, select your Xbox 360 XBLA copy of Dead Block (`58410B48/000D0000/...`) or an extracted folder containing `default.xex`.
3. *(Optional)* Select your *More Dead to Block Map Pack* DLC package (`58410B48/00000002/...`).
4. Click **Play**.

### Option 2: Standalone (Without Recomp Launcher)
1. Download and extract `DeadBlockRecomp-windows-x64.zip` from [Releases](https://github.com/DevBummer/DeadBlockRecomp/releases).
2. Run `deadblock.exe` — the **Dead Block PC — First-Time Setup** launcher will appear.
3. Select your Xbox 360 XBLA file (or extracted folder) and optional DLC package, then click **Launch Dead Block PC**.

## Controls & Hotkeys
- **`F1`** — Open / Close PC Settings, Cheats & Online Co-Op Menu
- **`F2`** — Toggle FPS Counter HUD
- **`F3`** — Jump straight to Cheats Tab
- **`F4`** — Jump straight to Online Co-Op Tab
- Standard Xbox / XInput / SDL3 controllers work automatically.

---

## Credits
- **Project Author & Maintainer:** [DevBummer](https://github.com/DevBummer)
- **Recompilation Toolkit & Runtime:** [ReXGlue SDK](https://github.com/rexglue/rexglue-sdk) (BSD-3-Clause)
- **Original Game:** *Dead Block* © Candygun Games / Digital Reality
