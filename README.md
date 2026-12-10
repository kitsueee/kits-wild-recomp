# kits-wild-recomp

Being transparent, this project is made mainly with the use of Claude.

A static recompilation of the **Wii U version** of *The Legend of Zelda: Breath of the Wild* into a native PC program. The game's PowerPC code is translated ahead of time into C++ and compiled for x86-64; Cafe OS (the Wii U operating system) is reimplemented on the host, reusing parts of [Cemu](https://github.com/cemu-project/Cemu).

**You must supply your own dumped copy of the game** (base game + update, DLC optional). This repository contains no game code, no game assets and no generated code, and will not help obtain them.

## Status

**Progress: 3 of 5 checklist items done (60%).** The percentage counts checklist items, not effort: the remaining items (especially the renderer) are much larger than the finished ones.

See [CHANGELOG.md](CHANGELOG.md) for what changed in each session.

Current state: the game boots straight to the title screen and runs in a Vulkan window, with sound, controller/keyboard input and shooter-style mouse look. Work is now on getting in-game rendering fully correct and on high frame rates.

What works today:
- **Graphics:** Cemu's renderer on Vulkan, internal resolution up to 4K, fast pipeline compiling, colour adjustments, optional FPS/draw-call overlay.
- **Sound:** the game's audio mixer (from Cemu) played through XAudio2, with volume, mute and mute-in-background.
- **Input:** controllers (by button label), keyboard, and mouse look (left/right is exact 1:1; up/down steers the game's camera and lags slightly).
- **Settings menu (F1):** display, colour, graphics, mouse, mods, overlay, audio and controls. Saved to `settings.ini`, which can also be edited while the game runs.
- **Mods:** graphic-pack / BCML-style content mods in a `mods/` folder.
- **High frame rates:** your own FPS++ graphic pack can be built into the game at recompile time (see below). Busy areas currently run at about 70-115 fps, limited by the GPU emulation thread; making that lighter is the current work.

### Milestones
- [x] Milestone 1: boots, loads files and reaches the frame loop (graphics stubbed)
- [x] Milestone 2: first image visible in a window (BotW has no Nintendo logo; it goes straight to the title screen)
- [x] Milestone 3: title screen with working input
- [ ] Milestone 4: in-game and playable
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

The game sees a Wii U GamePad. A controller (Xbox, PlayStation, Switch Pro and others) maps by button label: A is A, B is B, and so on. LB/RB are L/R, the triggers are ZL/ZR, View/Select is −, Menu/Start is +.

| GamePad | Keyboard |
|---|---|
| Left stick | W A S D |
| Right stick | I J K L |
| D-pad | Arrow keys |
| A / B | Enter / Backspace |
| X / Y | X / Y |
| L / R | Q / E |
| ZL / ZR | 1 / 3 |
| + / − | P / M |
| Stick clicks (L / R) | F / H |

Input is ignored while the game window isn't focused.

| Key | What |
|---|---|
| F1 | Settings menu (mouse; F1 or Esc closes it) |
| F11 | Fullscreen on/off |
| F9 | One-frame GPU capture (debugging) |
| Mouse | Camera (when mouse look is on; the cursor is captured while the game window is focused and the menu is closed) |

Settings are saved to `settings.ini`, and mods go in `mods/`, both in the folder the game is started from.

## High frame rates (FPS++)

BotW's game logic is tied to its frame rate, so without help it only runs at the right speed at 30 fps. Cemu's FPS++ graphic pack fixes that by adjusting the game's timing to the real frame rate. This project applies FPS++ (and other Cemu code patches) **when the game code is generated**:

- `cafe-recomp` reads the pack from **your own disk** with `--patch <pack folder>`. Nothing from the pack is copied into this repository.
- Its preset choices can be set with `--preset "<pack>/<category>=<preset>"` or a single value with `--var '$name=value'`. For example, `--var '$fpsLimitNormal=360'` sets FPS++'s own limit to 360.
- In the game, **Settings > Display > Frame rate cap** sets the cap you actually play at (no cap, or 30 to 360). VSync off is needed to go above your monitor's refresh rate.
- `cafe-patchcheck <pack folder>` checks a pack without generating anything: it reports the patches, presets, extra code and any errors.

## Building (Windows)

Requires Visual Studio 2022 with the C++ workload plus **C++ Clang Compiler for Windows** and **MSBuild support for LLVM (clang-cl)**, CMake, Ninja, Git, Python 3 and the Vulkan SDK. Use **Developer PowerShell for VS 2022**.

```powershell
# 1. tools
cmake -S . -B build
cmake --build build --config Release

# 2. generate the game code from YOUR executable (keep the output private)
$t = "C:\path\to\cemu\mlc01\usr\title"
.\build\Release\cafe-recomp.exe "$t\0005000e\101c9400\code\U-King.rpx" D:\ppc

# 3. build the game with Clang
$env:Path = "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Tools\Llvm\x64\bin;$env:Path"
cmake -S . -B build-game -G Ninja -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl -DCMAKE_BUILD_TYPE=Release -DPPC_DIR=D:/ppc
cmake --build build-game --target botw

# optional: high frame rates with YOUR FPS++ graphic pack (read from your disk, never copied into the repo)
$fps = "C:\path\to\cemu\graphicPacks\downloadedGraphicPacks\BreathOfTheWild\Mods\FPS++"
.\build\Release\cafe-recomp.exe "$t\0005000e\101c9400\code\U-King.rpx" D:\ppc hooks.txt --patch $fps --var '$fpsLimitNormal=360'
# then rebuild (step 3). Settings (F1) > Display > Frame rate cap picks the actual cap.

# 4. run (base, update, DLC title folders)
.\build-game\botw.exe "$t\00050000\101c9400" "$t\0005000e\101c9400" "$t\0005000c\101c9400" --seconds 30 2> run.log
```

## Licensing

Original code in this repository: MIT. Files in `third_party/cemu/`, and runtime files marked as derived from Cemu, are under the Mozilla Public License 2.0 (see `third_party/cemu/LICENSE.txt`). The recompiler's design follows [XenonRecomp](https://github.com/hedge-dev/XenonRecomp) (MIT).
