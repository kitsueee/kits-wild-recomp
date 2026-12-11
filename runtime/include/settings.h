// User settings: settings.ini in the folder the game is started from, plus the in-game settings menu (F1).
//
// The file is created with defaults and comments on first run. Edits made in a text editor are picked up
// while the game is running (the file is re-read when it changes); changes made in the menu are saved
// to the file straight away.
#pragma once
#include <map>

#include <string>
#include <vector>

namespace cafe {

struct ColorSettings {
    float brightness = 1.0f;   // multiplies the final image (1.0 = unchanged)
    float contrast   = 1.0f;   // around mid-grey (1.0 = unchanged)
    float saturation = 1.0f;   // 0 = black and white, 1 = unchanged, >1 = more colourful
    float gamma      = 1.0f;   // >1 brightens dark areas, <1 darkens them (1.0 = unchanged)
    float warmth     = 0.0f;   // -1 (cooler, bluer) .. +1 (warmer, more orange); 0 = unchanged
    float red        = 1.0f;   // per-channel multipliers (1.0 = unchanged)
    float green      = 1.0f;
    float blue       = 1.0f;
};

struct DisplaySettings {
    bool fullscreen      = false;
    int  vsync           = 1;     // 0 off, 1 on, 2 mailbox (low latency)
    int  upscaleFilter   = 1;     // 0 bilinear, 1 bicubic, 2 bicubic hermite, 3 nearest
    int  downscaleFilter = 0;     // same values
    bool stretch         = false; // false = keep 16:9 with black bars
    int  fpsLimit        = 0;     // frames per second cap with FPS++ applied (0 = no cap beyond FPS++'s own)
};

struct GraphicsSettings {
    int  resolution     = 0;     // internal resolution: 0 720p, 1 900p, 2 1080p, 3 1440p, 4 1800p, 5 2160p (4K). Restart to apply.
    bool fastPipelines  = true;  // VK_EXT_graphics_pipeline_library (takes effect after a restart)
    bool waitForShaders = false; // true: never skip a draw while its shader compiles (may stutter instead)
    bool shaderPopups   = false; // Cemu's "compiling shaders/pipelines" popups
    bool directMemory   = false; // experimental: GPU reads vertex/uniform data straight from game memory (restart)
};

struct AudioSettings {
    int  volume = 100;            // 0..100
    bool mute = false;
    bool muteInBackground = true; // silent while another window has focus
    int  channels = 0;            // 0 stereo, 1 5.1 surround, 2 mono (restart to apply)
};

struct MouseSettings {
    bool  enabled = false;      // mouse look (camera turns by exactly the mouse movement)
    float sensitivity = 2.0f;   // x 0.022 degrees per mouse count
    bool  invertX = false;
    bool  invertY = false;
    // inventory point-and-click: where the menu's layout origin sits in 1280x720 screen space (set by the first
    // Alt+click in the inventory, on the highlighted slot)
    bool  menuPointer = true;   // show the cursor in the inventory without holding the pointer key
    bool  invCalibrated = false;
    float invCalX = 0.0f, invCalY = 0.0f;
    // System tab list: screen y (1280x720) of option 0 and the distance between options (two calibration clicks)
    bool  sysCalibrated = false;
    float sysOriginY = 0.0f, sysSpacing = 0.0f;
};
inline float mouseDegreesPerCount(const MouseSettings& m) { return 0.022f * m.sensitivity; }

struct OverlaySettings {
    int  position  = 0;     // 0 off, 1 top left, 2 top right, 3 bottom left, 4 bottom right
    bool fps       = true;
    bool drawcalls = false;
    bool vram      = false;
};

// A mod is a folder in mods/ with content/ and/or aoc/ files that replace game files.
struct ModEntry {
    std::string folder;     // folder name inside mods/
    bool enabled = true;
    std::map<std::string, std::string> presets;   // graphic pack preset per category (rules.txt [Preset])
};

// Where your own dumped copy of the game is. Any folder works; no emulator install is needed.
struct GameSettings {
    std::string base;     // base game title folder (contains code/, content/, meta/)
    std::string update;   // update v208 title folder (its code/ holds U-King.rpx)
    std::string dlc;      // optional DLC title folder (contains content/)
    std::string importSave;   // save folder to copy into ./save on the next start (then cleared)
};

struct ControllerSettings {
    bool  byPosition = true;      // face buttons by position like the Wii U (and Cemu): bottom = B, right = A, left = Y, top = X
    float deadzone = 0.15f;       // stick dead zone in the middle (0..0.5)
    float outer = 0.90f;          // stick pushed this far already counts as all the way (sticks often stop short of 1.0)
};

struct UserSettings {
    GameSettings game;
    DisplaySettings display;
    ColorSettings color;
    GraphicsSettings graphics;
    OverlaySettings overlay;
    AudioSettings audio;
    MouseSettings mouse;
    ControllerSettings controller;
    std::vector<ModEntry> mods;   // load order, first = highest priority (its files win)
    std::vector<std::vector<int>> binds;   // keyboard/mouse inputs per PadAction (controls.h); empty = defaults
};

// Internal resolution presets (index = GraphicsSettings::resolution)
constexpr int kResolutionPresetCount = 6;
inline float resolutionScale(int preset) {
    static const float k[kResolutionPresetCount] = {1.0f, 1.25f, 1.5f, 2.0f, 2.5f, 3.0f};
    return (preset >= 0 && preset < kResolutionPresetCount) ? k[preset] : 1.0f;
}
inline const char* resolutionName(int preset) {
    static const char* k[kResolutionPresetCount] = {"1280x720 (original)", "1600x900", "1920x1080", "2560x1440", "3200x1800", "3840x2160 (4K)"};
    return (preset >= 0 && preset < kResolutionPresetCount) ? k[preset] : k[0];
}
// Resolution that this run started with (texture sizes are fixed at startup).
float resolutionScaleAtStartup();

// ---- mods (mods.cpp) ----
struct ModInfo {
    std::string folder;
    std::string name;          // from rules.txt if present, otherwise the folder name
    std::string description;
    bool enabled = true;
    bool hasContent = false;   // content/ (game files)
    bool hasAoc = false;       // aoc/ (DLC files)
    bool hasCodePatches = false; // Cemu code patches (*.asm / patches.txt): applied when the game code is generated
    bool hasGraphics = false;    // texture rules or replacement shaders (Cemu graphic pack)
    size_t fileCount = 0;
};
std::string modsFolder();                       // absolute path of mods/ (created if missing)
std::vector<ModInfo> modsList(bool rescan);     // in load order, merged with settings; rescan re-reads the folder
void modsApplyAtStartup();                      // layers enabled mods over the game files (main.cpp)
bool modsPendingRestart(const UserSettings& s); // mod choices differ from what this run started with
void modsOpenFolder();
std::vector<std::string> modsStartupFolders();   // enabled mods this run started with, in load order                          // opens mods/ in the file manager

// Current settings, re-reading settings.ini if it changed (checked at most twice a second).
UserSettings settingsGet();
// true when the game was recompiled with FPS++ (frame rate above 30 at the right speed)
bool fpsPatchActive();
// Replaces the settings and saves settings.ini.
void settingsSet(const UserSettings& s);
// Loads (or creates) settings.ini. Called once at startup; safe to call again.
void settingsInit();

// In-game settings menu (Dear ImGui, drawn by the renderer's overlay pass).
void settingsUiRender();        // renderer thread, inside an ImGui frame
bool settingsUiIsOpen();
void settingsUiToggle();

// Mouse state for the menu (window.cpp), in framebuffer pixels.
struct MouseState { float x = -1, y = -1; bool left = false, right = false; float wheel = 0; };
MouseState windowGetMouse();    // wheel is consumed (reset) by this call
MouseState windowPeekMouse();   // same, without consuming the wheel
// Mouse look (window.cpp): raw mouse movement in counts since the last call, while the mouse is captured.
void mouseLookTake(float& dx, float& dy);
// photo mode (hooks.cpp): a free camera; with FPS++ the world is frozen too
struct PhotoInput { float moveX = 0, moveY = 0, up = 0, lookX = 0, lookY = 0; bool fast = false; };
void photoModeToggle();
bool photoModeOn();
void photoModeSetInput(const PhotoInput& in);
bool mouseLookCaptured();
// bow aiming / lock-on (ZL or ZR held): mouse look drives the right stick instead of the orbit camera
bool mouseLookStickMode();
void mouseLookSetStickMode(bool on);

} // namespace cafe
