// settings.ini: simple "key = value" file with [sections] and ';' or '#' comments.
#include "settings.h"

#include <atomic>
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

const char* kDefaultFile =
R"(; Settings for the BotW recompilation.
; Edit and save while the game is running - changes apply within a second.
; Delete this file to get the defaults back.

[color]
; Overall brightness. 1.0 = unchanged, 1.1 = 10% brighter, 0.9 = 10% darker.
brightness = 1.0
; Contrast around mid-grey. 1.0 = unchanged.
contrast = 1.0
; Colourfulness. 0 = black and white, 1.0 = unchanged, 1.2 = more colourful.
saturation = 1.0
; Gamma. Above 1.0 lifts dark areas, below 1.0 deepens them. 1.0 = unchanged.
gamma = 1.0
; Colour temperature. Negative = cooler/bluer, positive = warmer/more orange. 0 = unchanged.
; Try -0.1 to -0.3 if the image looks too orange.
warmth = 0.0
; Per-channel strength. 1.0 = unchanged.
red = 1.0
green = 1.0
blue = 1.0
)";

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

float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

void parse(const std::string& text, UserSettings& out) {
    std::unordered_map<std::string, std::string> kv;   // "section.key" -> value
    std::istringstream in(text);
    std::string line, section;
    while (std::getline(in, line)) {
        line = trim(line);
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        if (line.front() == '[' && line.back() == ']') { section = trim(line.substr(1, line.size() - 2)); continue; }
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = trim(line.substr(0, eq));
        std::string val = trim(line.substr(eq + 1));
        size_t c = val.find_first_of(";#");
        if (c != std::string::npos) val = trim(val.substr(0, c));
        for (auto& ch : key) ch = (char)tolower((unsigned char)ch);
        for (auto& ch : section) ch = (char)tolower((unsigned char)ch);
        kv[section + "." + key] = val;
    }
    auto getf = [&](const char* k, float def, float lo, float hi) {
        auto it = kv.find(k);
        if (it == kv.end()) return def;
        char* end = nullptr;
        float v = strtof(it->second.c_str(), &end);
        if (end == it->second.c_str()) return def;
        return clampf(v, lo, hi);
    };
    UserSettings s;
    s.color.brightness = getf("color.brightness", 1.0f, 0.0f, 4.0f);
    s.color.contrast   = getf("color.contrast",   1.0f, 0.0f, 4.0f);
    s.color.saturation = getf("color.saturation", 1.0f, 0.0f, 4.0f);
    s.color.gamma      = getf("color.gamma",      1.0f, 0.1f, 4.0f);
    s.color.warmth     = getf("color.warmth",     0.0f, -1.0f, 1.0f);
    s.color.red        = getf("color.red",        1.0f, 0.0f, 4.0f);
    s.color.green      = getf("color.green",      1.0f, 0.0f, 4.0f);
    s.color.blue       = getf("color.blue",       1.0f, 0.0f, 4.0f);
    out = s;
}

void loadLocked(bool logIt) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::exists(kFileName, ec)) {
        std::ofstream f(kFileName, std::ios::binary);
        f << kDefaultFile;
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

} // namespace cafe
