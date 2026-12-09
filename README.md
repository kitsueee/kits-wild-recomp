# botw-recomp

Static recompilation of the Wii U version of *The Legend of Zelda: Breath of the Wild* to a native PC program.

**You must supply your own dumped copy of the game.** This repository contains no game code or assets and will never help obtain them.

## Layout
| Path | What |
|---|---|
| `loader/` | RPX/RPL parser (zlib sections, imports/exports, relocations, file info) |
| `tools/rpxinfo/` | Inspect an RPX, list imports, dump code sections for the recompiler |
| `tests/` | Synthetic-RPX tests (no Nintendo data) |

Planned: `recompiler/` (PowerPC Espresso → C++, based on XenonRecomp, MIT), `cafe/` (Cafe OS HLE, adapted from Cemu, MPL-2.0), `gpu/` (GX2/Latte → Vulkan).

## Build (Windows)
Requires Visual Studio 2022 (Desktop C++ workload), CMake ≥ 3.20, Git, Python 3.
```
cmake -S . -B build
cmake --build build --config Release
build\Release\rpxinfo.exe <path>\code\U-King.rpx --report botw_report.txt
```

## Licensing
Original code: MIT. Files derived from Cemu remain MPL-2.0 and are marked as such.
