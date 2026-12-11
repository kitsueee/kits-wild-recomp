# kits-wild-recomp

Being transparent, this project is made mainly with the use of Claude.

A static recompilation of the **Wii U version** of *The Legend of Zelda: Breath of the Wild* into a native PC program. The game's PowerPC code is translated ahead of time into C++ and compiled for x86-64; Cafe OS (the Wii U operating system) is reimplemented on the host, reusing parts of [Cemu](https://github.com/cemu-project/Cemu).

**You must supply your own dumped copy of the game** (base game + update, DLC optional). This repository contains no game code, no game assets and no generated code, and will not help obtain them.

## Status

**Progress: 76 of 92 checklist items done (83%).** The percentage counts checklist items, not effort: the remaining items (especially the renderer) are much larger than the finished ones.

See [CHANGELOG.md](CHANGELOG.md) for what changed in each session.

Current state: the game is playable on Windows from title screen to open world, with sound, controller/keyboard input, 1:1 mouse look, high frame rates through the built-in FPS++, and Cemu mods (including code patches). Work now is on frame rate in busy areas, accuracy, and finishing touches.

What works today:
- **Setup:** double-click `setup.bat`: it asks for your own game dump, builds everything and starts the game; `play.bat` starts it afterwards (see Quick start).
- **Graphics:** Cemu's renderer on Vulkan, internal resolution up to 4K, fast pipeline compiling, colour adjustments, optional FPS/draw-call overlay.
- **Sound:** the game's audio mixer (from Cemu) played through XAudio2, with volume, mute and mute-in-background.
- **Input:** controllers (Wii U button layout by position, adjustable sticks), rebindable keyboard and mouse buttons, 1:1 mouse look in both directions, and a mouse cursor in the inventory.
- **Photo mode and screenshots:** P for a free camera (first version: the world slows to a near stop with FPS++), F12 saves a PNG.
- **Settings menu (F1):** display, colour, graphics, mouse, mods, overlay, audio and controls. Saved to `settings.ini`, which can also be edited while the game runs.
- **Mods:** Cemu graphic packs and BCML output in a `mods/` folder: file replacements, texture rules, replacement shaders, presets and code patches.
- **High frame rates:** the included FPS++ pack (from the Cemu community, CC0) can be built into the game at recompile time (see below). Busy areas currently run at about 70-115 fps, limited by the GPU emulation thread; making that lighter is the current work.

### Project setup
- [x] Project skeleton and CMake build (Windows and Linux)
- [x] Windows toolchain verified (Visual Studio 2022, clang-cl, Ninja)
- [x] One-step setup on Windows (`setup.bat` / `play.bat`)
- [x] Game files read from your own dump in the project's `game/` folder (base, update, DLC; ignored by git); no emulator needed

### Step 1: Loader
- [x] RPX/RPL parser (zlib-compressed sections, imports/exports, relocations, file info)
- [x] `rpxinfo` inspection tool and import report
- [x] Load the executable into guest memory at its link addresses
- [x] Apply data relocations (278,755 for BotW v1.5.0), including TLS
- [x] Redirect data imports (`MEMAllocFromDefaultHeap`, `_iob`, ...) to runtime-owned slots
- [x] Synthetic-RPX loader test

### Step 2: Recompiler (PowerPC Espresso to C++)
- [x] Function discovery: 203,455 functions, 100% of non-padding code covered
- [x] GHS switch tables (440 branch tables in code + data jump tables)
- [x] No function wrongly split (0 conditional branches cross function boundaries)
- [x] C++ code generator for all 169 instruction forms BotW uses
- [x] Paired singles and quantized loads/stores (GQR)
- [x] Atomics (`lwarx`/`stwcx.`), string loads/stores, cache operations
- [x] End-to-end codegen behaviour test (27 checks)
- [x] Whole game (9.25M instructions, 229 files) compiles with Clang on Windows and Linux
- [ ] Exact floating-point edge cases (hardware `fres`/`frsqrte` tables, FPSCR rounding modes)
- [x] Performance: registers stay in host registers between calls (the compiler already does this; checked in the generated assembly)
- [x] Function hooking (`hooks.txt`: game functions call the runtime when they start, e.g. mouse look and photo mode)

