# Changelog

One entry per work session: what changed, what works now, and what's next. Technical detail is in the git commit messages.

## 2026-12-10

### Fixed
- Up/down mouse look inside shrines: some cameras set their own up/down angle every frame, so the direct 1:1 angle didn't stick. When a camera keeps overriding it, up/down for that camera goes through the right stick instead.
- Mouse look no longer turns the camera during cutscenes (it moved an off-screen camera that the game then snapped back): the mouse only steers while the normal follow camera is the one on screen.
- The GamePad's motion sensor now reads as a GamePad held still (orientation and tilt like Cemu reports without motion controls) instead of all zeros.
- **Mods with code patches that call into the middle of a game function** (e.g. the BotW Randomizer's one-line patch) crashed while loading: when that code returned past the function, the recompiled code carried on as if it had come back normally. Such patched calls now check where they returned to.
- Crash reports list the last 16 files the game opened.

### Added
- **Cemu mods:** graphic packs in `mods/` now load their texture rules (`[TextureRedefine]`) and replacement shaders, with presets chosen in F1 > Mods. Code patches from mods are built in when the game code is generated (`setup.bat -Regenerate`, or `cafe-recomp --mods <folder> --settings <settings.ini>`). Screen output shaders aren't supported yet.
- **Controllers:** face buttons now go by position like the Wii U GamePad and Cemu (bottom = B, right = A, left = Y, top = X; switchable in F1 > Controls). Sticks use a round dead zone that's rescaled, and a stick pushed 90% of the way counts as all the way, so walking, running and turning reach full speed. Dead zone and full range are adjustable. `run.log` notes how far the sticks actually go.
- **One-step setup on Windows:** double-click `setup.bat`. It finds Visual Studio with Clang, asks for your own game dump with folder pickers (linked into `game\`), asks about FPS++, builds everything and starts the game. `play.bat` starts it afterwards; saves, settings and logs go in `play\`.
- **Screenshot key** (F12, rebindable): saves a PNG to `screenshots\`.
- **Photo mode** (P, rebindable, first version): a free camera flown with the move keys and the mouse, up to 150 m from where it starts; with FPS++ the world slows to 1% while it's on (a full stop hung the game during combat). Leaving photo mode undoes the freeze straight away, and if the game stops running frames while frozen it unfreezes and leaves photo mode by itself. Needs the game code generated again (new hooks in `hooks.txt`).
- **Mouse in the inventory:** while the inventory is open the cursor shows by itself (Settings > Mouse), the highlight follows the slot under the mouse, left click = A, right click = B; Left Alt shows the cursor anywhere. One calibration click on the highlighted slot. The System tab is still in progress: its option number is found automatically each run, but the list calibration doesn't work yet.
- **Rebindable keyboard and mouse buttons** (F1 > Controls) with a PC default layout; side mouse buttons open the weapon and shield menus.
- Tab no longer swaps to the GamePad screen.
- **Mouse look up/down is now instant and 1:1:** the mouse sets the camera controller's own pitch angle (found with new probes) instead of steering the game's stick, so the game's camera smoothing no longer delays it.
- **Movie playback:** Cemu's h264 library with Android's libavc decoder (Apache-2.0).
- **Save import:** Settings > About > Import save, or `--import-save <folder>`; current saves are backed up first.
- **Game files in the project's `game/` folder** (`game/base`, `game/update`, `game/dlc`, ignored by git), found automatically.
- **FPS++ included** in `packs/FPS++`, copied unchanged from the Cemu community graphic packs (CC0-1.0) with credit to its authors (Xalphenos, rajkosto, epigramx, Crementif, leoetlino, Pig and Exzap) in `packs/README.md`. No Cemu install or download is needed: `cafe-recomp ... --patch packs/FPS++`.
- **Game folders without an emulator:** the dump can be anywhere; folders are saved in `settings.ini` `[game]`, and on Windows a folder picker asks for them the first time.
- **Cemu code patches at recompile time** (`cafe-recomp ... --patch <pack folder>`): graphic pack patches such as FPS++ are read from your own disk, assembled with Cemu's PowerPC assembler and built into the game.
  - Patched instructions replace the game's code before translation.
  - The pack's extra code ("code cave" at `01800000`) is translated like game code.
  - Game functions are split where cave code jumps back into them.
  - System calls the patches use (`OSSleepTicks`, `GX2SetSwapInterval`) are linked to the runtime.
  - Data edits and the cave's variables are written into memory at startup (`ppc_patches.cpp`, generated, never committed).
  - Presets: the pack's defaults, or `--preset "<pack>/<category>=<preset>"` and `--var '$name=value'`.
- `cafe-patchcheck` also lists the cave functions and every jump out of the cave.
- **FPS++ support in the runtime:** with FPS++ built in, the game sets its own swap interval (no 30 fps floor), flips happen right away with vsync off instead of waiting for a 60 Hz tick, and a new **Frame rate cap** setting (Settings > Display: no cap, 30-360) limits the frame rate. FPS++ scales game speed to the real frame rate.

- **Experimental direct memory access** (Settings > Graphics > Experimental, restart to apply): the graphics card reads vertex and constant data straight from game memory instead of the CPU copying it for every draw. This turns on a path Cemu wrote but left disabled, with two fixes:
  - fast repeat draws now always re-send each object's constant-data address (before, objects reused the previous object's data: invisible doors and chests, floating grass);
  - "GPU finished" signals reach the game only once the graphics card has really finished, so the game can't overwrite data still in use (textures glitching). `CAFE_DM_DEFER=0` turns this off for testing.
- **Diagnostics in `run.log`** (every 5 seconds): what the frame thread waits on, where the GPU thread's frame time goes (idle, fence waits, readbacks, present), and the cost of each step of a draw.

### Changed
- `cafe-recomp` removes old `ppc_recomp.N.cpp` files before writing, so a smaller output never leaves stale files in the build.

### Fixed
- **FPS++ stuck at 60 fps:**
  - FPS++ skips the game's vsync wait by changing the address its patch code returns to; the recompiler now follows that.
  - The game makes the GPU wait for one vsync after each flip, and vsync events ticked at the console's 60 Hz. With vsync off in the game they now tick at the frame rate cap (or 1000 Hz with no cap).
- The frame rate cap setting was ignored when changed in the menu.
- The patch recompiler build on Windows (missing Boost.Nowide, glm, Boost.StaticString).

### Works now
- FPS++ above 60 fps at normal game speed. In busy open-world areas the frame rate is limited by the GPU command translation thread (Cemu's GPU emulation): about 70-115 fps on an i5-12600K.

### Next
- Make the GPU command translation lighter: cache texture and index setup between draws, fewer render pass restarts, shorter waits for the GPU in direct memory mode.
- Long term: answer GX2 graphics calls with Vulkan directly instead of emulating the Wii U GPU (native graphics).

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
- With the renderer on, the game runs for minutes without crashing at about 60 fps. Its shaders translate without errors, every draw reaches Vulkan, and each frame is copied to the window. The picture is still black, because the game hasn't drawn its title screen yet (see below).
- Audio: the 3 ms AX frame tick now runs. Each tick calls the game's audio frame callbacks and its final-mix callbacks (with silent sample buffers); aux callbacks are recorded. Still silent.
- Diagnostics:
  - `--screenshots N` saves N frames as BMP files.
  - `--sync-shaders` compiles shaders before drawing, without async.
  - The 5-second status line now counts draws and the reasons any were skipped.
  - At exit, `--seconds` prints every game thread and what it is waiting on.
  - `CAFE_SHADER_DEBUG=1` logs shader, render-target and scan-out details.
  - `CAFE_BT=<function names>` prints the game's call stack at calls to those system functions.
  - Each game thread's exit is logged.

### Milestone: title screen
- **The title screen renders correctly** in a window (tested on the software Vulkan driver in the cloud): background, logo, menu, version and DLC text.
- Cause of the black screen: GX2's default-state and context-state functions were stubs, so the GPU never got its default register state. Without it the viewport transform stayed off, and every vertex ended up in a corner of the screen. Cemu's `GX2_ContextState.cpp` is now ported.
- How it was found:
  - forced every pixel shader to white: still nothing;
  - forced every vertex full-screen: a full image, so drawing and readback work;
  - read the decompiled vertex shaders: they treated positions as window coordinates.
- Debug switches added:
  - `CAFE_SCAN_RT=n` shows render target n instead of the game's output;
  - `CAFE_PS_WHITE` and `CAFE_VS_FULLSCREEN` override shader outputs;
  - `CAFE_FORCE_UNIFORMS` re-uploads uniforms on every draw;
  - `CAFE_DUMP_SHADERS` writes decompiled shaders to `userdata/dump/shaders`.

### Windows
- The renderer branch builds and runs on Windows. On the RTX 3070 Ti it held a steady 60 fps at the title screen; the menu ran at double speed.
- Build fixes:
  - fetched zstd, Boost.Random and glslang now build;
  - clang-cl AVX2 code compiles;
  - Cemu's Windows lock class is included.

### Game speed
- BotW is tuned for 30 fps: its menu and game logic advance a fixed step per frame. Showing a frame every vsync (60 per second) ran everything at double speed.
- Frames are now capped at 30 fps by default, as on the console. `--fps 60` gives the old behaviour, which runs too fast.
- Running at higher frame rates and correct speed needs timing patches, as Cemu's FPS++ does. That's now on the checklist.
- `GX2GetSwapStatus` now reports the last swap-request time for both timestamps, as in Cemu.

### Input
- The game reads a Wii U GamePad driven by the keyboard and the first connected controller. Buttons and sticks work; touch and motion are not mapped yet. Controls are in the README.
- Tested in the cloud: pressing Down at the title screen moves the menu cursor.
- `CAFE_INPUT_DEBUG=1` logs input changes; `CAFE_INPUT_ALWAYS=1` keeps input active when the window isn't focused.

### Gameplay
- The game loads into gameplay on Windows and runs at 30 fps (about 4,000 draws per frame) without crashing.
- Animated and CPU-updated objects were missing or wrong: Link, the chests, the Shrine of Resurrection doors, text, and grass. Cause: `GX2Invalidate` was a stub and the cache-flush functions (`DCFlushRange`, `memcpy`, …) did nothing, so the renderer never learned that the game had rewritten vertex and uniform data. Ported Cemu's `GX2Invalidate`; the flush functions now notify the buffer cache, as in Cemu.

- Grass and trees animated far too fast. The GPU timing functions now behave as in Cemu (no valid bottom-of-frame timestamp, GPU time converts to 0), so the game doesn't adapt to measured GPU load.
- Grass and trees still jittered. Real cause: `GX2SetGPUFence` wrote the fence value on the CPU instead of making the GPU wait for it. The game uses these fences to hold the GPU back until the CPU has finished building vegetation data. Ported Cemu's version (a `WAIT_REG_MEM` packet).
- Grass and trees still went haywire, worse over time. Cemu has a BotW-only shortcut that counts a frame as shown on every vsync, even if the GPU thread hasn't reached that frame yet. With native-speed CPU code the game then reused per-frame buffers the GPU was still drawing from. BotW now uses Cemu's general path: a flip counts only once the GPU has processed the frame's swap. `CAFE_BOTW_FLIP_HACK=1` restores the shortcut.
- **F9 frame capture** (debugging): writes every draw of the next frame to `capture/capture_NNN.txt`. For each draw it records the shader IDs, vertex buffers and vertex-shader uniforms, with the first values and counts of NaN, infinite and huge values. Captures come from game memory and stay on the user's machine.
- Save thumbnails (`caption.jpg`) don't show yet. The game decodes them itself and only reads them when a save list is shown; still to investigate.

### Recompiler and runtime fixes
- **Float registers keep exact bits.** `lfs`/`stfs` now pass every 32-bit pattern through unchanged, including signaling NaNs, as the Espresso does. Before, x86's float↔double conversion flipped a bit in such patterns, corrupting packed data (colours, normals, flags) that the game copies through float registers. The game code must be regenerated with `cafe-recomp`. New `float_bits` test.
- **Spin-loop hint.** BotW's job-queue workers spin on an empty queue. As in Cemu, they now yield instead of burning a core. The recompiler finds the loop by its instruction pattern (one match in v1.5.0) and inserts a call to `ppcSpinHint`.
- `GX2SetAlphaToMaskReg`, `GX2InitDepthBufferHiZEnable` and `GX2SetLineWidth` are explicit no-ops, as in Cemu.
- **Crash reports** now include the game's call stack (guest function addresses) on Windows and Linux, without debug symbols.
- `cafe-recomp` only rewrites generated files whose content changed, so re-running it doesn't force a full rebuild.
- The float-register fix didn't change the foliage. New observation: it breaks and fixes itself in waves. Debug switch `CAFE_FLUSH_CACHE_ON_SWAP=1` makes the buffer cache re-check every page it uses each frame. If that stabilises the foliage, the renderer is drawing from stale copies of data the game changed without announcing it.
- Re-checking every cached page each frame didn't stop the waves, so the data isn't stale. Observation from play: foliage is fine in calm air, goes wavy as a gust builds and wild at its peak, so the wind input is suspect. The wind shader (the stream-out pass) reads 57 uniform vectors and samples textures in the vertex shader, including a 3D noise volume.
- The watch log showed the wind uniforms stay sane through calm and crazy phases, so the CPU-side wind values aren't the cause. Remaining suspect: the textures the wind shader samples (a 3D noise volume and two 2D maps). `CAFE_WATCH_VS` now also writes `watch_tex.log`: each texture's format, size, tiling and a per-frame hash of its contents.
- Texture watch result: the wind shader's textures never change during play. They are a 32×32×32 RGBA8 noise volume (linear-aligned, pitch 64), a 1280×720 MEM1 texture and a 1024×1024 map. So the suspect is how the static noise volume was generated or decoded. The watch now also saves each texture's raw memory once (`watch_tex_unit<N>_<addr>.bin`) for inspection.
- Noise-volume dump: the 32×32×32 wind noise is valid, smooth, tileable noise (neighbouring texels differ by about 13–19 out of 255), and the padding half of each row is empty as the linear-aligned layout expects. Its data and layout are fine. Stream-out position save/restore is GPU-only and identical to Cemu. **Foliage is parked again.** Every input of the wind pass checks out; the differential tester (recompiled code vs Cemu's interpreter) is the planned next tool.
- Debug switch `CAFE_WATCH_VS=<vertex shader hash>` logs that shader's uniforms once per frame to `watch.log`; **F8** writes a marker into that log.
- **Booting with no save works.** A fresh folder now shows the "Press A" prompt and plays the intro. The cause was BotW's job-queue spin loop: with no save, two worker threads spun on it forever, and the spin hint above (yield while the queue is empty, as Cemu does) unblocked them. Saving a new game and loading it back is still to be verified.

### Shaders: "it just works"
- **No shader loading screen.** Cemu's "Loading cached shaders/pipelines" screen, its boot background image and its boot sound are gone. Caches load silently before the game starts. `CAFE_SHADER_LOADING_SCREEN=1` brings the screen back for debugging.
- **Fast-linked pipelines (`VK_EXT_graphics_pipeline_library`).** Each pipeline is now built from four parts that are compiled once and reused: vertex input, vertex/geometry shader with rasterizer state, pixel shader with depth/stencil state, and blend state with render target formats. A new state combination only needs a fast link of parts that already exist (well under a millisecond) instead of a full driver compile, so most new pipelines no longer stall or skip draws. The parts also go into the Vulkan pipeline cache, so they persist between runs. GPUs or drivers without the extension use the old full pipelines; `CAFE_NO_GPL=1` forces the old path for comparison. The log says which path is in use.
  - `VK_EXT_shader_object` was considered, but it needs dynamic rendering, which Cemu's renderer doesn't use (it is built around render passes). Pipeline libraries give the same benefit and fit the renderer as it is.
- **No "Compiling shaders / pipelines" popups.** Cemu's corner popups are hidden; `CAFE_SHADER_OVERLAY=1` shows them for debugging.
- Planned next: translating the game's shaders ahead of time from the user's own game files, kept only on the user's PC.

### Code patches (FPS++), stage 1: reading and assembling
- **Cemu-style code patches can now be read and assembled.**
  - The `cafe_patches` library reads a pack's `rules.txt` presets: `[Default]` values, `[Preset]` with category, default and condition, and per-category choices.
  - It reads its `patch_*.asm` / `patches.txt` files: groups with `moduleMatches`, `.origin = codecave`, `0xADDR = ...` edits, labels (including labels at game addresses), named constants, `$preset` variables, `import.<lib>.<func>` and `@ha/@l` expressions.
  - It assembles everything with Cemu's PPC assembler (MPL-2.0), imported into `third_party/cemu/Cemu/PPCAssembler` with Cemu's expression parser.
- The result is a list of edits to the game's code and data, a code cave image at `0x01800000` (where Cemu puts it), the cave's code entry points, the game addresses cave code jumps back into, and placeholder addresses for system functions.
- **`cafe-patchcheck <pack folder>`** prints all of that for a pack. On the user's installed FPS++ it reports 0 errors: 49 edits to the game, 2.6 KB of cave code with 62 entry points, 2 jump-back points and 2 system calls, with the default presets (Normal Settings, 60 FPS limit).
- Only groups made for U-King.rpx v208 are used (Cemu module value `0x6267BFD0`). Mods are read from the user's own disk; nothing from them is added to the repository.
- Next: recompiling with the patches applied (cave code translated as extra functions, game functions split at the jump-back points, system calls connected to the runtime), then lifting the 30 fps cap.

### Mouse look (first version: left/right)
- **Mouse look** (Settings > Mouse, off by default). While you play, the cursor is captured and raw mouse movement (no Windows acceleration) turns the camera left and right by exactly `0.022 x sensitivity` degrees per mouse count. The page also shows cm per full turn at 400/800/1600 DPI. The mouse is released for the settings menu and when the window loses focus. Movement made while the game isn't updating the camera (pause menu, loading) is dropped rather than applied all at once later.
- **How it works.** An entry hook on the camera controller's update (`02C07C84`, listed in `hooks.txt`) runs every frame. Each eye-position copy in the controller is turned around the orbit target (Link), and each stored facing direction is turned in place by the frame's mouse angle. A turn test confirmed that the game keeps the new angle and that the view stays correct. The right stick still works alongside the mouse.
- The investigation tools used to find all this are still in the runtime: the stick probe (`CAFE_STICK_PROBE=1/camera/camobj/camkick`, F7) and memory watchpoints.
- **Up/down:** the game keeps its own up/down angle and eases it back toward the middle. Writing the angle directly didn't hold, in any of four tries: eye copies, then the facing matrix, then the orientation quaternions, then direct writes on top of the steering.
  - Mouse up/down therefore moves a target angle, and the game's right stick is steered toward it each frame, so the game tilts its own camera. It's smooth and holds wherever you leave it, but it trails the mouse slightly.
  - Using the real stick up/down hands control back to the game.
  - To make up/down instant, the plan is to find the easing function (probe `CAFE_STICK_PROBE=camease`) and skip it during mouse look with an entry hook.

### Sound
- **The game now has sound.** BotW's audio goes through the Wii U's AX library: the game sets up sound "voices" and AX mixes them every 3 ms. This now uses Cemu's AX implementation (MPL-2.0), which handles:
  - ADPCM and PCM decoding, resampling, volume envelopes and filters;
  - mixing into the main and effect buses;
  - the game's effect and final-mix callbacks.
- Before, sound calls were silent stand-ins.
- The 3 ms audio frame runs on a runtime thread that gives the game's callbacks their own guest context. It runs a little ahead whenever the sound device is low on data.
- Output on Windows goes through XAudio2 at 48 kHz, in stereo, 5.1 or mono. Elsewhere, the audio is mixed but not played.
- Fixed: the first build was silent. "Mute in background" asked Windows for the window's focus from the audio thread, and Windows always answers "not focused" to other threads. Focus now comes from the window's focus events.
- **Audio settings** (Settings > Audio): volume, mute, mute while the window is in the background (on by default), and speaker setup (after a restart). Saved under `[audio]` in `settings.ini`.

### Resolution up to 4K
- **Internal resolution setting** (Settings > Graphics): 1280x720 (original), 1600x900, 1920x1080, 2560x1440, 3200x1800 or 3840x2160 (4K). It scales the game's 1280x720 render targets, the smaller copies it makes of them for bloom and blur, and the 854x480 GamePad image. Changing it takes effect after a restart.
- It works the way Cemu's resolution graphic packs do: texture rules matched by size, applied through Cemu's texture-overwrite path. The rules are generated by the program, so no graphic pack is needed.

### Fixed
- **Turning on the stats overlay crashed the game.** Cemu's overlay keeps a per-CPU-core usage table that is normally set up when Cemu starts. Nothing set it up in this build, so the first stats update wrote into an empty table. It is now set up on first use.

### Settings menu redesign and mods
- **New look.** The menu now dims the game and shows a rounded panel with a page list on the left. Each setting is a row with a short explanation and its control on the right. On/off settings are switches and VSync is a segmented choice. The Color page has a live preview strip. The menu uses the system font (Segoe UI on Windows) instead of the built-in pixel font, and fades in when opened.
- **Mods.** Each mod goes in its own folder inside `mods/` (next to where the game is started), with `content/` and/or `aoc/` files that replace game and DLC files. That's the same layout as Cemu graphic packs and BCML output, so those folders can be copied in as they are. The Mods page:
  - lists the mods with their name and description from `rules.txt`;
  - turns each one on or off and sets the load order (higher wins);
  - opens the folder and rescans it.
- Mod changes apply on the next start. Cemu code patches (`.asm`) aren't supported yet; mods that have them are flagged, and their file replacements still load. The load order is saved in `settings.ini` under `[mods]`.

### Settings menu (F1)
- **In-game settings menu.** F1 opens it (F1 or Esc closes it); it is used with the mouse, and the game ignores controller and keyboard input while it is open. Tabs:
  - **Display:** fullscreen (also F11, borderless on the monitor the window is on), VSync (off / on / low-latency), upscaling and downscaling filters, stretch or keep 16:9.
  - **Color:** brightness, contrast, saturation, gamma, warmth, red/green/blue, each with a reset button.
  - **Graphics:** fast-linked pipelines (after a restart), never skip draws while shaders compile, show the shader popups.
  - **Overlay:** stats overlay position, frame rate, draw calls, video memory.
  - **Audio:** placeholder until sound works. **Controls:** the full keyboard and controller layout. **About.**
- Every change applies immediately and is saved to `settings.ini`, which now has `[display]`, `[color]`, `[graphics]` and `[overlay]` sections.

### Settings file
- **`settings.ini`** is created next to where the game is started (for example `D:\Claude\botw-fresh\settings.ini`). Changes are applied while the game runs, within half a second.
- First section, `[color]`: brightness, contrast, saturation, gamma, warmth (cooler/bluer to warmer/more orange) and red/green/blue strength. The adjustments are applied to the final image, after the game's own colour processing.

### Lighting (first room)
- **Fixed (confirmed on Windows):** the pool glows cyan again, the room's haze is back, and the texture glitches in the first room are gone. Cause: several GX2 functions were empty stubs, some of them silently overriding Cemu's real versions:
  - `GX2CopySurface` and `GX2ConvertDepthBufferToTextureSurface` never copied anything (Cemu's versions were compiled in but never registered);
  - `GX2SetSpecialState` replaced Cemu's version;
  - occlusion queries always reported 0 visible samples, and conditional rendering did nothing.
  Now Cemu's surface copies, special state and `GX2_Query.cpp` (ported) are used. Every copied GX2 module's init is called.
- Compared with Cemu, the pool's glow is yellow instead of cyan (red and blue swapped on some surfaces) and the room's teal haze is missing. Renderer settings and readback rules match Cemu. Next: an F9 capture during the cutscene.

### Grass and trees: fixed
- **Confirmed fixed on Windows** by the GX2 stub fix (surface copies, depth-to-texture conversion, occlusion queries). The wind stream-out shader samples a full-screen depth texture that `GX2ConvertDepthBufferToTextureSurface` was supposed to fill, and that never happened. As the wind grew, the garbage depth values pushed the foliage further off.
- The notes below are kept for the record.

### (Earlier) Parked: grass and trees
- Vegetation still glitches in gameplay: blades and branches stretch towards the sky and move erratically.
- What's known:
  - The vegetation is generated by a GPU stream-out pass, which my build translates and runs exactly as Cemu does.
  - Ruled out: invalidation and cache flushes, fences, frame pacing, GPU timing, stream-out, and the CPU float, paired-single and atomic translations.
- Most likely cause: a miscompiled instruction in the CPU code that fills the pass's inputs.
- Plan: a differential tester that runs game functions through both the recompiled code and Cemu's PowerPC interpreter, and reports the first difference.

### Noted for later (requested)
- Frame rates up to 360 fps at correct speed.
- Shaders without pre-built Vulkan pipelines, to avoid compile stutter (first step done: fast-linked pipeline parts).

### Known issue
- **With no save data, the game stops before the title screen.** With a save present it continues normally; Cemu's file log shows the same file order up to that point. On a fresh console the game should create a new save, so something on that path is missing.
- Earlier notes on this stall: the game stops loading after its startup and title packs. All its worker threads (resource loading, actor creation, the scene task manager) sit idle waiting for work, and the main loop keeps drawing a black frame. Something it polls each frame never reports ready. Ruled out so far:
  - a deadlock;
  - the missing audio tick and final-mix callbacks;
  - missing DLC files (that was only in the test copy);
  - wrong file or save error codes, async file calls;
  - the clock rate, alarms, lock failures and heap exhaustion.

### Next (planned)
1. **Code patches and FPS++** (about 2 sessions):
   - read Cemu `rules.txt` presets and `patch_*.asm` files from mods;
   - assemble them (PowerPC);
   - apply the edits and translate their code caves as extra functions when recompiling;
   - connect calls to system functions;
   - lift the 30 fps cap (60/120/144/240/360/uncapped in the menu).
   The user's own FPS++ pack is read from their PC; nothing from it is committed.
2. **Shaders ahead of time** (2-3 sessions): the world shaders are 9 Yaz0-compressed BFSHA (v4.5) archives in the update's `Pack/Bootup_Graphics.pack`.
   - Extract every vertex and pixel program from them.
   - Take the draw-time settings (vertex layout, render target formats) from the local shader cache.
   - Translate the programs into the local cache on first launch.

3. **Mouse look** (1-2 sessions; requested): the camera turns by exactly the mouse's movement.
   - Raw mouse input (GLFW raw motion), with no Windows pointer acceleration.
   - A fixed angle per mouse count, so the same hand movement always gives the same turn, at any frame rate.
   - Mouse movement is written straight into the camera's yaw/pitch, as code inserted at recompile time in the game's camera update. This applies to the normal camera and to bow/scope aiming.
   - The game's stick acceleration and camera easing are skipped for mouse movement, so there's no smoothing or lag.
   - First step: trace the right stick from VPADRead to the code that rotates the camera.
   - **Step 1 done (probe):** with the right stick held at marker values, the X/Y pair shows up together in 6 places:
     - `10A64370` and `10A64F54`, likely the VPADStatus buffers the game passes to VPADRead;
     - `3E5BDB8C`, plus `41C085A0`, `41C08D48` and `41C09CEC` (3 copies 0x7A8 / 0xFA4 apart), likely the game's controller objects at different processing stages.
     X alone appears in about 16 more places (derived values, not the raw stick).
   - **Step 2 done (watchpoints, 5 s in game).** The right stick's path through the game, by guest function:
     1. The VPADRead result buffer at `10A64370` is copied to `10A64F54` by `030D89F8`.
     2. `031A8778` stores it into the raw controller object at `3E5BDB8C`.
     3. `031A8020` reads it (726 reads) and writes three processed controller copies at `41C085A0`, `41C08D48` and `41C09CEC`.
     4. `030BD28C` reads all of them; it is a generic stick getter.
   - **Camera candidates** (consumers of the processed copies):
     - `02D7F8E0`, plus `02DE41BC`/`02DE4160` (called from `02D7FA74`/`02D7FB24`), read `41C085A0` once per frame. Call chain: `037A5110` <- `037A65C0` <- `0378B71C`.
     - `02E58D1C` reads `41C08D48` 318 times; called from `02C009C4` <- `037B89E8`.
   - **Steps 3-6 (camera search, entry hooks, camera object probes):**
     - The camera object (r3 of `03B0E264`/`03B0E3A8`/`03B0E76C`) holds the derived view data: look direction at +1008, view matrix at +992..+1056, position at +108.
     - `03B128E0` positions the camera every frame. Its r4 points to the camera's **view matrix** (row-major 3x4: rows are the camera axes, translation = -R*eye), followed by the eye position at +52/+60. That block sits right after the camera's own right-stick copy.
     - The view matrix is set each frame by `030BF280` (a matrix-set helper), called from `0318FF8C` <- `02C07714` <- `02C08CC0` <- `02C08E0C` <- `03416240`. The eye position is set by `02C0747C` in the same chain. That chain is the camera controller update, and the controller's yaw/pitch state is upstream of it.
     - The recompiler now supports entry hooks (`hooks.txt`). Mouse look will use one to add mouse rotation where the controller computes its orientation.
   - **Next:**
     - read the generated code for these candidates (in the local `ppc` output) to see which one turns the stick into a yaw/pitch change;
     - find the camera angle fields it writes (memory snapshots while spinning: floats changing at a steady rate);
     - add raw mouse counts to those angles at that spot, at recompile time.
   - Settings: on/off, sensitivity as degrees per count or cm per 360 at your mouse DPI, separate aiming sensitivity, invert. The cursor is captured while playing.

### Next
- Build and run the renderer branch on Windows with the RTX 3070 Ti.
- Controller input, so the menu can be used (milestone 3).
- Fix booting with no save data.
- Find what the main loop waits for (likely candidates: the save-data check with an empty save folder, an OS or system call returning a value the game doesn't expect, or the error-dialog path) and get the title screen drawing.
- Build and test the renderer branch on Windows with the RTX 3070 Ti.
