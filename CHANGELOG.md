# Changelog

One entry per work session: what changed, what works now, and what's next. Technical detail is in the git commit messages.

## 2026-12-09

The project went from nothing to the recompiled game booting and rendering into command buffers.

### Added
- **Loader:** reads Wii U executables (`.rpx`), including compressed sections, imports, exports and relocations. `rpxinfo` reports what an executable contains and which system functions it uses.
- **Recompiler:** finds all 203,455 functions in BotW v1.5.0 and translates every instruction (9.25 million) into C++, including the Wii U's paired-single float instructions and the compiler's switch tables. The whole game translates in about 5 seconds and compiles in about 5 minutes on a typical desktop.
- **Runtime:**
  - memory layout, executable loading, threads, locks, events, message queues, alarms, heaps and timing
  - file access that layers the update over the base game and mounts the DLC
  - saves in Cemu's folder layout
  - zlib, plus stand-ins for the system UI, controllers, accounts, SpotPass, amiibo and movies
  - silent audio
- **Graphics library:** Cemu's GX2 code for textures, render targets, shaders, state and drawing, connected through a small compatibility layer. Graphics commands are recorded into command buffers and display lists, and frames are paced to 59.94 Hz.
- **Diagnostics:** crash reports name the game function that crashed and its callers (Linux). `--seconds N` stops the game after N seconds and prints which system functions it called.
- **Tests:** synthetic executables that check the loader and the code generator (27 instruction-behaviour checks). They contain no game data.
- **Project:** README with a progress checklist, and this changelog. Private GitHub repository.

### Works now
- On Windows and Linux, the game boots, creates its threads, loads its startup and title data, mounts the DLC, checks for saves and runs its frame loop at about 55–57 frames per second. Nothing is drawn yet.

### In progress (branch `renderer-wip`)
- Cemu's renderer (GPU core, shader decompiler, Vulkan backend) compiles and links into the runtime. Pieces we don't use (settings UI, graphic packs, accounts, keyboard/error overlays, boot sound) are replaced by small stand-ins.
- Dependencies are fetched at build time in the versions Cemu uses (fmt, ImGui, Vulkan headers, glm, glslang, zstd, Boost, GLFW). OpenSSL is replaced by small built-in SHA-1/SHA-256.
- The GPU command ring (TCL) runs on host threads; GX2 command buffers are submitted to the GPU core from a pool, and each buffer is reused only after the GPU finished it.
- Frame presentation follows Cemu: swap and scan-buffer copy commands, flip/vsync counters and events, GX2 event callbacks on their own thread.
- The game opens a window (GLFW) and starts the GPU thread; `--headless` keeps the old no-window mode.

### Next
- Test the renderer with the game and fix what breaks on the way to the first image.
- Open a window and get the first image on screen.