### Step 3: Cafe OS (system libraries)
- [x] Guest memory map (MEM1, MEM2, overlay arena, foreground bucket)
- [x] Threads on host threads, with large native stacks
- [x] Mutexes, fast mutexes, events, semaphores, message queues, rendezvous
- [x] Alarms (one-shot and periodic)
- [x] Expanded heaps, frame heaps, allocators, default heap
- [x] File system with update-over-base layering and DLC mount
- [x] Saves (`nn_save`), using Cemu's save folder layout
- [x] DLC (`nn_aoc`): reported as installed and owned when the DLC folder is given
- [x] Logging (`OSReport`, `printf`-style formatting from guest varargs)
- [x] Time, system info, dynamic loading, system settings
- [x] zlib (forwarded to the real zlib)
- [x] Crash reports with the guest call stack (Linux)
- [x] Clean timed exit with call statistics (`--seconds N`)
- [x] Crash reports with the guest call stack (Windows and Linux)
- [ ] Thread priority and core scheduling accuracy
- [x] Audio output (`snd_core`/AX voice mixing, Cemu's AX implementation)
- [x] Movie playback (`h264`): Cemu's h264 library with Android's libavc decoder (needs a test run)
- [x] GamePad input mapped to keyboard / controller (buttons and sticks; motion sensor reports a still GamePad like Cemu)
- [ ] Touch screen and gyro (optional)
- [ ] Wii Remote / Pro Controller (optional)
- [ ] amiibo (optional)

### Step 4: Graphics (GX2 / Latte GPU to Vulkan)
- [x] Texture address library and register definitions (from Cemu)
- [x] GX2 surfaces, textures, render targets, shaders, state, draw, blit, stream-out (from Cemu)
- [x] Compatibility layer so Cemu's library code runs unmodified
- [x] Command buffers and display lists in guest memory
- [x] Scan buffers, swap, vsync pacing, fences, queries
- [x] Port Cemu's Latte GPU core: command processor, texture cache, draw handling
- [x] Shader decompiler (Latte shaders to GLSL / SPIR-V, from Cemu)
- [x] Vulkan backend (from Cemu)
- [x] Window and presentation
- [x] Shader and pipeline cache (kept between runs)
- [x] No shader loading screen (caches load silently)
- [x] Fewer shader stutters: pipelines fast-linked from reusable parts (VK_EXT_graphics_pipeline_library), full pipelines as fallback
- [ ] Shaders translated ahead of time from the user's own game files
- [x] Settings file (`settings.ini`, live reload): colour adjustments
- [x] In-game settings menu (F1): display, colour, graphics, overlay, controls
- [x] Sound: AX mixer (from Cemu) and XAudio2 output, audio settings
- [x] Internal resolution up to 4K (Settings > Graphics)
- [x] Mods: file-replacement mods in `mods/` (Cemu graphic pack / BCML layout), load order in the menu
- [x] Cemu graphic packs: `[TextureRedefine]` rules, replacement shaders, presets (chosen in the Mods menu) and code patches (`cafe-recomp --mods`)
- [x] Cemu code patches: read `rules.txt` presets and `patch_*.asm`, assemble (`cafe-patchcheck`)
- [x] Cemu code patches: applied at recompile time from your own graphic pack folder (cave code, split points, system calls)
- [x] Mouse look, left/right: raw input, exact angle per count (camera controller hook)
- [x] Inventory cursor: the highlight follows the mouse on the item pages, click = A, right click = B (shown automatically while the inventory is open)
- [ ] System tab with the mouse (option number found each run; calibration needs work)
- [x] Screenshot key (F12, PNG)
- [ ] Photo mode: free camera works; freezing the world can still hang the game during combat
- [x] Mouse look up/down (steers the game's own camera; slight delay)
- [x] Instant 1:1 up/down: the mouse sets the camera's own pitch angle directly
- [ ] Mouse look checked in special camera modes (aiming, gliding, horse)
- [x] Higher frame rates via the included FPS++ pack (above 60 fps at normal speed; busy areas ~70-115 fps for now)
- [ ] Shaders translated ahead of time: unpack `Pack/Bootup_Graphics.pack` (9 BFSHA v4.5 archives), add every program to the local cache
- [x] First image on screen
- [x] Title screen renders correctly (tested on a software GPU; needs a check on real hardware)
- [x] In-game rendering correct (no known issues; report anything that looks wrong)

### Step 5: Breath of the Wild specifics
- [x] Import existing saves (e.g. Cemu's): Settings > About > Import save, or `--import-save <folder>`; current saves are backed up first
- [x] Boot with no existing save (new game: "Press A" prompt and intro)
- [ ] Saving and loading a new game verified (autosaves and manual saves are written; loading still to confirm)
- [x] Correct game speed: frames capped at 30 fps like the console (`--fps`) without FPS++
- [ ] Timing and physics fixes
- [x] High frame rates at correct game speed with the included FPS++ pack built in at recompile time
- [x] Grass and trees render correctly
- [ ] Differential tester: recompiled code vs Cemu's PowerPC interpreter
- [ ] Crash fixes found during play
- [ ] Performance tuning
- [x] Resolution scaling and display options (up to 4K, frame rate cap)

### Milestones
- [x] Milestone 1: boots, loads files and reaches the frame loop (graphics stubbed)
- [x] Milestone 2: first image visible in a window (BotW has no Nintendo logo; it goes straight to the title screen)
- [x] Milestone 3: title screen with working input
- [x] Milestone 4: in-game and playable
- [ ] Milestone 5: playable start to finish

## Layout

| Path | What |
|---|---|
| `loader/` | RPX/RPL parser |
| `recompiler/` | Function discovery (`cafe-analyse`) and code generator (`cafe-recomp`) |
| `runtime/` | Native runtime: memory, loader, threads, Cafe OS libraries, GX2 glue |
| `third_party/cemu/` | Code taken from Cemu (MPL-2.0), unmodified unless marked |
| `tools/` | `rpxinfo`, instruction statistics, boundary checker |
| `tests/` | Tests using synthetic executables (no game data) |

## Controls

The game sees a Wii U GamePad. A controller (Xbox, PlayStation, Switch Pro and others) maps by button position, like the Wii U and Cemu: bottom face button = B, right = A, left = Y, top = X (switch to "by label" in F1 > Controls). The bumpers are L/R, the triggers are ZL/ZR, View/Select/− is −, Menu/Start/+ is +. Stick dead zone and full range are adjustable on the same page.

Keyboard and mouse buttons are rebindable in **Settings (F1) > Controls** (saved in `settings.ini` `[controls]`). Defaults:

| What (GamePad button) | Default keys |
|---|---|
| Move (left stick) | W A S D |
| Camera (right stick) | Mouse (with mouse look on), or I J K L |
| Attack (Y) | Left mouse button |
| Lock on, shield (ZL) | Right mouse button |
| Draw and aim the bow (ZR) | Middle mouse button, F |
| Interact, pick up, talk (A) | E, Enter |
| Sprint, cancel (B) | Left Shift, Backspace |
| Jump (X) | Space |
| Use rune (L) | Q |
| Throw weapon (R) | R |
| Inventory and pause (+) | Tab |
| Map (−) | M |
| Choose weapon (D-pad right) | Mouse 5 (front side button), 2, Right arrow |
| Choose shield (D-pad left) | Mouse 4 (back side button), 3, Left arrow |
| Choose rune, whistle (D-pad up / down) | 1 / 4, or arrow keys |
| Crouch (left stick click) | Left Ctrl, C |
| Right stick click | V |
| Pointer (hold): shows the cursor. In the inventory the highlight follows the slot under the mouse; left click uses it (A), right click goes back (B). The first click calibrates: put it on the highlighted slot. | Left Alt |
| Screenshot: saves a PNG to the `screenshots` folder (next to `settings.ini`) | F12 |
| Photo mode: a free camera. Fly with the move keys, look with the mouse (or right stick), Space / Left Ctrl go up / down, Left Shift is faster. With FPS++ the world slows to a near stop. Press again to leave. | P |

Input is ignored while the game window isn't focused.

| Key | What |
|---|---|
| F1 | Settings menu (mouse; F1 or Esc closes it) |
| F11 | Fullscreen on/off |
| F9 | One-frame GPU capture (debugging) |
| Mouse | Camera (when mouse look is on; the cursor is captured while the game window is focused and the menu is closed) |

Settings are saved to `settings.ini`, and mods go in `mods/`, both in the folder the game is started from.

### Using Cemu mods

Copy each mod's folder (the one with `rules.txt`) into `mods/`, then turn it on in F1 > Mods. What gets used:

- **Replacement files** (`content/`, `aoc/`): loaded when the game starts.
- **Texture rules and replacement shaders** (graphic packs): loaded when the game starts. Presets show as dropdowns under the mod.
- **Code patches** (`patch_*.asm`, `patches.txt`): these are built into the game code, so after turning such a mod on or off, or changing its presets, generate the game code again: `setup.bat -Regenerate`, or add `--mods <run folder>\mods --settings <run folder>\settings.ini` to the `cafe-recomp` command.
- Not supported yet: screen output shaders (`output.glsl`, `upscaling.glsl`, `downscaling.glsl`). Packs older than version 4 (OpenGL-only shaders) have their shaders skipped, as in Cemu.

Don't add a second FPS++ or a resolution pack: FPS++ is already included, and the resolution is in Settings > Graphics. A mod's resolution rules win over the built-in setting.

## High frame rates (FPS++)

BotW's game logic is tied to its frame rate, so without help it only runs at the right speed at 30 fps. The FPS++ pack from the Cemu community fixes that by adjusting the game's timing to the real frame rate. A copy of it is included in `packs/FPS++` (CC0-1.0, credits in [`packs/README.md`](packs/README.md)), so you don't need Cemu or a separate download. It is applied **when the game code is generated**:

- `cafe-recomp ... --patch packs/FPS++` builds it into the game. Leave `--patch` out for the console's 30 fps.
- Its preset choices can be set with `--preset "<pack>/<category>=<preset>"` or a single value with `--var '$name=value'`. For example, `--var '$fpsLimitNormal=360'` sets FPS++'s own limit to 360.
- In the game, **Settings > Display > Frame rate cap** sets the cap you actually play at (no cap, or 30 to 360). VSync off is needed to go above your monitor's refresh rate.
- `cafe-patchcheck <pack folder>` checks a pack without generating anything: it reports the patches, presets, extra code and any errors. Other Cemu-format code patch packs can be applied the same way.

## Quick start (Windows)

1. Install **Visual Studio 2022** with "Desktop development with C++", **C++ Clang Compiler for Windows** and **MSBuild support for LLVM (clang-cl)**, plus **Git** and the **Vulkan SDK**.
2. Have your own dump of the game ready (base game, update v1.5.0 / v208, optional DLC).
3. Double-click **`setup.bat`**. It asks for your dump's folders (and links them into `game\`), asks whether to use FPS++, builds everything and starts the game. The first build takes a while.
4. After that, double-click **`play.bat`** to play. Saves, `settings.ini` and `run.log` are in the `play` folder.

Run `setup.bat` again after updating the project (`git pull`); it only redoes what's needed. Options: `setup.bat -Regenerate` (generate the game code again), `-Fps` / `-NoFps` (switch FPS++ on or off), `-Copy` (copy the game files instead of linking them), `-NoLaunch`.

## Building (Windows, step by step)

Requires Visual Studio 2022 with the C++ workload plus **C++ Clang Compiler for Windows** and **MSBuild support for LLVM (clang-cl)**, CMake, Ninja, Git, Python 3 and the Vulkan SDK. Use **Developer PowerShell for VS 2022**.

```powershell
# 1. tools
cmake -S . -B build
cmake --build build --config Release

# 2. put YOUR dump into game\base, game\update and (optionally) game\dlc (see game\README.md; git ignores them),
#    then generate the game code from it (keep the output private)
.\build\Release\cafe-recomp.exe game\update\code\U-King.rpx D:\ppc

# 3. build the game with Clang
$env:Path = "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Tools\Llvm\x64\bin;$env:Path"
cmake -S . -B build-game -G Ninja -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl -DCMAKE_BUILD_TYPE=Release -DPPC_DIR=D:/ppc
cmake --build build-game --target botw

# optional: high frame rates with the included FPS++ pack (packs/FPS++)
.\build\Release\cafe-recomp.exe game\update\code\U-King.rpx D:\ppc hooks.txt --patch packs\FPS++ --var '$fpsLimitNormal=360'
# then rebuild (step 3). Settings (F1) > Display > Frame rate cap picks the actual cap.

# 4. run: it finds the game folder by itself (folders on the command line, or saved in settings.ini [game], also work)
.\build-game\botw.exe 2> run.log
```

## Building (Linux)

**Status: experimental.** The tools and the runtime compile on Linux (the project's own checks build them there), but the full game build has not been run on Linux yet. Sound output is Windows-only for now, so the game runs silently.

Requires a C++20 compiler (Clang 17+ or GCC 13+), CMake 3.24+, Ninja, Git, Python 3, a Vulkan driver plus its development headers, and the X11/Wayland development packages GLFW needs. Other dependencies (fmt, glm, glslang, Boost, imgui, zstd) are downloaded by CMake.

```bash
# Debian/Ubuntu example
sudo apt install build-essential clang cmake ninja-build git python3 libvulkan-dev \
    libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev libwayland-dev libxkbcommon-dev

# 1. tools
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --target cafe-recomp cafe-patchcheck

# 2. generate the game code from YOUR executable (keep the output private)
# put YOUR dump into game/base, game/update and (optionally) game/dlc first (see game/README.md)
./build/cafe-recomp game/update/code/U-King.rpx ~/ppc hooks.txt
#    optional high frame rates: add --patch packs/FPS++ --var '$fpsLimitNormal=360'

# 3. build the game
cmake -S . -B build-game -G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
    -DCMAKE_BUILD_TYPE=Release -DPPC_DIR=$HOME/ppc
cmake --build build-game --target botw

# 4. run (finds the game folder by itself)
./build-game/botw 2> run.log
```

## Building (macOS, Apple Silicon)

**Status: not supported yet (planned).** The recompiled game code is plain C++ and can be compiled for ARM, but the runtime still needs a Mac port:
- sound through Core Audio instead of XAudio2;
- memory mapping for Apple Silicon's 16 KB pages;
- ARM versions of a few Intel-only parts of the Cemu code;
- graphics through MoltenVK (Vulkan on Metal), where fast pipeline linking and direct memory access may not be available.

The command-line tools (`cafe-recomp`, `cafe-patchcheck`) should already build. Requirements: Xcode command-line tools, CMake, Ninja, Git, Python 3 and the Vulkan SDK (includes MoltenVK), for example with Homebrew:

```bash
xcode-select --install
brew install cmake ninja git python
# Vulkan SDK (with MoltenVK): https://vulkan.lunarg.com/sdk/home#mac

cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --target cafe-recomp cafe-patchcheck
```

Building and running the game itself on a Mac comes with the port.

## Licensing

Original code in this repository: MIT. `packs/FPS++` is from the Cemu community graphic packs (CC0-1.0); its authors are credited in `packs/README.md`. The H.264 decoder in `third_party/cemu/dependencies/ih264d` is Android's libavc (Apache-2.0, see its `NOTICE`), as bundled by Cemu. Files in `third_party/cemu/`, and runtime files marked as derived from Cemu, are under the Mozilla Public License 2.0 (see `third_party/cemu/LICENSE.txt`). The recompiler's design follows [XenonRecomp](https://github.com/hedge-dev/XenonRecomp) (MIT).
