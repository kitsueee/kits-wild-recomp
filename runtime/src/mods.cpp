// Mods: folders in mods/ (next to where the game is started) whose content/ and aoc/ files replace game files.
// This is the same layout as Cemu graphic packs and BCML output, so those folders can be copied in as they are.
// Cemu graphic pack texture rules and shaders: graphic_packs.cpp. Code patches (*.asm) are built into the game code
// when it's generated (cafe-recomp --mods).
#include "settings.h"
#include "runtime.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <set>
#include <thread>

namespace fs = std::filesystem;

namespace cafe {

namespace {
std::mutex s_mtx;
std::vector<ModInfo> s_scanned;      // what's in mods/, alphabetical
bool s_haveScan = false;
std::vector<ModEntry> s_startupMods; // enabled mods this run started with, in order

std::string trimq(std::string v) {
    auto t = [](std::string& x) {
        size_t b = x.find_first_not_of(" \t\r\n");
        size_t e = x.find_last_not_of(" \t\r\n");
        x = b == std::string::npos ? std::string() : x.substr(b, e - b + 1);
    };
    t(v);
    if (v.size() >= 2 && v.front() == '"' && v.back() == '"') v = v.substr(1, v.size() - 2);
    // Cemu descriptions use "|" for line breaks
    std::replace(v.begin(), v.end(), '|', '\n');
    return v;
}

ModInfo scanOne(const fs::path& dir) {
    ModInfo m;
    m.folder = dir.filename().string();
    m.name = m.folder;
    std::error_code ec;
    m.hasContent = fs::is_directory(dir / "content", ec);
    m.hasAoc = fs::is_directory(dir / "aoc", ec);
    for (auto& e : fs::directory_iterator(dir, ec)) {
        auto ext = e.path().extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
        if (ext == ".asm" || e.path().filename() == "patches.txt") m.hasCodePatches = true;
        if (ext == ".txt" && e.path().filename().string().size() > 34 && e.path().filename().string()[16] == '_') m.hasGraphics = true;
    }
    for (const char* sub : {"content", "aoc"}) {
        if (!fs::is_directory(dir / sub, ec)) continue;
        for (auto it = fs::recursive_directory_iterator(dir / sub, ec); it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (ec) break;
            if (it->is_regular_file(ec)) m.fileCount++;
        }
    }
    std::ifstream rules(dir / "rules.txt");
    std::string line;
    bool inDefinition = false;
    while (std::getline(rules, line)) {
        std::string l = line;
        size_t b = l.find_first_not_of(" \t\r");
        if (b == std::string::npos) continue;
        l = l.substr(b);
        if (l[0] == '[') {
            inDefinition = l.rfind("[Definition]", 0) == 0;
            if (l.rfind("[TextureRedefine]", 0) == 0) m.hasGraphics = true;
            continue;
        }
        if (!inDefinition) continue;
        size_t eq = l.find('=');
        if (eq == std::string::npos) continue;
        std::string key = l.substr(0, eq);
        key.erase(key.find_last_not_of(" \t") + 1);
        std::transform(key.begin(), key.end(), key.begin(), ::tolower);
        std::string val = trimq(l.substr(eq + 1));
        if (key == "name" && !val.empty()) m.name = val;
        else if (key == "version") {}
        else if (key == "description") m.description = val;
    }
    return m;
}

void scanLocked() {
    s_scanned.clear();
    std::error_code ec;
    fs::path root = modsFolder();
    for (auto& e : fs::directory_iterator(root, ec)) {
        if (!e.is_directory(ec)) continue;
        s_scanned.push_back(scanOne(e.path()));
    }
    std::sort(s_scanned.begin(), s_scanned.end(), [](const ModInfo& a, const ModInfo& b) { return a.folder < b.folder; });
    s_haveScan = true;
}

// Settings order first, then mods that are new in the folder (enabled). Updates settings if the list changed.
std::vector<ModInfo> mergeLocked(UserSettings& st, bool& changed) {
    std::vector<ModInfo> out;
    std::set<std::string> used;
    changed = false;
    for (auto& e : st.mods) {
        auto it = std::find_if(s_scanned.begin(), s_scanned.end(), [&](const ModInfo& m) { return m.folder == e.folder; });
        if (it == s_scanned.end() || used.count(e.folder)) { changed = true; continue; }
        ModInfo m = *it;
        m.enabled = e.enabled;
        out.push_back(m);
        used.insert(e.folder);
    }
    for (auto& m : s_scanned) {
        if (used.count(m.folder)) continue;
        ModInfo n = m;
        n.enabled = true;
        out.push_back(n);
        changed = true;
    }
    if (changed) {
        auto old = st.mods;
        st.mods.clear();
        for (auto& m : out) {
            ModEntry e{m.folder, m.enabled, {}};
            for (auto& o : old) if (o.folder == m.folder) e.presets = o.presets;
            st.mods.push_back(e);
        }
    }
    return out;
}
} // namespace

std::string modsFolder() {
    std::error_code ec;
    fs::path p = fs::absolute("mods", ec);
    fs::create_directories(p, ec);
    return p.string();
}

std::vector<ModInfo> modsList(bool rescan) {
    std::lock_guard lock(s_mtx);
    if (rescan || !s_haveScan) scanLocked();
    UserSettings st = settingsGet();
    bool changed = false;
    auto out = mergeLocked(st, changed);
    if (changed) settingsSet(st);
    return out;
}

void modsApplyAtStartup() {
    auto mods = modsList(true);
    std::vector<std::string> content, aoc;
    s_startupMods.clear();
    fs::path root = modsFolder();
    for (auto& m : mods) {
        if (!m.enabled) continue;
        ModEntry started{m.folder, true, {}};
        for (auto& e : settingsGet().mods) if (e.folder == m.folder) started.presets = e.presets;
        s_startupMods.push_back(started);
        if (m.hasContent) content.push_back((root / m.folder / "content").string());
        if (m.hasAoc) aoc.push_back((root / m.folder / "aoc").string());
        log(Log::Info, "mod enabled: %s (%zu files)%s", m.name.c_str(), m.fileCount,
            m.hasCodePatches ? " - has code patches: they're only active if the game code was generated with --mods" : "");
    }
    if (!content.empty() || !aoc.empty())
        fsAddModRoots(content, aoc);
}

std::vector<std::string> modsStartupFolders() {
    std::vector<std::string> out;
    for (auto& m : s_startupMods) out.push_back(m.folder);
    return out;
}

bool modsPendingRestart(const UserSettings& s) {
    std::vector<ModEntry> now;
    for (auto& m : s.mods) if (m.enabled) now.push_back(m);
    if (now.size() != s_startupMods.size()) return true;
    for (size_t i = 0; i < now.size(); i++)
        if (now[i].folder != s_startupMods[i].folder || now[i].presets != s_startupMods[i].presets) return true;
    return false;
}

void modsOpenFolder() {
    std::string dir = modsFolder();
#if defined(_WIN32)
    std::string cmd = "start \"\" \"" + dir + "\"";
#else
    std::string cmd = "xdg-open \"" + dir + "\" >/dev/null 2>&1 &";
#endif
    std::thread([cmd] { (void)system(cmd.c_str()); }).detach();
}

} // namespace cafe
