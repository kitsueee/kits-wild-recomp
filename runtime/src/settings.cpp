// settings.ini: simple "key = value" file with [sections] and ';' or '#' comments.
#include "settings.h"
#include "controls.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <unordered_map>

namespace cafe {

namespace {

const char* kFileName = "settings.ini";

std::mutex s_mtx;
UserSettings s_settings;
std::filesystem::file_time_type s_lastWrite{};
bool s_loaded = false;
std::chrono::steady_clock::time_point s_lastCheck{};

std::string trim(const std::string& s) {
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return {};
    size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

template<typename T> T clampv(T v, T lo, T hi) { return v < lo ? lo : (v > hi ? hi : v); }

std::string fmtf(float v) {
    char buf[32];
    snprintf(buf, sizeof(buf), "%.3f", v);
    std::string s = buf;
    while (s.size() > 3 && s.back() == '0' && s[s.size() - 2] != '.') s.pop_back();
    return s;
}

std::string serialize(const UserSettings& s) {
    std::ostringstream o;
    auto b = [](bool v) { return v ? "true" : "false"; };
    o << "; Settings for the BotW recompilation.\n"
         "; Easiest to change in the game: press F1 for the settings menu.\n"
         "; You can also edit this file while the game is running - changes apply within a second.\n"
         "; Delete this file to get the defaults back.\n\n";
    o << "[display]\n"
         "; true = borderless fullscreen (F11 toggles it in the game)\n"
         "fullscreen = " << b(s.display.fullscreen) << "\n"
         "; 0 = off (no frame limit from the monitor), 1 = on, 2 = mailbox (on, lower latency)\n"
         "vsync = " << s.display.vsync << "\n"
         "; Frame rate cap when the game was recompiled with FPS++ (0 = none). Without FPS++ the game runs at 30.\n"
         "fps_limit = " << s.display.fpsLimit << "\n"
         "; Filter when the image is scaled up / down to the window: 0 bilinear, 1 bicubic, 2 bicubic hermite, 3 nearest (sharp pixels)\n"
         "upscale_filter = " << s.display.upscaleFilter << "\n"
         "downscale_filter = " << s.display.downscaleFilter << "\n"
         "; false = keep 16:9 with black bars, true = stretch to the window\n"
         "stretch = " << b(s.display.stretch) << "\n\n";
    o << "[color]\n"
         "; Applied to the final image. 1.0 (or 0 for warmth) = unchanged.\n"
         "; brightness: 1.1 = 10% brighter. contrast: around mid-grey. saturation: 0 = black and white.\n"
         "; gamma: above 1.0 lifts dark areas. warmth: negative = cooler/bluer, positive = more orange.\n"
         "brightness = " << fmtf(s.color.brightness) << "\n"
         "contrast = " << fmtf(s.color.contrast) << "\n"
         "saturation = " << fmtf(s.color.saturation) << "\n"
         "gamma = " << fmtf(s.color.gamma) << "\n"
         "warmth = " << fmtf(s.color.warmth) << "\n"
         "red = " << fmtf(s.color.red) << "\n"
         "green = " << fmtf(s.color.green) << "\n"
         "blue = " << fmtf(s.color.blue) << "\n\n";
    o << "[graphics]\n"
         "; Internal resolution: 0 = 1280x720 (original), 1 = 1600x900, 2 = 1920x1080, 3 = 2560x1440, 4 = 3200x1800, 5 = 3840x2160 (4K).\n"
         "; Takes effect after a restart.\n"
         "resolution = " << s.graphics.resolution << "\n"
         "; Build pipelines from reusable parts (less shader stutter). Takes effect after a restart.\n"
         "fast_pipelines = " << b(s.graphics.fastPipelines) << "\n"
         "; true = never skip drawing something while its shader compiles (objects never pop in, but may stutter)\n"
         "wait_for_shaders = " << b(s.graphics.waitForShaders) << "\n"
         "; Show the \"compiling shaders / pipelines\" popups\n"
         "shader_popups = " << b(s.graphics.shaderPopups) << "\n"
         "; Experimental: the graphics card reads vertex and constant data straight from game memory instead of\n"
         "; copying it every draw. Much less CPU work per draw; may cause flickering or broken models. Restart to apply.\n"
         "direct_memory = " << b(s.graphics.directMemory) << "\n\n";
    o << "[overlay]\n"
         "; Stats overlay: 0 off, 1 top left, 2 top right, 3 bottom left, 4 bottom right\n"
         "position = " << s.overlay.position << "\n"
         "fps = " << b(s.overlay.fps) << "\n"
         "drawcalls = " << b(s.overlay.drawcalls) << "\n"
         "vram = " << b(s.overlay.vram) << "\n\n";
    o << "[audio]\n"
         "; Volume 0-100\n"
         "volume = " << s.audio.volume << "\n"
         "mute = " << b(s.audio.mute) << "\n"
         "; Silence the game while another window has focus\n"
         "mute_in_background = " << b(s.audio.muteInBackground) << "\n"
         "; 0 = stereo, 1 = 5.1 surround, 2 = mono. Takes effect after a restart.\n"
         "channels = " << s.audio.channels << "\n\n";
    o << "[mouse]\n"
         "; Mouse look: the camera turns by exactly the mouse movement (raw input, no acceleration).\n"
         "enabled = " << b(s.mouse.enabled) << "\n"
         "; Sensitivity: degrees per mouse count = 0.022 x sensitivity\n"
         "sensitivity = " << fmtf(s.mouse.sensitivity) << "\n"
         "invert_x = " << b(s.mouse.invertX) << "\n"
         "invert_y = " << b(s.mouse.invertY) << "\n"
         "; Show the mouse cursor by itself while the inventory is open\n"
         "menu_pointer = " << b(s.mouse.menuPointer) << "\n"
         "; Inventory point-and-click calibration (set by the first Left Alt + click on the highlighted slot; set\n"
         "; inventory_grid_set = false to redo it)\n"
         "inventory_grid_set = " << b(s.mouse.invCalibrated) << "\n"
         "inventory_grid_x = " << s.mouse.invCalX << "\n"
         "inventory_grid_y = " << s.mouse.invCalY << "\n"
         "; System tab: set by two clicks on the highlighted option (move to another option between them)\n"
         "system_list_set = " << b(s.mouse.sysCalibrated) << "\n"
         "system_list_y = " << s.mouse.sysOriginY << "\n"
         "system_list_spacing = " << s.mouse.sysSpacing << "\n\n";
    o << "[game]\n"
         "; Your own dump of the game (base game, update v208, optional DLC). Any folders work: they don't have to\n"
         "; be inside an emulator. Leave empty to be asked on start. Command-line folders override these.\n"
         "base = " << s.game.base << "\n"
         "update = " << s.game.update << "\n"
         "dlc = " << s.game.dlc << "\n"
         "; Set to a save folder (e.g. Cemu's mlc01/usr/save/00050000/101c9400) to copy it into ./save on the next\n"
         "; start. Current saves are moved to save_backup_<date>_<time> first. Cleared after importing.\n"
         "import_save = " << s.game.importSave << "\n\n";
    o << "[controller]\n"
         "; Face buttons by position like the Wii U GamePad (bottom = B, right = A, left = Y, top = X), as in Cemu.\n"
         "; false = by the letters printed on the controller.\n"
         "buttons_by_position = " << b(s.controller.byPosition) << "\n"
         "; Stick dead zone in the middle, and how far a stick has to go to count as all the way (0..1)\n"
         "deadzone = " << fmtf(s.controller.deadzone) << "\n"
         "outer = " << fmtf(s.controller.outer) << "\n\n";
    o << "[controls]\n"
         "; Keyboard and mouse bindings: <action> = <input>, <input>. Inputs are key names (E, Space, Left Shift, Tab,\n"
         "; F1..F12, Up, Keypad 0, ...) or Mouse Left / Mouse Right / Mouse Middle / Mouse 4 / Mouse 5.\n"
         "; Easiest to change in the game: F1 > Controls. Controllers use their own fixed layout.\n";
    {
        auto binds = s.binds.size() == size_t(kPadActionCount) ? s.binds : defaultBindings();
        for (int i = 0; i < kPadActionCount; i++)
            o << padActionInfo(i).key << " = " << formatInputs(binds[i]) << "\n";
        o << "\n";
    }
    o << "[mods]\n"
         "; Load order, top = highest priority (its files win). Each line: on/off | folder name in mods/\n"
         "; [ | graphic pack presets: Category=Preset; Category=Preset ]\n"
         "; Mods are applied when the game starts.\n";
    for (auto& m : s.mods)
    {
        o << "mod = " << (m.enabled ? "on" : "off") << " | " << m.folder;
        if (!m.presets.empty()) {
            o << " |";
            bool first = true;
            for (auto& [cat, name] : m.presets) { o << (first ? " " : "; ") << cat << "=" << name; first = false; }
        }
        o << "\n";
    }
    return o.str();
}

void parse(const std::string& text, UserSettings& out) {
    std::unordered_map<std::string, std::string> kv;   // "section.key" -> value
    std::vector<ModEntry> mods;
    std::istringstream in(text);
    std::string line, section;
    while (std::getline(in, line)) {
        line = trim(line);
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        if (line.front() == '[' && line.back() == ']') {
            section = trim(line.substr(1, line.size() - 2));
            for (auto& ch : section) ch = (char)tolower((unsigned char)ch);
            continue;
        }
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = trim(line.substr(0, eq));
        std::string val = trim(line.substr(eq + 1));
        size_t c = val.find_first_of(";#");
        if (c != std::string::npos) val = trim(val.substr(0, c));
        for (auto& ch : key) ch = (char)tolower((unsigned char)ch);
        if (section == "mods" && key == "mod") {
            // "on | folder" (folder names may contain ';' or '#', so use the raw value)
            std::string raw = trim(line.substr(eq + 1));
            size_t bar = raw.find('|');
            if (bar != std::string::npos) {
                std::string state = trim(raw.substr(0, bar));
                for (auto& ch : state) ch = (char)tolower((unsigned char)ch);
                ModEntry m;
                m.folder = trim(raw.substr(bar + 1));
                if (size_t bar2 = m.folder.find('|'); bar2 != std::string::npos) {
                    std::string presets = m.folder.substr(bar2 + 1);
                    m.folder = trim(m.folder.substr(0, bar2));
                    std::stringstream ps(presets);
                    std::string item;
                    while (std::getline(ps, item, ';')) {
                        size_t e2 = item.find('=');
                        if (e2 == std::string::npos) continue;
                        m.presets[trim(item.substr(0, e2))] = trim(item.substr(e2 + 1));
                    }
                }
                m.enabled = !(state == "off" || state == "false" || state == "0");
                if (!m.folder.empty()) mods.push_back(m);
            }
            continue;
        }
        if (section == "controls") {   // key names like "Semicolon" are spelled out, so no comment stripping issues
            for (int i = 0; i < kPadActionCount; i++)
                if (key == padActionInfo(i).key) {
                    if (out.binds.size() != size_t(kPadActionCount)) out.binds = defaultBindings();
                    out.binds[i] = parseInputs(val);
                }
            continue;
        }
        if (section == "game") {   // paths may contain ';' or '#'
            std::string raw = trim(line.substr(eq + 1));
            if (key == "base") out.game.base = raw;
            else if (key == "update") out.game.update = raw;
            else if (key == "dlc") out.game.dlc = raw;
            else if (key == "import_save") out.game.importSave = raw;
            continue;
        }
        kv[section + "." + key] = val;
    }
    auto getf = [&](const char* k, float def, float lo, float hi) {
        auto it = kv.find(k);
        if (it == kv.end()) return def;
        char* end = nullptr;
        float v = strtof(it->second.c_str(), &end);
        if (end == it->second.c_str()) return def;
        return clampv(v, lo, hi);
    };
    auto geti = [&](const char* k, int def, int lo, int hi) {
        auto it = kv.find(k);
        if (it == kv.end()) return def;
        char* end = nullptr;
        long v = strtol(it->second.c_str(), &end, 10);
        if (end == it->second.c_str()) return def;
        return clampv((int)v, lo, hi);
    };
    auto getb = [&](const char* k, bool def) {
        auto it = kv.find(k);
        if (it == kv.end()) return def;
        std::string v = it->second;
        for (auto& ch : v) ch = (char)tolower((unsigned char)ch);
        if (v == "true" || v == "1" || v == "yes" || v == "on") return true;
        if (v == "false" || v == "0" || v == "no" || v == "off") return false;
        return def;
    };
    UserSettings s;
    s.display.fullscreen      = getb("display.fullscreen", false);
    s.display.vsync           = geti("display.vsync", 1, 0, 2);
    s.display.fpsLimit        = geti("display.fps_limit", 0, 0, 1000);
    s.display.upscaleFilter   = geti("display.upscale_filter", 1, 0, 3);
    s.display.downscaleFilter = geti("display.downscale_filter", 0, 0, 3);
    s.display.stretch         = getb("display.stretch", false);
    s.color.brightness = getf("color.brightness", 1.0f, 0.0f, 4.0f);
    s.color.contrast   = getf("color.contrast",   1.0f, 0.0f, 4.0f);
    s.color.saturation = getf("color.saturation", 1.0f, 0.0f, 4.0f);
    s.color.gamma      = getf("color.gamma",      1.0f, 0.1f, 4.0f);
    s.color.warmth     = getf("color.warmth",     0.0f, -1.0f, 1.0f);
    s.color.red        = getf("color.red",        1.0f, 0.0f, 4.0f);
    s.color.green      = getf("color.green",      1.0f, 0.0f, 4.0f);
    s.color.blue       = getf("color.blue",       1.0f, 0.0f, 4.0f);
    s.graphics.resolution     = geti("graphics.resolution", 0, 0, kResolutionPresetCount - 1);
    s.graphics.fastPipelines  = getb("graphics.fast_pipelines", true);
    s.graphics.waitForShaders = getb("graphics.wait_for_shaders", false);
    s.graphics.shaderPopups   = getb("graphics.shader_popups", false);
    s.graphics.directMemory   = getb("graphics.direct_memory", false);
    s.overlay.position  = geti("overlay.position", 0, 0, 4);
    s.overlay.fps       = getb("overlay.fps", true);
    s.overlay.drawcalls = getb("overlay.drawcalls", false);
    s.overlay.vram      = getb("overlay.vram", false);
    s.audio.volume = geti("audio.volume", 100, 0, 100);
    s.audio.mute = getb("audio.mute", false);
    s.audio.muteInBackground = getb("audio.mute_in_background", true);
    s.audio.channels = geti("audio.channels", 0, 0, 2);
    s.controller.byPosition = getb("controller.buttons_by_position", true);
    s.controller.deadzone = getf("controller.deadzone", 0.15f, 0.0f, 0.5f);
    s.controller.outer = getf("controller.outer", 0.90f, 0.55f, 1.0f);
    s.mouse.enabled = getb("mouse.enabled", false);
    s.mouse.sensitivity = getf("mouse.sensitivity", 2.0f, 0.01f, 50.0f);
    s.mouse.invertX = getb("mouse.invert_x", false);
    s.mouse.invertY = getb("mouse.invert_y", false);
    s.mouse.menuPointer = getb("mouse.menu_pointer", true);
    s.mouse.invCalibrated = getb("mouse.inventory_grid_set", false);
    s.mouse.invCalX = getf("mouse.inventory_grid_x", 0.0f, -4000.0f, 4000.0f);
    s.mouse.invCalY = getf("mouse.inventory_grid_y", 0.0f, -4000.0f, 4000.0f);
    s.mouse.sysCalibrated = getb("mouse.system_list_set", false);
    s.mouse.sysOriginY = getf("mouse.system_list_y", 0.0f, -4000.0f, 4000.0f);
    s.mouse.sysSpacing = getf("mouse.system_list_spacing", 0.0f, -1000.0f, 1000.0f);
    s.mods = mods;
    out = s;
}

void writeLocked() {
    namespace fs = std::filesystem;
    {
        std::ofstream f(kFileName, std::ios::binary | std::ios::trunc);
        f << serialize(s_settings);
    }
    std::error_code ec;
    s_lastWrite = fs::last_write_time(kFileName, ec);
}

void loadLocked(bool logIt) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::exists(kFileName, ec)) {
        s_settings = UserSettings{};
        writeLocked();
        s_loaded = true;
        return;
    }
    auto wt = fs::last_write_time(kFileName, ec);
    if (ec) return;
    if (s_loaded && wt == s_lastWrite) return;
    std::ifstream f(kFileName, std::ios::binary);
    if (!f) return;
    std::stringstream ss;
    ss << f.rdbuf();
    parse(ss.str(), s_settings);
    s_lastWrite = wt;
    if (logIt || s_loaded) {
        const auto& c = s_settings.color;
        fprintf(stderr, "[info] settings.ini loaded: brightness %.2f contrast %.2f saturation %.2f gamma %.2f warmth %.2f rgb %.2f/%.2f/%.2f\n",
                c.brightness, c.contrast, c.saturation, c.gamma, c.warmth, c.red, c.green, c.blue);
    }
    s_loaded = true;
}

} // namespace

float resolutionScaleAtStartup() {
    static const float s_scale = resolutionScale(settingsGet().graphics.resolution);
    return s_scale;
}

void settingsInit() {
    std::lock_guard lock(s_mtx);
    loadLocked(true);
}

UserSettings settingsGet() {
    std::lock_guard lock(s_mtx);
    auto now = std::chrono::steady_clock::now();
    if (!s_loaded || now - s_lastCheck > std::chrono::milliseconds(500)) {
        s_lastCheck = now;
        loadLocked(false);
    }
    return s_settings;
}

void settingsSet(const UserSettings& s) {
    std::lock_guard lock(s_mtx);
    s_settings = s;
    s_loaded = true;
    writeLocked();
}

} // namespace cafe

// read once by the Vulkan renderer at startup (VulkanRenderer::bufferCache_init)
bool cafeDirectGpuMemory() { return cafe::settingsGet().graphics.directMemory; }
